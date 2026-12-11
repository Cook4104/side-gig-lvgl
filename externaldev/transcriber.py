#!/usr/bin/env python3
"""
ESP32-S3 -> whisper.cpp -> ESP32-S3   (real-time version)

Polls the ESP32's HTTP server for live 16 kHz mono PCM and transcribes it with
whisper.cpp (via pywhispercpp).

Real-time mode (default):
  * while you speak, the utterance so far is re-transcribed every --step seconds
    and sent to POST /partial  -> shown live (cyan) on the ESP32 screen
  * when you pause, the whole utterance gets one final pass, sent to
    POST /transcript -> replaces the live line, shown in white and saved to SD

  python transcriber.py                       # ESP32 hotspot (192.168.4.1)
  python transcriber.py --esp 192.168.1.50    # ESP32 on your LAN
  python transcriber.py --no-realtime         # finals only (less CPU)
"""
import argparse
import collections
import re
import textwrap
import threading
import time
import unicodedata

import numpy as np
import requests
from pywhispercpp.model import Model

RATE = 16000
FRAME = 320  # 20 ms
CHARMAP = str.maketrans({
    "\u2018": "'", "\u2019": "'", "\u201c": '"', "\u201d": '"',
    "\u2013": "-", "\u2014": "-", "\u2026": "...", "\u00a0": " ",
})


def clean(text: str) -> str:
    text = re.sub(r"\[[^\]]*\]|\([^)]*\)", " ", text)       # [BLANK_AUDIO], (music) ...
    text = text.translate(CHARMAP)
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    text = re.sub(r"\s+", " ", text).strip()
    return text if re.search(r"[A-Za-z0-9]", text) else ""


class Segmenter:
    """Energy-based utterance splitter fed with raw s16le bytes."""

    def __init__(self, threshold, silence_s, max_s):
        self.thr = threshold
        self.silence_frames = int(silence_s / 0.02)
        self.max_frames = int(max_s / 0.02)
        self.buf = np.zeros(0, np.float32)
        self.carry = b""
        self.preroll = collections.deque(maxlen=10)   # 200 ms before speech starts
        self.seg, self.voiced, self.quiet = [], 0, 0
        self.in_speech = False
        self.noise = 0.003

    def feed(self, raw: bytes):
        raw = self.carry + raw
        n = len(raw) // 2 * 2
        self.carry = raw[n:]
        if n == 0:
            return []
        pcm = np.frombuffer(raw[:n], dtype="<i2").astype(np.float32) / 32768.0
        self.buf = np.concatenate([self.buf, pcm])
        out = []
        while len(self.buf) >= FRAME:
            fr, self.buf = self.buf[:FRAME], self.buf[FRAME:]
            rms = float(np.sqrt(np.mean(fr * fr)))
            speech = rms > max(self.thr, 2.5 * self.noise)
            if not speech and not self.in_speech:
                self.noise = 0.95 * self.noise + 0.05 * rms
            if self.in_speech:
                self.seg.append(fr)
                if speech:
                    self.voiced += 1
                    self.quiet = 0
                else:
                    self.quiet += 1
                if self.quiet >= self.silence_frames or len(self.seg) >= self.max_frames:
                    out += self._finish()
            elif speech:
                self.in_speech = True
                self.seg = list(self.preroll) + [fr]
                self.voiced, self.quiet = 1, 0
            else:
                self.preroll.append(fr)
        return out

    def current(self):
        """Audio of the utterance in progress (for live partials)."""
        return np.concatenate(self.seg) if self.in_speech and self.seg else None

    def flush(self):
        return self._finish() if self.in_speech else []

    def _finish(self):
        seg, voiced = self.seg, self.voiced
        self.seg, self.voiced, self.quiet = [], 0, 0
        self.in_speech = False
        self.preroll.clear()
        if voiced < 8:                      # < 160 ms of speech: click / noise
            return []
        return [np.concatenate(seg)]


class Jobs:
    """Finals are never dropped; only the newest partial is kept (stale ones are useless)."""

    def __init__(self):
        self.cv = threading.Condition()
        self.finals = collections.deque()
        self.partial = None
        self.closed = False

    def put_final(self, audio):
        with self.cv:
            self.finals.append(audio)
            self.partial = None             # the final covers the same audio
            self.cv.notify()

    def put_partial(self, audio):
        with self.cv:
            self.partial = audio
            self.cv.notify()

    def close(self):
        with self.cv:
            self.closed = True
            self.cv.notify()

    def get(self):
        with self.cv:
            while not self.finals and self.partial is None and not self.closed:
                self.cv.wait()
            if self.finals:
                return "final", self.finals.popleft()
            if self.partial is not None:
                audio, self.partial = self.partial, None
                return "partial", audio
            return None


def transcribe(model, audio, lang):
    if len(audio) < int(RATE * 1.1):        # whisper.cpp wants >= 1 s
        audio = np.pad(audio, (0, int(RATE * 1.1) - len(audio)))
    kw = {"language": lang} if lang else {}
    segs = model.transcribe(audio, **kw)
    return clean(" ".join(s.text for s in segs))


def worker(jobs, model, base, lang):
    sess = requests.Session()
    last_partial = ""
    while True:
        job = jobs.get()
        if job is None:
            return
        kind, audio = job
        t0 = time.time()
        try:
            text = transcribe(model, audio, lang)
        except Exception as e:              # keep going on a bad segment
            print("transcribe error:", e)
            continue
        took = time.time() - t0
        try:
            if kind == "final":
                last_partial = ""
                print(f"\r[{len(audio) / RATE:4.1f}s audio -> {took:3.1f}s] {text or '(nothing)'}".ljust(110))
                for part in textwrap.wrap(text, 900) if text else []:
                    sess.post(base + "/transcript", data=part.encode("ascii"),
                              headers={"Content-Type": "text/plain"}, timeout=5)
            elif text and text != last_partial:
                last_partial = text
                print(f"\r  ~ {text[-100:]}".ljust(110), end="", flush=True)
                sess.post(base + "/partial", data=text[-900:].encode("ascii"),
                          headers={"Content-Type": "text/plain"}, timeout=5)
        except requests.RequestException as e:
            print("\npost failed:", e)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--esp", default="192.168.4.1", help="ESP32 IP (hotspot default 192.168.4.1)")
    ap.add_argument("--model", default="base.en", help="tiny.en, base.en, small.en, base, small, ...")
    ap.add_argument("--lang", default=None, help="force language for multilingual models, e.g. en")
    ap.add_argument("--threads", type=int, default=4)
    ap.add_argument("--realtime", action=argparse.BooleanOptionalAction, default=True,
                    help="live partial text while speaking (default on)")
    ap.add_argument("--step", type=float, default=0.8, help="seconds between live updates")
    ap.add_argument("--threshold", type=float, default=0.01, help="min RMS (0..1) counted as speech")
    ap.add_argument("--silence", type=float, default=0.7, help="seconds of silence that end an utterance")
    ap.add_argument("--max-seg", type=float, default=10.0, help="force a cut after this many seconds")
    ap.add_argument("--poll", type=float, default=0.1, help="seconds between audio polls when idle")
    args = ap.parse_args()

    base = f"http://{args.esp}"
    print(f"Loading whisper.cpp model '{args.model}' ...")
    model = Model(args.model, n_threads=args.threads, print_progress=False, print_realtime=False)

    jobs = Jobs()
    threading.Thread(target=worker, args=(jobs, model, base, args.lang), daemon=True).start()

    sess = requests.Session()
    print(f"Waiting for ESP32 at {base} (press REC on its screen) ...")
    waiting_msg = False
    try:
        while True:
            try:
                st = sess.get(base + "/status", timeout=3).json()
            except (requests.RequestException, ValueError):
                if not waiting_msg:
                    print("ESP32 not reachable - is this machine on its Wi-Fi?")
                    waiting_msg = True
                time.sleep(1)
                continue
            waiting_msg = False
            if not st.get("recording"):
                time.sleep(0.3)
                continue

            print("Recording started")
            pos = st["start_pos"]
            seg = Segmenter(args.threshold, args.silence, args.max_seg)
            last_partial_t = 0.0
            while True:
                try:
                    r = sess.get(base + "/audio", params={"pos": pos, "max": 32768}, timeout=4)
                    r.raise_for_status()
                except requests.RequestException as e:
                    print("\naudio fetch failed:", e)
                    time.sleep(0.5)
                    continue
                pos = int(r.headers["X-Next-Pos"])
                recording = r.headers.get("X-Recording") == "1"
                finals = seg.feed(r.content)
                for a in finals:
                    jobs.put_final(a)
                if (args.realtime and not finals and seg.in_speech and seg.voiced >= 15
                        and time.time() - last_partial_t >= args.step):
                    jobs.put_partial(seg.current())
                    last_partial_t = time.time()
                if not r.content:
                    if not recording:
                        break
                    time.sleep(args.poll)
            for a in seg.flush():
                jobs.put_final(a)
            print("\nRecording stopped")
    except KeyboardInterrupt:
        pass
    finally:
        jobs.close()


if __name__ == "__main__":
    main()

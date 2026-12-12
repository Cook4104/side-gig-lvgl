# ESP32-S3 voice -> whisper.cpp -> ESP32-S3 screen

```
MAX9814 -> GPIO10 (ADC1_CH9) -> [core 1] 16 kHz sampling -> 4 MB PSRAM ring buffer
                                                                   |
ESP32 hotspot / LAN <-- HTTP GET /audio (cursor based) -- laptop (whisper.cpp)
                    --> HTTP POST /transcript ----------> LVGL screen + /sdcard/transcripts.txt
[core 0] Wi-Fi, HTTP server, LVGL UI + touch
```

## ESP32 (esp32/)
1. Edit `main/app_config.h`: hotspot name/password, or set `WIFI_USE_STA 1` and your LAN SSID/password
   (falls back to the hotspot if the LAN join fails; the screen shows the IP to use).
2. `idf.py set-target esp32s3`, delete any old `sdkconfig` (so `sdkconfig.defaults` is applied), then
   `idf.py build flash monitor`.
3. `sdkconfig.defaults` assumes 8 MB **octal** PSRAM. For quad PSRAM use `CONFIG_SPIRAM_MODE_QUAD=y`.
4. Press REC on the touchscreen to start a take.

## Laptop (laptop/)
Manual Install
```
cd externaldev
pip install -r requirements.txt      # builds whisper.cpp; needs cmake + a C++ compiler
```

Usage
```
python transcriber.py                # join the ESP32-Recorder Wi-Fi first
python transcriber.py --esp 192.168.1.50 --model small.en    # LAN mode
```
The model downloads on first run. Speak, pause ~0.7 s, and the text shows up on the ESP32.

Usage with dependencies check and run
Windows
```
externaldev/start.bat                           # Checks and Install for dependencies if all is there run the python script.
```
UNIX/MacOS
```
externaldev/start.sh
```

## HTTP API (ESP32)
| Route | Purpose |
|---|---|
| `GET /status` | JSON: recording, rate, start_pos, write_pos, overrun counters |
| `GET /audio?pos=N&max=M` | raw PCM s16le mono; headers `X-Next-Pos`, `X-Recording` |
| `POST /transcript` | final text (<=1023 B) -> screen (white) + SD; clears the live line |
| `POST /partial` | live text -> screen (cyan), replaces the previous live line, not saved |
| `POST /record/start`, `/record/stop` | remote control |

## Real time
Real-time mode is on by default: while you speak, the laptop re-transcribes the utterance so far every
`--step` seconds (0.8 s) and shows it live; when you pause, one final pass replaces it. Only the newest
live update is kept if the model falls behind. Use `--no-realtime` for finals only.

## Tuning
- Words cut off or noise transcribed: adjust `--threshold` and `--silence`.
- Too slow: smaller model (`tiny.en`), more `--threads`.
- Recordings are not stored; only transcript text goes to `/sdcard/transcripts.txt` (uptime timestamps, no RTC).

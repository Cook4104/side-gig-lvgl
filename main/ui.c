#include "ui.h"
#include "audio.h"
#include "esp_lvgl_port.h"
#include "net.h"
#include <string.h>

#define TBUF_SIZE 2048

static lv_obj_t *s_info, *s_time, *s_bar, *s_db, *s_link, *s_btn, *s_btn_label,
    *s_cont, *s_txt, *s_live;
static char s_tbuf[TBUF_SIZE];

static void set_if_changed(lv_obj_t *label, const char *text) {
  if (strcmp(lv_label_get_text(label), text) != 0) {
    lv_label_set_text(label, text);
  }
}

static void btn_cb(lv_event_t *e) {
  (void)e;
  if (audio_is_recording()) {
    audio_stop();
  } else {
    audio_start();
  }
}

static void tick_cb(lv_timer_t *t) {
  (void)t;
  float db = audio_get_dbfs();
  int pct = (int)((db + 60.0f) * (100.0f / 60.0f));
  if (pct < 0)
    pct = 0;
  if (pct > 100)
    pct = 100;
  lv_bar_set_value(s_bar, pct, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(s_bar,
                            pct > 90 ? lv_palette_main(LV_PALETTE_RED)
                                     : lv_palette_main(LV_PALETTE_GREEN),
                            LV_PART_INDICATOR);
  lv_label_set_text_fmt(s_db, "%d dBFS", (int)db);

  uint32_t ms = audio_elapsed_ms();
  lv_label_set_text_fmt(s_time, "%02d:%02d.%d", (int)(ms / 60000),
                        (int)((ms / 1000) % 60), (int)((ms / 100) % 10));

  bool rec = audio_is_recording();
  set_if_changed(s_btn_label, rec ? "STOP" : "REC");
  lv_obj_set_style_bg_color(s_btn,
                            rec ? lv_palette_main(LV_PALETTE_GREY)
                                : lv_palette_main(LV_PALETTE_RED),
                            0);

  set_if_changed(s_link,
                 net_client_active() ? "laptop: online" : "laptop: offline");
  set_if_changed(s_info, net_info());
}

void ui_add_transcript(const char *text) {
  if (!s_txt || !text) {
    return;
  }
  lvgl_port_lock(0);
  size_t tl = strlen(text);
  if (tl > TBUF_SIZE - 3)
    tl = TBUF_SIZE - 3;
  size_t bl = strlen(s_tbuf);
  if (bl + tl + 2 > TBUF_SIZE) { /* drop the oldest lines */
    size_t drop = bl + tl + 2 - TBUF_SIZE + TBUF_SIZE / 4;
    if (drop > bl)
      drop = bl;
    const char *nl = memchr(s_tbuf + drop, '\n', bl - drop);
    drop = nl ? (size_t)(nl - s_tbuf) + 1 : bl;
    memmove(s_tbuf, s_tbuf + drop, bl - drop + 1);
    bl -= drop;
  }
  if (bl > 0)
    s_tbuf[bl++] = '\n';
  memcpy(s_tbuf + bl, text, tl);
  s_tbuf[bl + tl] = '\0';
  lv_label_set_text(s_txt, s_tbuf);
  lv_label_set_text(s_live, ""); /* the final line replaces the live one */
  lv_obj_update_layout(s_cont);
  lv_obj_scroll_to_y(s_cont, LV_COORD_MAX, LV_ANIM_OFF);
  lvgl_port_unlock();
}

void ui_set_partial(const char *text) {
  if (!s_live || !text) {
    return;
  }
  lvgl_port_lock(0);
  lv_label_set_text(s_live, text);
  lv_obj_update_layout(s_cont);
  lv_obj_scroll_to_y(s_cont, LV_COORD_MAX, LV_ANIM_OFF);
  lvgl_port_unlock();
}

void ui_create(lv_display_t *disp) {
  lvgl_port_lock(0);

  lv_obj_t *scr = lv_display_get_screen_active(disp);
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x101418), 0);
  lv_obj_set_style_text_color(scr, lv_color_white(), 0);

  lv_obj_t *title = lv_label_create(scr);
  lv_label_set_text(title, LV_SYMBOL_AUDIO " Voice to Whisper");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 4);

  s_info = lv_label_create(scr);
  lv_obj_set_width(s_info, 228);
  lv_label_set_long_mode(s_info, LV_LABEL_LONG_SCROLL_CIRCULAR);
  lv_obj_set_style_text_color(s_info, lv_palette_lighten(LV_PALETTE_GREY, 1),
                              0);
  lv_label_set_text(s_info, net_info());
  lv_obj_align(s_info, LV_ALIGN_TOP_MID, 0, 24);

  s_time = lv_label_create(scr);
  lv_obj_set_style_text_font(s_time, &lv_font_montserrat_28, 0);
  lv_label_set_text(s_time, "00:00.0");
  lv_obj_align(s_time, LV_ALIGN_TOP_MID, 0, 44);

  s_bar = lv_bar_create(scr);
  lv_obj_set_size(s_bar, 220, 14);
  lv_bar_set_range(s_bar, 0, 100);
  lv_obj_align(s_bar, LV_ALIGN_TOP_MID, 0, 84);

  s_db = lv_label_create(scr);
  lv_label_set_text(s_db, "-90 dBFS");
  lv_obj_align(s_db, LV_ALIGN_TOP_LEFT, 10, 102);

  s_link = lv_label_create(scr);
  lv_label_set_text(s_link, "laptop: offline");
  lv_obj_align(s_link, LV_ALIGN_TOP_RIGHT, -10, 102);

  s_btn = lv_button_create(scr);
  lv_obj_set_size(s_btn, 200, 46);
  lv_obj_align(s_btn, LV_ALIGN_TOP_MID, 0, 124);
  lv_obj_add_event_cb(s_btn, btn_cb, LV_EVENT_CLICKED, NULL);
  s_btn_label = lv_label_create(s_btn);
  lv_obj_set_style_text_font(s_btn_label, &lv_font_montserrat_28, 0);
  lv_label_set_text(s_btn_label, "REC");
  lv_obj_center(s_btn_label);

  s_cont = lv_obj_create(scr);
  lv_obj_set_size(s_cont, 228, 140);
  lv_obj_align(s_cont, LV_ALIGN_TOP_MID, 0, 176);
  lv_obj_set_style_bg_color(s_cont, lv_color_hex(0x1b2229), 0);
  lv_obj_set_style_border_width(s_cont, 0, 0);
  lv_obj_set_style_pad_all(s_cont, 6, 0);
  lv_obj_set_flex_flow(s_cont, LV_FLEX_FLOW_COLUMN);

  s_txt = lv_label_create(s_cont);
  lv_obj_set_width(s_txt, lv_pct(100));
  lv_label_set_long_mode(s_txt, LV_LABEL_LONG_WRAP);
  lv_label_set_text(s_txt, "Transcript appears here...");

  s_live = lv_label_create(s_cont); /* live text, shown in cyan */
  lv_obj_set_width(s_live, lv_pct(100));
  lv_label_set_long_mode(s_live, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(s_live, lv_palette_lighten(LV_PALETTE_CYAN, 1),
                              0);
  lv_label_set_text(s_live, "");

  lv_timer_create(tick_cb, 100, NULL);

  lvgl_port_unlock();
}

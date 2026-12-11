#pragma once
#include "lvgl.h"

void ui_create(lv_display_t *disp);
/* Thread-safe: may be called from the HTTP server task. */
void ui_add_transcript(const char *text);
/* Live (not yet final) text, replaced on every call; cleared when a final line
 * arrives. */
void ui_set_partial(const char *text);

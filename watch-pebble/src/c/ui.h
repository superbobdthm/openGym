// ui.h: the screens. Each draws what screen.c says and calls it on a button; main.c's ui_refresh
// decides which is on top.
#pragma once
#include <pebble.h>

#define UI_ACCENT GColorSpringBud  // the openGym lime, as near as the Pebble's 64 colours come
#define UI_QUIET GColorLightGray
#define UI_TILE GColorDarkGray

void ui_refresh(void);            // the right screen on top, redrawn (main.c)
void ui_heap(const char *where);  // logs the free heap (main.c)

void ui_pair_push(void);
void ui_pair_remove(void);
bool ui_pair_shown(void);

void ui_start_push(void);
void ui_start_reload(void);
void ui_start_remove(void);
bool ui_start_shown(void);

void ui_set_push(void);
void ui_set_remove(void);
void ui_set_reload(void);
bool ui_set_shown(void);
bool ui_set_on_top(void);  // Set is the window on top (nothing over it)

void ui_rest_push(void);
void ui_rest_remove(void);
void ui_rest_reload(void);
bool ui_rest_shown(void);

void ui_finish_push(bool discard);  // Finish, or the menu's Discard confirm, over Set
void ui_finish_remove(void);         // both
void ui_finish_reload(void);
bool ui_finish_shown(void);

void ui_summary_push(void);
void ui_summary_remove(void);
void ui_summary_reload(void);
bool ui_summary_shown(void);

// Task 11: a new heart-rate reading: Set redrawn if it shows the live BPM (no state re-read: a press still
// acts on what was drawn). Rest redraws every second anyway.
void ui_hr_changed(void);

// ui.h: the screens. Task 7 has two: Pair me, and a debug menu (Task 8 replaces it with Start).
#pragma once
#include <pebble.h>

#define UI_ACCENT GColorSpringBud  // the openGym lime, as near as the Pebble's 64 colours come

void ui_refresh(void);  // the right screen on top, redrawn (main.c)

void ui_pair_push(void);
void ui_pair_remove(void);
bool ui_pair_shown(void);

void ui_debug_push(void);
void ui_debug_remove(void);
void ui_debug_reload(void);
bool ui_debug_shown(void);

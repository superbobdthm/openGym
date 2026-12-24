// ui_set.c: Set, Hold and the set menu.
//
// Set: what waits to sync, "Set 2 of 4" with Warm-up / Left / Right, the exercise, the superset
// partner, the weight and reps boxes (seconds for a hold) with the one Up/Down changes outlined, and
// last time. Select logs the set (a buzz), long Select switches the box, long Up opens the menu
// (Skip set; Finish and Discard come with Task 10). Back leaves the app: everything is kept.
//
// PEBBLE: a Layer with an update_proc draws itself with graphics_* calls each time it is marked
// dirty (layer_mark_dirty); that is cheaper than a TextLayer per number. A button can repeat while
// held or have a long press, not both (pebble.h, window_single_repeating_click_subscribe): the menu
// is on long Up as the design says, so Down repeats and Up does not (owner's decision, 2026-12-11).
#include "ui.h"
#include "fmt.h"
#include "hr.h"

static Window *s_win;
static Layer *s_canvas;
static char s_msg[64];
static AppTimer *s_msg_timer;
static GRect s_box[2];  // where the boxes were drawn, for a tap
static int s_box_id[2];

// --- A message for a few seconds at the bottom (a failed save, an update from the phone)

static void msg_clear(void *data) {
  s_msg_timer = NULL;
  s_msg[0] = 0;
  if (s_canvas) layer_mark_dirty(s_canvas);
}
static void msg_show(const char *text) {
  if (!s_win) return;  // the Set screen went while the press was handled
  snprintf(s_msg, sizeof s_msg, "%s", text);
  if (s_msg_timer) app_timer_cancel(s_msg_timer);
  s_msg_timer = app_timer_register(4000, msg_clear, NULL);
  if (s_canvas) layer_mark_dirty(s_canvas);
}

// What a button's result means on screen. False when the Set screen should go (its workout is gone).
static bool show_result(int r) {
  switch (r) {
    case OB_OK:
      vibes_short_pulse();
      return true;
    case OB_FULL:
      msg_show(fmt_str(S_FULL));
      return true;
    case OB_FAIL:
      msg_show(fmt_str(S_COULDNT_SAVE));
      return true;
    case SCREEN_MOVED:
      msg_show(fmt_str(S_UPDATED));
      return true;
    default:  // SCREEN_GONE
      return false;
  }
}

static void draw_text(GContext *ctx, const char *t, const char *font, GRect r, GTextAlignment al, GColor c) {
  graphics_context_set_text_color(ctx, c);
  graphics_draw_text(ctx, t, fonts_get_system_font(font), r, GTextOverflowModeTrailingEllipsis, al, NULL);
}

static void draw_box(GContext *ctx, GRect r, const char *value, const char *label, bool outlined) {
  graphics_context_set_fill_color(ctx, UI_TILE);
  graphics_fill_rect(ctx, r, 10, GCornersAll);
  if (outlined) {
    graphics_context_set_stroke_color(ctx, UI_ACCENT);
    graphics_context_set_stroke_width(ctx, 3);
    graphics_draw_round_rect(ctx, grect_inset(r, GEdgeInsets(1)), 9);
  }
  // In a half-width box "23.75" is too wide for the 32-point digits and "999.99" for the 26: a size
  // down for each (emulator runs, largest plan).
  size_t n = strlen(value);
  int size = r.size.w >= 110 || n <= 4 ? 32 : n == 5 ? 26 : 20;
  const char *font = size == 32 ? FONT_KEY_LECO_32_BOLD_NUMBERS
                     : size == 26 ? FONT_KEY_LECO_26_BOLD_NUMBERS_AM_PM : FONT_KEY_LECO_20_BOLD_NUMBERS;
  draw_text(ctx, value, font, GRect(r.origin.x, r.origin.y + (32 - size) / 2 + 8, r.size.w, 40),
            GTextAlignmentCenter, GColorWhite);
  draw_text(ctx, label, FONT_KEY_GOTHIC_14, GRect(r.origin.x, r.origin.y + r.size.h - 22, r.size.w, 18),
            GTextAlignmentCenter, UI_QUIET);
}

static void draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  int W = b.size.w, H = b.size.h;
  const SetView *v = screen_set();
  const CoreWorkout *w = &app_get()->plan->workout;
  char line[64];
  s_box_id[0] = s_box_id[1] = 0;
  fmt_waiting(line, sizeof line);
  // the live heart rate at the right of the top line, when openGym's "show heart rate" is on (Task 11);
  // text only: the fonts have no heart glyph
  // the "couldn't be read, skipped" note is told once, so it has the whole line (Task 11 review O)
  int bpm = (app_get()->plan->settings & OPT_SHOW_HR) && !app_get()->ss.skipped_n ? hr_now() : 0;
  if (bpm > 0) {
    char hr[12];
    snprintf(hr, sizeof hr, fmt_str(S_BPM), bpm);
    draw_text(ctx, hr, FONT_KEY_GOTHIC_14_BOLD, GRect(W - 58, 0, 52, 18), GTextAlignmentRight, UI_QUIET);
    draw_text(ctx, line, FONT_KEY_GOTHIC_14, GRect(6, 0, W - 70, 18), GTextAlignmentLeft, UI_QUIET);
  } else {
    draw_text(ctx, line, FONT_KEY_GOTHIC_14, GRect(6, 0, W - 12, 18), GTextAlignmentCenter, UI_QUIET);
  }
  if (v->kind == SET_ALL_DONE || v->kind == SET_PHONE_WK || v->kind == SET_NONE) {
    const char *t = v->kind == SET_ALL_DONE ? fmt_str(S_ALL_DONE) : v->kind == SET_PHONE_WK ? fmt_str(S_USE_PHONE) : "";
    draw_text(ctx, w->name, FONT_KEY_GOTHIC_18_BOLD, GRect(8, 30, W - 16, 24), GTextAlignmentCenter, UI_QUIET);
    draw_text(ctx, t, FONT_KEY_GOTHIC_28_BOLD, GRect(8, 70, W - 16, 70), GTextAlignmentCenter, UI_ACCENT);
    if (v->kind == SET_ALL_DONE)
      draw_text(ctx, fmt_str(S_ALL_DONE_HINT), FONT_KEY_GOTHIC_18, GRect(8, 150, W - 16, 40), GTextAlignmentCenter,
                GColorWhite);
    return;
  }
  const CoreEntry *e = &w->entries[v->ei];
  fmt_set_line(line, sizeof line, v);
  draw_text(ctx, line, FONT_KEY_GOTHIC_18_BOLD, GRect(6, 16, W - 12, 22), GTextAlignmentCenter,
            v->set_no ? UI_ACCENT : GColorOrange);
  draw_text(ctx, e->name, FONT_KEY_GOTHIC_24_BOLD, GRect(6, 36, W - 12, 52), GTextAlignmentCenter, GColorWhite);
  if (v->partner >= 0) {
    snprintf(line, sizeof line, fmt_str(S_SUPERSET), w->entries[v->partner].name);
    draw_text(ctx, line, FONT_KEY_GOTHIC_14, GRect(6, 88, W - 12, 18), GTextAlignmentCenter, UI_QUIET);
  }
  int by = 108, bh = 72;
  if (v->kind == SET_PHONE) {
    draw_text(ctx, fmt_str(S_LOG_ON_PHONE), FONT_KEY_GOTHIC_24_BOLD, GRect(8, by, W - 16, 60), GTextAlignmentCenter,
              UI_ACCENT);
    draw_text(ctx, fmt_str(S_SELECT_TO_PASS), FONT_KEY_GOTHIC_18, GRect(8, by + 64, W - 16, 24),
              GTextAlignmentCenter, UI_QUIET);
  } else if (v->has == BOX_S) {
    char sec[12];
    fmt_clock(sec, sizeof sec, v->sec);
    s_box[0] = GRect(W / 2 - 60, by, 120, bh);
    s_box_id[0] = BOX_S;
    draw_box(ctx, s_box[0], sec, fmt_str(S_SECONDS), true);
  } else {
    char wv[16], rv[8], unit[12];
    int n = 0;
    if (v->has & BOX_W) {
      core_fmt_weight(wv, sizeof wv, v->w);
      const char *u = e->unit == UNIT_LB ? "lb" : "kg";
      if (e->flags & EX_BODYWEIGHT) snprintf(unit, sizeof unit, fmt_str(S_ADDED), u);
      else snprintf(unit, sizeof unit, "%s", u);
      s_box_id[n++] = BOX_W;
    }
    if (v->has & BOX_R) {
      snprintf(rv, sizeof rv, "%d", v->r);
      s_box_id[n++] = BOX_R;
    }
    int bw = n == 2 ? (W - 24) / 2 : 120;
    for (int i = 0; i < n; i++) {
      int x = n == 2 ? 8 + i * (bw + 8) : W / 2 - bw / 2;
      s_box[i] = GRect(x, by, bw, bh);
      bool wbox = s_box_id[i] == BOX_W;
      draw_box(ctx, s_box[i], wbox ? wv : rv, wbox ? unit : fmt_str(S_REPS), v->focus == s_box_id[i]);
    }
  }
  const char *bottom = s_msg[0] ? s_msg : NULL;
  if (!bottom && e->last[0]) {
    snprintf(line, sizeof line, fmt_str(S_LAST_TIME), e->last);
    bottom = line;
  }
  if (bottom)
    draw_text(ctx, bottom, s_msg[0] ? FONT_KEY_GOTHIC_18_BOLD : FONT_KEY_GOTHIC_18, GRect(6, by + bh + 6, W - 12, H - by - bh - 6),
              GTextAlignmentCenter, s_msg[0] ? GColorOrange : UI_QUIET);
}

static void gone(void) { ui_set_remove(); }

// --- Hold: seconds counting up; Select (or a tap) stops and logs them, Back drops it.

static Window *s_hold;
static Layer *s_hold_canvas;
static time_t s_hold_from;
static int s_hold_kept = -1;  // a Stop that did not save: its seconds, shown still, for another try
static char s_hold_msg[64];   // why, Hold's own: Set's message timer cannot clear it (review T8 r3 R14)

static void hold_draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  char t[12];
  fmt_clock(t, sizeof t, s_hold_kept >= 0 ? s_hold_kept : (int)(time(NULL) - s_hold_from));
  draw_text(ctx, fmt_str(S_HOLD), FONT_KEY_GOTHIC_24_BOLD, GRect(0, 30, b.size.w, 30), GTextAlignmentCenter, UI_QUIET);
  draw_text(ctx, t, FONT_KEY_LECO_42_NUMBERS, GRect(0, 74, b.size.w, 50), GTextAlignmentCenter, UI_ACCENT);
  draw_text(ctx, s_hold_kept >= 0 ? s_hold_msg : fmt_str(S_STOP), FONT_KEY_GOTHIC_18,
            GRect(6, 140, b.size.w - 12, b.size.h - 140), GTextAlignmentCenter, s_hold_kept >= 0 ? GColorOrange : GColorWhite);
}
static void hold_tick(struct tm *t, TimeUnits u) {
  if (s_hold_canvas) layer_mark_dirty(s_hold_canvas);
}
static void hold_stop(void) {
  if (!s_hold) return;
  int sec = s_hold_kept >= 0 ? s_hold_kept : (int)(time(NULL) - s_hold_from);
  int r = screen_hold_stop((uint32_t)sec);
  if (r == OB_FULL || r == OB_FAIL) {
    // not saved: the hold stays with its seconds; Select tries again, Back drops it (review T8 r2)
    s_hold_kept = sec;
    snprintf(s_hold_msg, sizeof s_hold_msg, "%s", fmt_str(r == OB_FULL ? S_FULL : S_COULDNT_SAVE));
    if (s_hold_canvas) layer_mark_dirty(s_hold_canvas);
    return;
  }
  // logging may have synced and closed the screens: each is checked before it is touched (R4)
  if (s_hold) window_stack_remove(s_hold, true);
  if (!show_result(r)) gone();
  else if (s_canvas) layer_mark_dirty(s_canvas);
}
static void hold_select(ClickRecognizerRef rec, void *ctx) { hold_stop(); }
static void hold_clicks(void *ctx) { window_single_click_subscribe(BUTTON_ID_SELECT, hold_select); }
static void hold_touch(const TouchEvent *ev, void *ctx) {
  if (ev->type == TouchEvent_Liftoff && !ev->non_navigational) hold_stop();
}
static void hold_load(Window *w) {
  Layer *root = window_get_root_layer(w);
  window_set_background_color(w, GColorBlack);
  s_hold_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_hold_canvas, hold_draw);
  layer_add_child(root, s_hold_canvas);
  tick_timer_service_subscribe(SECOND_UNIT, hold_tick);
}
static void hold_appear(Window *w) { touch_service_subscribe(hold_touch, NULL); }
static void hold_disappear(Window *w) { touch_service_unsubscribe(); }
static void hold_unload(Window *w) {
  screen_hold_drop();  // gone without a saved Stop (Back): nothing logged
  s_hold_kept = -1;
  s_hold_msg[0] = 0;
  tick_timer_service_unsubscribe();
  layer_destroy(s_hold_canvas);
  s_hold_canvas = NULL;
  window_destroy(s_hold);
  s_hold = NULL;
}
static void hold_push(void) {
  if (s_hold || !screen_hold_begin()) return;
  s_hold_from = time(NULL);
  s_hold_kept = -1;
  s_hold = window_create();
  window_set_window_handlers(s_hold, (WindowHandlers){
    .load = hold_load, .appear = hold_appear, .disappear = hold_disappear, .unload = hold_unload });
  window_set_click_config_provider(s_hold, hold_clicks);
  window_stack_push(s_hold, true);
  ui_heap("hold");
}

// --- The set menu: Skip set (with a set or phone-only exercise shown), Finish, Discard (Task 10)

enum { ITEM_SKIP, ITEM_FINISH, ITEM_DISCARD };
static Window *s_menu_win;
static MenuLayer *s_menu;
static int s_items[3], s_n_items;  // what the menu offers, fixed when it opens
static uint16_t menu_rows(MenuLayer *m, uint16_t s, void *ctx) { return (uint16_t)s_n_items; }
static void menu_draw(GContext *ctx, const Layer *cell, MenuIndex *idx, void *data) {
  int it = s_items[idx->row];
  menu_cell_basic_draw(ctx, cell, fmt_str(it == ITEM_SKIP ? S_SKIP_SET : it == ITEM_FINISH ? S_FINISH : S_DISCARD), NULL,
                       NULL);
}
static void menu_select(MenuLayer *m, MenuIndex *idx, void *ctx) {
  int it = s_items[idx->row];
  if (it != ITEM_SKIP) {
    // Finish or the Discard confirm, bound to the workout Set was drawn for (screen.c)
    if (s_menu_win) window_stack_remove(s_menu_win, false);
    if (screen_set_bound()) {
      // refused: nothing is pushed
      if (it == ITEM_FINISH ? screen_menu_finish() : screen_menu_discard()) ui_finish_push(it == ITEM_DISCARD);
    } else {
      gone();
    }
    return;
  }
  int r = screen_set_skip();
  if (s_menu_win) window_stack_remove(s_menu_win, true);
  if (r == OB_FULL) msg_show(fmt_str(S_SKIPS_FULL));
  else if (r != OB_OK && !show_result(r)) gone();
  if (s_canvas) layer_mark_dirty(s_canvas);
}
static void menu_load(Window *w) {
  Layer *root = window_get_root_layer(w);
  s_menu = menu_layer_create(layer_get_bounds(root));
  menu_layer_set_normal_colors(s_menu, GColorBlack, GColorWhite);
  menu_layer_set_highlight_colors(s_menu, UI_ACCENT, GColorBlack);
  menu_layer_set_callbacks(s_menu, NULL, (MenuLayerCallbacks){
    .get_num_rows = menu_rows, .draw_row = menu_draw, .select_click = menu_select });
  menu_layer_set_click_config_onto_window(s_menu, w);
  layer_add_child(root, menu_layer_get_layer(s_menu));
}
static void menu_unload(Window *w) {
  menu_layer_destroy(s_menu);
  window_destroy(s_menu_win);
  s_menu_win = NULL;
}
static void menu_push(void) {
  if (s_menu_win) return;
  const SetView *v = screen_set_last();
  if (v->kind != SET_ROW && v->kind != SET_PHONE && v->kind != SET_ALL_DONE) return;
  s_n_items = 0;
  if (v->kind != SET_ALL_DONE) s_items[s_n_items++] = ITEM_SKIP;
  s_items[s_n_items++] = ITEM_FINISH;
  s_items[s_n_items++] = ITEM_DISCARD;
  s_menu_win = window_create();
  window_set_window_handlers(s_menu_win, (WindowHandlers){ .load = menu_load, .unload = menu_unload });
  window_stack_push(s_menu_win, true);
}

// --- Set's buttons and taps

// Handlers read screen_set_last (the view as drawn); screen_set() is for draw() only (screen.h).
static void after_press(int r) {
  if (r == SCREEN_GONE) gone();
  else if (s_canvas) layer_mark_dirty(s_canvas);
}
static void on_up(ClickRecognizerRef r, void *ctx) { after_press(screen_set_turn(1)); }
static void on_down(ClickRecognizerRef r, void *ctx) { after_press(screen_set_turn(-1)); }
static void on_select(ClickRecognizerRef r, void *ctx) {
  const SetView *v = screen_set_last();
  if (v->kind == SET_ROW && v->has == BOX_S) {
    hold_push();
    return;
  }
  if (v->kind == SET_ALL_DONE) {  // "Select to finish": Finish opens (ui_refresh)
    after_press(screen_set_select());
    return;
  }
  if (v->kind != SET_ROW && v->kind != SET_PHONE) return;
  int res = screen_set_select();
  if (!show_result(res)) {
    gone();
    return;
  }
  if (s_canvas) layer_mark_dirty(s_canvas);  // logging may have synced and closed Set (R4)
}
static void on_long_select(ClickRecognizerRef r, void *ctx) { after_press(screen_set_switch()); }
static void on_long_up(ClickRecognizerRef r, void *ctx) { menu_push(); }
static void on_back(ClickRecognizerRef r, void *ctx) {
  // All done: back to Start. Otherwise Back leaves the app (the spec): every set is already kept.
  if (screen_set_last()->kind == SET_ALL_DONE) gone();
  else window_stack_pop_all(true);
}
static void clicks(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_UP, on_up);
  window_long_click_subscribe(BUTTON_ID_UP, 600, on_long_up, NULL);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 120, on_down);
  window_single_click_subscribe(BUTTON_ID_SELECT, on_select);
  window_long_click_subscribe(BUTTON_ID_SELECT, 500, on_long_select, NULL);
  window_single_click_subscribe(BUTTON_ID_BACK, on_back);
}
static void on_touch(const TouchEvent *ev, void *ctx) {
  if (ev->type != TouchEvent_Liftoff || ev->non_navigational) return;
  for (int i = 0; i < 2; i++)
    if (s_box_id[i] && grect_contains_point(&s_box[i], &GPoint(ev->x, ev->y))) {
      int moved = screen_set_last()->focus != s_box_id[i] ? screen_set_switch() : 0;
      after_press(moved);
    }
}

static void load(Window *w) {
  Layer *root = window_get_root_layer(w);
  window_set_background_color(w, GColorBlack);
  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, draw);
  layer_add_child(root, s_canvas);
}
// Set on top again (Hold or the menu gone): the screens are worked out again
// after this callback, so a rest that started or paused meanwhile comes up (brief 20).
static AppTimer *s_refresh;
static void refresh_later(void *data) {
  s_refresh = NULL;
  ui_refresh();
}
static void appear(Window *w) {
  touch_service_subscribe(on_touch, NULL);
  if (!s_refresh) s_refresh = app_timer_register(0, refresh_later, NULL);
}
static void disappear(Window *w) { touch_service_unsubscribe(); }
static void unload(Window *w) {
  if (s_msg_timer) app_timer_cancel(s_msg_timer);
  s_msg_timer = NULL;
  s_msg[0] = 0;
  layer_destroy(s_canvas);
  s_canvas = NULL;
  window_destroy(s_win);
  s_win = NULL;
}

void ui_set_push(void) {
  if (s_win) return;
  screen_set_open();  // Set belongs to the workout running now
  s_win = window_create();
  window_set_window_handlers(s_win, (WindowHandlers){
    .load = load, .appear = appear, .disappear = disappear, .unload = unload });
  window_set_click_config_provider(s_win, clicks);
  window_stack_push(s_win, true);
  ui_heap("set");
}

void ui_set_remove(void) {
  if (s_hold) window_stack_remove(s_hold, false);
  if (s_menu_win) window_stack_remove(s_menu_win, false);
  if (s_win) window_stack_remove(s_win, true);
}

void ui_set_reload(void) {
  if (s_canvas) layer_mark_dirty(s_canvas);
  if (s_hold_canvas) layer_mark_dirty(s_hold_canvas);
}

bool ui_set_shown(void) { return s_win != NULL; }
bool ui_set_on_top(void) { return s_win && window_stack_get_top_window() == s_win; }

void ui_hr_changed(void) {
  if (s_canvas) layer_mark_dirty(s_canvas);  // only redrawn: the view and its frame stay as drawn
}

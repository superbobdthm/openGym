// ui_rest.c: the rest after a set (spec "Screens", Rest): the countdown, a draining bar, and the set up
// next with its numbers. Up +15 s, Down -15 s (a skip at 15 s or less), Select skips, Back leaves the
// app (the rest keeps running, its alarm set). What it shows and what the buttons do is screen.c's.
//
// PEBBLE: the countdown is redrawn by an AppTimer, not the tick timer service: a Hold screen going
// away under it would unsubscribe the one tick handler the app has (review of the Task 9 brief).
#include "ui.h"
#include "fmt.h"
#include "screen.h"
#include "hr.h"

static Window *s_win;
static Layer *s_canvas;
static AppTimer *s_redraw, *s_msg_timer;
static char s_msg[32];

static void draw_text(GContext *ctx, const char *t, const char *font, GRect r, GTextAlignment al, GColor c) {
  graphics_context_set_text_color(ctx, c);
  graphics_draw_text(ctx, t, fonts_get_system_font(font), r, GTextOverflowModeTrailingEllipsis, al, NULL);
}

static void draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  int W = b.size.w, H = b.size.h;
  const RestView *v = screen_rest();
  if (v->kind == REST_HIDE) return;  // over: ui_refresh takes the screen away
  char t[16];
  bool paused = v->kind == REST_PAUSED_VIEW;
  draw_text(ctx, fmt_str(paused ? S_REST_PAUSED : S_REST), FONT_KEY_GOTHIC_18_BOLD, GRect(6, 8, W - 12, 24),
            GTextAlignmentCenter, paused ? GColorOrange : UI_QUIET);
  fmt_clock(t, sizeof t, v->left);
  draw_text(ctx, t, FONT_KEY_LECO_42_NUMBERS, GRect(0, 36, W, 50), GTextAlignmentCenter, UI_ACCENT);
  int bpm = (app_get()->plan->settings & OPT_SHOW_HR) ? hr_now() : 0;  // between the clock and the bar (Task 11)
  if (bpm > 0) {
    char hr[12];
    snprintf(hr, sizeof hr, fmt_str(S_BPM), bpm);
    draw_text(ctx, hr, FONT_KEY_GOTHIC_14_BOLD, GRect(0, 78, W, 18), GTextAlignmentCenter, UI_QUIET);
  }
  // the bar drains from the right as the rest runs down
  GRect bar = GRect(16, 96, W - 32, 8);
  graphics_context_set_fill_color(ctx, UI_TILE);
  graphics_fill_rect(ctx, bar, 4, GCornersAll);
  int fill = v->total > 0 ? bar.size.w * v->left / v->total : 0;
  if (fill > 0) {
    graphics_context_set_fill_color(ctx, paused ? GColorOrange : UI_ACCENT);
    graphics_fill_rect(ctx, GRect(bar.origin.x, bar.origin.y, fill, bar.size.h), 4, GCornersAll);
  }
  const SetView *n = &v->next;
  if (n->kind == SET_ROW || n->kind == SET_PHONE) {
    const CoreEntry *e = &app_get()->plan->workout.entries[n->ei];
    draw_text(ctx, fmt_str(S_UP_NEXT), FONT_KEY_GOTHIC_14, GRect(6, 114, W - 12, 18), GTextAlignmentCenter, UI_QUIET);
    draw_text(ctx, e->name, FONT_KEY_GOTHIC_18_BOLD, GRect(6, 130, W - 12, 24), GTextAlignmentCenter, GColorWhite);
    char line[48], nums[32] = "";
    fmt_set_line(line, sizeof line, n);
    if (n->kind == SET_ROW) {
      char wv[16];
      if (n->has == BOX_S) fmt_clock(nums, sizeof nums, n->sec);
      else if ((n->has & BOX_W) && (n->has & BOX_R)) {
        core_fmt_weight(wv, sizeof wv, n->w);
        snprintf(nums, sizeof nums, "%s %s x %d", wv, e->unit == UNIT_LB ? "lb" : "kg", n->r);
      } else if (n->has & BOX_R) snprintf(nums, sizeof nums, "%d %s", n->r, fmt_str(S_REPS));
      else if (n->has & BOX_W) {
        core_fmt_weight(wv, sizeof wv, n->w);
        snprintf(nums, sizeof nums, "%s %s", wv, e->unit == UNIT_LB ? "lb" : "kg");
      }
    }
    char both[80];
    snprintf(both, sizeof both, nums[0] ? "%s  %s" : "%s", line, nums);
    draw_text(ctx, both, FONT_KEY_GOTHIC_18, GRect(6, 154, W - 12, 22), GTextAlignmentCenter, UI_QUIET);
  }
  const char *foot = s_msg[0] ? s_msg : v->no_alarm ? fmt_str(S_NO_ALARM) : NULL;
  if (foot) draw_text(ctx, foot, FONT_KEY_GOTHIC_14, GRect(6, H - 22, W - 12, 20), GTextAlignmentCenter, GColorOrange);
}

static void redraw(void *data) {
  s_redraw = app_timer_register(1000, redraw, NULL);
  if (s_canvas) layer_mark_dirty(s_canvas);
}

static void msg_clear(void *data) {
  s_msg_timer = NULL;
  s_msg[0] = 0;
  if (s_canvas) layer_mark_dirty(s_canvas);
}

// A press answers the rest drawn: moved since (a sync, its end) only redraws (screen.h).
static void after(int r) {
  if (r == OB_FAIL) {
    snprintf(s_msg, sizeof s_msg, "%s", fmt_str(S_COULDNT_SAVE));
    if (s_msg_timer) app_timer_cancel(s_msg_timer);
    s_msg_timer = app_timer_register(3000, msg_clear, NULL);
  }
  if (s_canvas) layer_mark_dirty(s_canvas);
}
static void on_up(ClickRecognizerRef r, void *ctx) { after(screen_rest_add(15)); }
static void on_down(ClickRecognizerRef r, void *ctx) { after(screen_rest_add(-15)); }
static void on_select(ClickRecognizerRef r, void *ctx) { after(screen_rest_skip()); }
static void on_back(ClickRecognizerRef r, void *ctx) { window_stack_pop_all(true); }  // leaves; the rest runs on
static void clicks(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_UP, on_up);
  window_single_click_subscribe(BUTTON_ID_DOWN, on_down);
  window_single_click_subscribe(BUTTON_ID_SELECT, on_select);
  window_single_click_subscribe(BUTTON_ID_BACK, on_back);
}

static void load(Window *w) {
  Layer *root = window_get_root_layer(w);
  window_set_background_color(w, GColorBlack);
  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, draw);
  layer_add_child(root, s_canvas);
  s_redraw = app_timer_register(1000, redraw, NULL);
}
static void unload(Window *w) {
  if (s_redraw) app_timer_cancel(s_redraw);
  if (s_msg_timer) app_timer_cancel(s_msg_timer);
  s_redraw = s_msg_timer = NULL;
  s_msg[0] = 0;
  layer_destroy(s_canvas);
  s_canvas = NULL;
  window_destroy(s_win);
  s_win = NULL;
}

void ui_rest_push(void) {
  if (s_win) return;
  s_win = window_create();
  window_set_window_handlers(s_win, (WindowHandlers){ .load = load, .unload = unload });
  window_set_click_config_provider(s_win, clicks);
  window_stack_push(s_win, true);
  ui_heap("rest");
}
void ui_rest_remove(void) {
  if (s_win) window_stack_remove(s_win, true);
}
void ui_rest_reload(void) {
  if (s_canvas) layer_mark_dirty(s_canvas);
}
bool ui_rest_shown(void) { return s_win != NULL; }

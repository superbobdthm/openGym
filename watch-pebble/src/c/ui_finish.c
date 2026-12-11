// ui_finish.c: Finish ("Finish and save?") and the menu's Discard confirm ("Discard this workout?"),
// each a window over Set, bound to the workout it opened for (screen.c). Finish: Select finishes,
// Down (or Back) goes back to Set. Discard: Select discards, Back keeps the workout. A press after
// what is shown changed only redraws; ui_refresh takes them away when the workout is gone.
#include "ui.h"
#include "fmt.h"
#include "screen.h"

typedef struct {
  Window *win;
  Layer *canvas;
  AppTimer *msg_timer;
  char msg[64];
  bool discard;
} EndWin;
static EndWin s_w[2];  // [0] Finish, [1] Discard

static void draw_text(GContext *ctx, const char *t, const char *font, GRect r, GTextAlignment al, GColor c) {
  graphics_context_set_text_color(ctx, c);
  graphics_draw_text(ctx, t, fonts_get_system_font(font), r, GTextOverflowModeTrailingEllipsis, al, NULL);
}

static EndWin *of_layer(Layer *layer) { return *(EndWin **)layer_get_data(layer); }

static void draw(Layer *layer, GContext *ctx) {
  EndWin *e = of_layer(layer);
  GRect b = layer_get_bounds(layer);
  int W = b.size.w, H = b.size.h;
  const FinishView *v = e->discard ? screen_discard() : screen_finish();
  if (v->kind != FIN_SHOW) return;  // its workout is gone: ui_refresh takes the window away
  char t[96];
  draw_text(ctx, fmt_str(e->discard ? S_DISCARD_Q : S_FINISH_Q), FONT_KEY_GOTHIC_24_BOLD, GRect(6, 6, W - 12, 30),
            GTextAlignmentCenter, e->discard ? GColorOrange : GColorWhite);
  draw_text(ctx, v->sum.name, FONT_KEY_GOTHIC_18, GRect(6, 38, W - 12, 24), GTextAlignmentCenter, UI_QUIET);
  if (v->sum.sets == 1) snprintf(t, sizeof t, "%s", fmt_str(S_ONE_SET_DONE));
  else snprintf(t, sizeof t, fmt_str(S_SETS_DONE), (int)v->sum.sets);
  draw_text(ctx, t, FONT_KEY_GOTHIC_28_BOLD, GRect(6, 64, W - 12, 34), GTextAlignmentCenter, UI_ACCENT);
  if (!e->discard && (v->sum.cut_entries || v->sum.cut_sets)) {  // a cut workout is not taken for done
    snprintf(t, sizeof t, fmt_str(S_NOT_ON_WATCH), (int)v->sum.cut_entries, (int)v->sum.cut_sets);
    draw_text(ctx, t, FONT_KEY_GOTHIC_14, GRect(8, 102, W - 16, 48), GTextAlignmentCenter, GColorWhite);
  }
  if (e->msg[0]) {
    draw_text(ctx, e->msg, FONT_KEY_GOTHIC_18_BOLD, GRect(8, H - 92, W - 16, 48), GTextAlignmentCenter, GColorOrange);
  } else {
    fmt_waiting(t, sizeof t);
    draw_text(ctx, t, FONT_KEY_GOTHIC_14, GRect(6, H - 62, W - 12, 18), GTextAlignmentCenter, UI_QUIET);
  }
  draw_text(ctx, fmt_str(e->discard ? S_DISCARD_KEYS : S_FINISH_KEYS), FONT_KEY_GOTHIC_14, GRect(6, H - 40, W - 12, 36),
            GTextAlignmentCenter, UI_QUIET);
}

static void msg_clear(void *data) {
  EndWin *e = data;
  e->msg_timer = NULL;
  e->msg[0] = 0;
  if (e->canvas) layer_mark_dirty(e->canvas);
}
static void msg_show(EndWin *e, const char *text) {
  snprintf(e->msg, sizeof e->msg, "%s", text);
  if (e->msg_timer) app_timer_cancel(e->msg_timer);
  e->msg_timer = app_timer_register(4000, msg_clear, e);
  if (e->canvas) layer_mark_dirty(e->canvas);
}

static void on_select(ClickRecognizerRef r, void *ctx) {
  EndWin *e = ctx;
  int res = e->discard ? screen_discard_select() : screen_finish_select();
  // OB_OK: the workout ended; ui_refresh (from app_changed) has already put the summary or Start up
  if (res == OB_OK) vibes_short_pulse();
  else if (res == OB_FULL) msg_show(e, fmt_str(S_FULL));
  else if (res == OB_FAIL) msg_show(e, fmt_str(S_COULDNT_SAVE));
  else if (res == SCREEN_MOVED) msg_show(e, fmt_str(S_UPDATED));
  else if (e->win) window_stack_remove(e->win, true);  // SCREEN_GONE
}
static void on_down(ClickRecognizerRef r, void *ctx) {
  EndWin *e = ctx;
  if (!e->discard && e->win) window_stack_remove(e->win, true);  // back to Set ("All sets done")
}
static void clicks(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_SELECT, on_select);
  window_single_click_subscribe(BUTTON_ID_DOWN, on_down);
}

static void load(Window *w) {
  EndWin *e = window_get_user_data(w);
  Layer *root = window_get_root_layer(w);
  window_set_background_color(w, GColorBlack);
  e->canvas = layer_create_with_data(layer_get_bounds(root), sizeof(EndWin *));
  *(EndWin **)layer_get_data(e->canvas) = e;
  layer_set_update_proc(e->canvas, draw);
  layer_add_child(root, e->canvas);
}
static void unload(Window *w) {
  EndWin *e = window_get_user_data(w);
  if (e->msg_timer) app_timer_cancel(e->msg_timer);
  e->msg_timer = NULL;
  e->msg[0] = 0;
  layer_destroy(e->canvas);
  e->canvas = NULL;
  window_destroy(e->win);
  e->win = NULL;
}

void ui_finish_push(bool discard) {
  EndWin *e = &s_w[discard ? 1 : 0];
  if (e->win) return;
  e->discard = discard;
  e->win = window_create();
  window_set_user_data(e->win, e);
  window_set_window_handlers(e->win, (WindowHandlers){ .load = load, .unload = unload });
  window_set_click_config_provider_with_context(e->win, clicks, e);
  window_stack_push(e->win, true);
  ui_heap(discard ? "discard" : "finish");
}

void ui_finish_remove(void) {
  for (int i = 0; i < 2; i++)
    if (s_w[i].win) window_stack_remove(s_w[i].win, false);
}

void ui_finish_reload(void) {
  for (int i = 0; i < 2; i++)
    if (s_w[i].canvas) layer_mark_dirty(s_w[i].canvas);
}

bool ui_finish_shown(void) { return s_w[0].win || s_w[1].win; }

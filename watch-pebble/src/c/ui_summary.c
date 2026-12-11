// ui_summary.c: a workout's summary, once, after Finish on the watch or when it ended on the phone
// (spec "Screens", Summary): time, sets, volume, heart rate avg / max when there were readings, PRs,
// and the waiting line. Any button or a tap closes it to Start.
#include "ui.h"
#include "fmt.h"
#include "screen.h"

static Window *s_win;
static Layer *s_canvas;

static void draw_text(GContext *ctx, const char *t, const char *font, GRect r, GTextAlignment al, GColor c) {
  graphics_context_set_text_color(ctx, c);
  graphics_draw_text(ctx, t, fonts_get_system_font(font), r, GTextOverflowModeTrailingEllipsis, al, NULL);
}

static void row(GContext *ctx, int W, int y, const char *label, const char *value) {
  draw_text(ctx, label, FONT_KEY_GOTHIC_18, GRect(10, y, W / 2 - 10, 24), GTextAlignmentLeft, UI_QUIET);
  draw_text(ctx, value, FONT_KEY_GOTHIC_18_BOLD, GRect(W / 2 - 20, y, W / 2 + 10, 24), GTextAlignmentRight, GColorWhite);
}

static void draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  int W = b.size.w, H = b.size.h;
  const AppEnded *s = screen_summary();
  if (!s) return;  // closed: ui_refresh takes the window away
  const CoreSummary *m = &s->sum;
  char t[48];
  draw_text(ctx, fmt_str(s->here ? S_SAVED : S_ENDED_ON_PHONE), FONT_KEY_GOTHIC_18_BOLD, GRect(6, 4, W - 12, 24),
            GTextAlignmentCenter, s->here ? UI_ACCENT : GColorOrange);
  draw_text(ctx, m->name, FONT_KEY_GOTHIC_24_BOLD, GRect(6, 24, W - 12, 30), GTextAlignmentCenter, GColorWhite);
  int y = 60;
  fmt_duration(t, sizeof t, m->duration_s);
  row(ctx, W, y, fmt_str(S_TIME), t);
  y += 26;
  snprintf(t, sizeof t, "%d", (int)m->sets);
  row(ctx, W, y, fmt_str(S_SETS), t);
  y += 26;
  fmt_volume(t, sizeof t, m->volume, m->unit);
  row(ctx, W, y, fmt_str(S_VOLUME), t);
  y += 26;
  if (m->hr_avg > 0) {
    snprintf(t, sizeof t, fmt_str(S_HR_AVG_MAX), (int)m->hr_avg, (int)m->hr_max);
    row(ctx, W, y, fmt_str(S_HEART), t);
    y += 26;
  }
  if (m->prs > 0) {
    snprintf(t, sizeof t, "%d", (int)m->prs);
    row(ctx, W, y, fmt_str(S_PRS), t);
  }
  fmt_waiting(t, sizeof t);
  draw_text(ctx, t, FONT_KEY_GOTHIC_14, GRect(6, H - 22, W - 12, 18), GTextAlignmentCenter, UI_QUIET);
}

static void close_it(void) {
  screen_summary_close();
  ui_refresh();  // takes this window away: Start is under it
}
static void on_any(ClickRecognizerRef r, void *ctx) { close_it(); }
static void clicks(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_UP, on_any);
  window_single_click_subscribe(BUTTON_ID_SELECT, on_any);
  window_single_click_subscribe(BUTTON_ID_DOWN, on_any);
  window_single_click_subscribe(BUTTON_ID_BACK, on_any);
}
static void on_touch(const TouchEvent *ev, void *ctx) {
  if (ev->type == TouchEvent_Liftoff && !ev->non_navigational) close_it();
}

static void load(Window *w) {
  Layer *root = window_get_root_layer(w);
  window_set_background_color(w, GColorBlack);
  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, draw);
  layer_add_child(root, s_canvas);
}
static void appear(Window *w) { touch_service_subscribe(on_touch, NULL); }
static void disappear(Window *w) { touch_service_unsubscribe(); }
static void unload(Window *w) {
  layer_destroy(s_canvas);
  s_canvas = NULL;
  window_destroy(s_win);
  s_win = NULL;
}

void ui_summary_push(void) {
  if (s_win) return;
  s_win = window_create();
  window_set_window_handlers(s_win, (WindowHandlers){
    .load = load, .appear = appear, .disappear = disappear, .unload = unload });
  window_set_click_config_provider(s_win, clicks);
  window_stack_push(s_win, true);
  ui_heap("summary");
}

void ui_summary_remove(void) {
  if (s_win) window_stack_remove(s_win, true);
}

void ui_summary_reload(void) {
  if (s_canvas) layer_mark_dirty(s_canvas);
}

bool ui_summary_shown(void) { return s_win != NULL; }

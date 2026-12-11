// main.c: the app's entry point: the state loaded, the right screen up, the phone link opened.
//
// PEBBLE: every watch app has this shape: init (make windows, push the first), app_event_loop()
// (the SDK runs the app, calling back on buttons, timers and messages), deinit (free it all). When
// the last window leaves the stack (Back on it), the app closes; everything it keeps is already saved.
#include <pebble.h>
#include "app.h"
#include "link.h"
#include "screen.h"
#include "ui.h"

static Window *s_error;
static TextLayer *s_error_text;

void ui_heap(const char *where) {
  APP_LOG(APP_LOG_LEVEL_INFO, "heap free %d (%s)", (int)heap_bytes_free(), where);
}

// The screens that fit the state: "Pair me" alone, or Start at the bottom with Set over it when the
// owner opened it, and the pairing question over everything while it is open. A new screen goes on
// before the old one comes off, so the stack is never empty (that would close the app).
void ui_refresh(void) {
  App *a = app_get();
  if (!a->plan) return;
  if (app_needs_pairing()) {
    // "Pair me" alone: nothing under it to go Back to, and nothing that could start a workout
    if (!ui_pair_shown()) ui_pair_push();
    ui_prompt_remove();
    ui_summary_remove();
    ui_finish_remove();
    ui_set_remove();
    ui_start_remove();
    return;
  }
  if (!ui_start_shown()) ui_start_push();
  ui_pair_remove();
  // A workout's summary, once (Finish here, or ended on the phone): Set and all over it go first,
  // and it goes under the pairing question, which is put back over it below (Task 10 brief 6).
  if (screen_summary()) {
    ui_finish_remove();
    ui_rest_remove();
    ui_set_remove();
    if (!ui_summary_shown()) {
      ui_prompt_remove();
      ui_summary_push();
    }
  } else {
    ui_summary_remove();
  }
  // Set stays only while a workout runs (else Start shows why). Not screen_set() here: that marks a
  // view as drawn, and Select acts on what was drawn.
  if (ui_set_shown() && !screen_set_bound()) ui_set_remove();  // or another workout runs now (R2)
  if (!ui_set_shown() || !screen_set_bound()) ui_finish_remove();  // they belong to Set
  // the last set logged (or Select on "All sets done"): Finish over Set, once (brief 1)
  if (screen_finish_take() && ui_set_shown() && !ui_finish_shown()) ui_finish_push(false);
  // Rest over Set while a rest runs or is paused; it comes up only when Set is on top, so it waits
  // for Hold, the menu and the pairing question to go (Task 9 brief 13, 20).
  if (ui_rest_shown() && (!screen_rest_up() || !ui_set_shown())) ui_rest_remove();
  if (!ui_rest_shown() && screen_rest_up() && ui_set_on_top()) ui_rest_push();
  if (a->ss.prompt) {
    if (!ui_prompt_shown()) ui_prompt_push();
    else ui_prompt_reload();
  } else {
    ui_prompt_remove();
  }
  ui_start_reload();
  ui_set_reload();
  ui_rest_reload();
  ui_finish_reload();
  ui_summary_reload();
  // a rest's wakeup that ended it (put off with the replay): the app opens on the next set
  if (!screen_summary() && screen_open_on_set(false) && !ui_set_shown()) {  // taken even with Set up, so it never lingers
    ui_set_push();
    ui_refresh();
  }
}

static void error_screen(const char *text) {
  s_error = window_create();
  window_set_background_color(s_error, GColorBlack);
  Layer *root = window_get_root_layer(s_error);
  GRect b = layer_get_bounds(root);
  s_error_text = text_layer_create(GRect(8, 40, b.size.w - 16, b.size.h - 48));
  text_layer_set_text(s_error_text, text);
  text_layer_set_font(s_error_text, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD));
  text_layer_set_text_color(s_error_text, GColorWhite);
  text_layer_set_background_color(s_error_text, GColorClear);
  layer_add_child(root, text_layer_get_layer(s_error_text));
  window_stack_push(s_error, true);
}

static void init(void) {
  int r = app_init();
  if (r != APP_OK) {
    error_screen(r == APP_NO_STORAGE ? "Couldn't open the watch's storage. Close openGym and open it again."
                                     : "Not enough memory to open openGym.");
    return;
  }
  // PEBBLE: on the Time 2, opt in to the system's touch navigation: a tap on a MenuLayer row is a
  // Select on it (Start's routines). The Set and Hold screens take taps themselves (touch_service).
  app_touch_navigation_enable(true);
  ui_refresh();
  // A rest still running, or its wakeup that just ended it: the app opens on Set (and Rest over it),
  // but not over the pairing question (review T9 R5).
  if (!ui_set_shown() && screen_open_on_set(true)) {
    ui_set_push();
    ui_refresh();
  }
  link_init();  // last: JS's first status may come at once and needs everything above
}

static void deinit(void) {
  if (s_error) {
    text_layer_destroy(s_error_text);
    window_destroy(s_error);
    return;
  }
  link_deinit();
  app_deinit();
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}

// main.c: the app's entry point: the state loaded, the right screen up, the phone link opened.
//
// PEBBLE: every watch app has this shape: init (make windows, push the first), app_event_loop()
// (the SDK runs the app, calling back on buttons, timers and messages), deinit (free it all). When
// the last window leaves the stack (Back on it), the app closes; everything it keeps is already saved.
#include <pebble.h>
#include "app.h"
#include "link.h"
#include "ui.h"

static Window *s_error;
static TextLayer *s_error_text;

// The screen that fits the state on top: "Pair me" or the debug menu. A new screen goes on before
// the old one comes off, so the stack is never empty (that would close the app).
void ui_refresh(void) {
  if (!app_get()->plan) return;
  if (app_needs_pairing()) {
    if (!ui_pair_shown()) ui_pair_push();
    ui_debug_remove();
  } else {
    if (!ui_debug_shown()) ui_debug_push();
    else ui_debug_reload();
    ui_pair_remove();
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
  ui_refresh();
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

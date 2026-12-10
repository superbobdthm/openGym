// main.c: the app's entry point. Task 1 only opens a blank window; app.c takes over in Task 7.
//
// PEBBLE: every watch app has this shape: init (make windows, push the first), app_event_loop()
// (the SDK runs the app, calling back on buttons, timers and messages), deinit (free it all).
#include <pebble.h>

static Window *s_window;

static void init(void) {
  s_window = window_create();
  window_stack_push(s_window, true);
}

static void deinit(void) {
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}

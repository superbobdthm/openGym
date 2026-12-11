// ui_pair.c: "Pair me", while this watch has no pairing and no plan.
//
// PEBBLE: a Window is one screen; it holds Layers, drawn in the order they were added. A TextLayer
// draws text in a rectangle, here laid out from the window's own bounds (200 x 228 on the Time 2).
#include "ui.h"

static Window *s_win;
static TextLayer *s_title, *s_body;

static void load(Window *w) {
  Layer *root = window_get_root_layer(w);
  GRect b = layer_get_bounds(root);
  window_set_background_color(w, GColorBlack);
  s_title = text_layer_create(GRect(8, 8, b.size.w - 16, 36));
  text_layer_set_text(s_title, "Pair me first");
  text_layer_set_font(s_title, fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD));
  text_layer_set_text_color(s_title, UI_ACCENT);
  text_layer_set_background_color(s_title, GColorClear);
  layer_add_child(root, text_layer_get_layer(s_title));
  s_body = text_layer_create(GRect(8, 48, b.size.w - 16, b.size.h - 56));
  text_layer_set_text(s_body, "In openGym: Settings, Watches, Zepp OS watch, Pair a watch.\n\n"
                              "Then in the Pebble app: openGym, Settings. Type your openGym address and the code.");
  text_layer_set_font(s_body, fonts_get_system_font(FONT_KEY_GOTHIC_18));
  text_layer_set_text_color(s_body, GColorWhite);
  text_layer_set_background_color(s_body, GColorClear);
  layer_add_child(root, text_layer_get_layer(s_body));
}

static void unload(Window *w) {
  text_layer_destroy(s_title);
  text_layer_destroy(s_body);
  window_destroy(s_win);
  s_win = NULL;
}

void ui_pair_push(void) {
  if (s_win) return;
  s_win = window_create();
  window_set_window_handlers(s_win, (WindowHandlers){ .load = load, .unload = unload });
  window_stack_push(s_win, true);
}

void ui_pair_remove(void) {
  if (s_win) window_stack_remove(s_win, false);  // unload destroys it
}

bool ui_pair_shown(void) { return s_win != NULL; }

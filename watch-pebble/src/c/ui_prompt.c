// ui_prompt.c: the pairing question, over every other screen while it is open: sets logged under an
// earlier pairing wait for the owner's word. Select sends them to this account; long Down asks
// again, and a second long Down deletes them.
#include "ui.h"
#include "fmt.h"

static Window *s_win;
static TextLayer *s_text, *s_keys;
static char s_q[120];
static bool s_armed;  // the first long Down: "Delete them for good?"

static void fill(void) {
  App *a = app_get();
  if (a->unsent_sets == 1) snprintf(s_q, sizeof s_q, "%s", fmt_str(S_PROMPT_ONE));
  else if (a->unsent_sets > 1) snprintf(s_q, sizeof s_q, fmt_str(S_PROMPT_SETS), a->unsent_sets);
  else snprintf(s_q, sizeof s_q, "%s", fmt_str(S_PROMPT_OTHER));
  text_layer_set_text(s_text, s_q);
  text_layer_set_text(s_keys, fmt_str(s_armed ? S_PROMPT_SURE : S_PROMPT_KEYS));
}

static void on_select(ClickRecognizerRef r, void *ctx) {
  s_armed = false;
  app_resolve_prompt(true);  // ui_refresh takes this window away once the question is gone
}
static void on_long_down(ClickRecognizerRef r, void *ctx) {
  if (!s_armed) {
    s_armed = true;
    fill();
    return;
  }
  s_armed = false;
  app_resolve_prompt(false);
}
static void on_other(ClickRecognizerRef r, void *ctx) {
  if (s_armed) {
    s_armed = false;
    fill();
  }
}
static void on_back(ClickRecognizerRef r, void *ctx) { window_stack_pop_all(true); }  // leaves: it asks again
static void clicks(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_BACK, on_back);
  window_single_click_subscribe(BUTTON_ID_SELECT, on_select);
  window_long_click_subscribe(BUTTON_ID_DOWN, 700, on_long_down, NULL);
  window_single_click_subscribe(BUTTON_ID_UP, on_other);
}

static void load(Window *w) {
  Layer *root = window_get_root_layer(w);
  GRect b = layer_get_bounds(root);
  window_set_background_color(w, GColorBlack);
  s_text = text_layer_create(GRect(8, 16, b.size.w - 16, 130));
  text_layer_set_font(s_text, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD));
  text_layer_set_text_color(s_text, GColorWhite);
  text_layer_set_background_color(s_text, GColorClear);
  layer_add_child(root, text_layer_get_layer(s_text));
  s_keys = text_layer_create(GRect(8, 150, b.size.w - 16, b.size.h - 158));
  text_layer_set_font(s_keys, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
  text_layer_set_text_color(s_keys, UI_ACCENT);
  text_layer_set_background_color(s_keys, GColorClear);
  layer_add_child(root, text_layer_get_layer(s_keys));
  fill();
}
static void unload(Window *w) {
  text_layer_destroy(s_text);
  text_layer_destroy(s_keys);
  window_destroy(s_win);
  s_win = NULL;
  s_armed = false;
}

void ui_prompt_push(void) {
  if (s_win) return;
  s_win = window_create();
  window_set_window_handlers(s_win, (WindowHandlers){ .load = load, .unload = unload });
  window_set_click_config_provider(s_win, clicks);
  window_stack_push(s_win, true);
  ui_heap("prompt");
}
void ui_prompt_remove(void) {
  if (s_win) window_stack_remove(s_win, true);
}
void ui_prompt_reload(void) {
  if (s_win) fill();
}
bool ui_prompt_shown(void) { return s_win != NULL; }

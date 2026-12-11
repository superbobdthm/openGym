// ui_prompt.c: the pairing question, over every other screen while it is open: sets logged under an
// earlier pairing wait for the owner's word. Select sends them to this account; long Down asks
// again, and a second long Down deletes them.
#include "ui.h"
#include "fmt.h"

static Window *s_win;
static TextLayer *s_text, *s_keys;
static char s_q[120];
static bool s_armed;    // the first long Down: "Delete them for good?"
static uint32_t s_dest; // the pairing the question was shown for: the answer goes there or nowhere
static bool s_failed;   // the last answer did not save
static bool s_changed;  // the destination changed since a press last counted: the next one only redraws

static void fill(void) {
  App *a = app_get();
  // another destination since it was shown (or none): what was armed is not for this one (R8)
  if (app_prompt_dest() != s_dest) {
    if (s_dest) s_changed = true;  // shown for another one: a press now may not have seen this
    s_dest = app_prompt_dest();
    s_armed = false;
    s_failed = false;
  }
  if (a->unsent_sets == 1) snprintf(s_q, sizeof s_q, "%s", fmt_str(S_PROMPT_ONE));
  else if (a->unsent_sets > 1) snprintf(s_q, sizeof s_q, fmt_str(S_PROMPT_SETS), a->unsent_sets);
  else snprintf(s_q, sizeof s_q, "%s", fmt_str(S_PROMPT_OTHER));
  text_layer_set_text(s_text, s_q);
  // an armed delete always says so: a failed save before does not hide it (review T8 r2)
  text_layer_set_text(s_keys, !s_dest ? fmt_str(S_PICK_FAILED)
                              : s_armed ? fmt_str(S_PROMPT_SURE)
                              : s_failed ? fmt_str(S_COULDNT_SAVE) : fmt_str(S_PROMPT_KEYS));
}

static void answer(bool send) {
  s_armed = false;
  // ui_refresh takes this window away once the question is gone; if it stays, it says why
  s_failed = !app_resolve_prompt_for(s_dest, send);
  if (s_win && s_text) fill();
}

// A press counts for the question as last drawn: another destination since, and it only redraws
// (review T8 r2 R8).
static bool stale(void) {
  if (app_prompt_dest() == s_dest && !s_changed) return false;
  s_changed = false;
  fill();
  return true;
}

// Select sends; while a delete is armed it only takes the arming back (R8)
static void on_select(ClickRecognizerRef r, void *ctx) {
  if (stale()) return;
  if (s_armed) {
    s_armed = false;
    fill();
    return;
  }
  answer(true);
}
static void on_long_down(ClickRecognizerRef r, void *ctx) {
  if (stale()) return;
  if (!s_armed) {
    s_armed = true;
    fill();
    return;
  }
  answer(false);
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
  s_text = s_keys = NULL;
  window_destroy(s_win);
  s_win = NULL;
  s_armed = false;
  s_failed = false;
  s_changed = false;
  s_dest = 0;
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

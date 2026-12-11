// ui_prompt.c: the pairing question, over every other screen while it is open: sets logged under an
// earlier pairing wait for the owner's word. Select sends them to this account; long Down asks
// again, and a second long Down deletes them.
#include "ui.h"
#include "fmt.h"

static Window *s_win;
static TextLayer *s_text;
static Layer *s_keys;   // the keys line, drawn here: what it last showed is what a press answers
static char s_q[120];
static bool s_armed;    // the first long Down: "Delete them for good?"
static uint32_t s_dest; // the pairing the question is for now
static bool s_failed;   // the last answer did not save
// What the keys line last showed. A press acts on that and only while it is still so: another
// destination, an arming or a disarming not yet drawn, and the press only redraws (review T8 r3
// R13; the press counting of r2 left gaps on first load and between two presses).
static uint32_t s_drawn_dest;
static bool s_drawn_armed;

static const char *keys_text(void) {
  // an armed delete always says so: a failed save before does not hide it (review T8 r2)
  return !s_dest ? fmt_str(S_PICK_FAILED)
         : s_armed ? fmt_str(S_PROMPT_SURE)
         : s_failed ? fmt_str(S_COULDNT_SAVE) : fmt_str(S_PROMPT_KEYS);
}
static void keys_draw(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  graphics_context_set_text_color(ctx, UI_ACCENT);
  graphics_draw_text(ctx, keys_text(), fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), b,
                     GTextOverflowModeWordWrap, GTextAlignmentLeft, NULL);
  s_drawn_dest = s_dest;
  s_drawn_armed = s_armed;
}

static void fill(void) {
  App *a = app_get();
  // another destination since (or none): what was armed is not for this one (R8)
  if (app_prompt_dest() != s_dest) {
    s_dest = app_prompt_dest();
    s_armed = false;
    s_failed = false;
  }
  if (a->unsent_sets == 1) snprintf(s_q, sizeof s_q, "%s", fmt_str(S_PROMPT_ONE));
  else if (a->unsent_sets > 1) snprintf(s_q, sizeof s_q, fmt_str(S_PROMPT_SETS), a->unsent_sets);
  else snprintf(s_q, sizeof s_q, "%s", fmt_str(S_PROMPT_OTHER));
  text_layer_set_text(s_text, s_q);
  layer_mark_dirty(s_keys);
}

static void answer(bool send) {
  s_armed = false;
  // ui_refresh takes this window away once the question is gone; if it stays, it says why
  s_failed = !app_resolve_prompt_for(s_drawn_dest, send);
  if (s_win && s_text) fill();
}

// A press counts only for the question as last drawn, still so now.
static bool stale(void) {
  fill();  // the destination now
  if (s_drawn_dest && s_drawn_dest == s_dest && s_drawn_armed == s_armed) return false;
  return true;  // fill() has asked for the redraw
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
  s_keys = layer_create(GRect(8, 150, b.size.w - 16, b.size.h - 158));
  layer_set_update_proc(s_keys, keys_draw);
  layer_add_child(root, s_keys);
  fill();
}
static void unload(Window *w) {
  text_layer_destroy(s_text);
  layer_destroy(s_keys);
  s_text = NULL;
  s_keys = NULL;
  window_destroy(s_win);
  s_win = NULL;
  s_armed = false;
  s_failed = false;
  s_dest = 0;
  s_drawn_dest = 0;
  s_drawn_armed = false;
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

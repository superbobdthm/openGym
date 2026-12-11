// ui_start.c: Start. The week streak and what waits to sync at the top, then the main line
// (Continue, today's or the picked routine, or why not), then the other routines by folder.
// Picking one asks the phone ("Asking your phone...", Back cancels).
//
// PEBBLE: a MenuLayer asks its callbacks how many sections and rows there are and draws each row as
// it comes into view; Up and Down move the highlight and Select calls back. With
// app_touch_navigation_enable (main.c) a tap on a row is a Select on it.
#include "ui.h"
#include "fmt.h"

static Window *s_win;
static MenuLayer *s_menu;
static char s_head[72], s_sub[48], s_more[40];
static char s_folder[CORE_NAME_LEN];

// The asking window: over Start while a pick is under way, then its result until Back.
static Window *s_ask;
static TextLayer *s_ask_text;
static bool s_ask_closing;  // removed, its unload still to come: nothing more drawn in it
static uint32_t s_sig;      // what the rows showed when last drawn (screen_start_sig)

// Sections: 0 the main line; 1..k a folder each; then "+N more" as a last section of its own.
static int folder_count(void) {
  int n = 0;
  const CorePlan *p = app_get()->plan;
  const char *last = NULL;
  for (int i = 0; i < screen_others_count(); i++) {
    const char *f = p->others[screen_other_at(i)].folder;
    if (!last || strcmp(f, last) != 0) n++;
    last = f;
  }
  return n;
}
// The first other (as screen_other_at counts) of folder section k, and how many it has.
static int folder_start(int k, int *count) {
  const CorePlan *p = app_get()->plan;
  int sec = -1, start = 0;
  const char *last = NULL;
  *count = 0;
  for (int i = 0; i < screen_others_count(); i++) {
    const char *f = p->others[screen_other_at(i)].folder;
    if (!last || strcmp(f, last) != 0) {
      if (sec == k) return start;
      sec++;
      start = i;
      *count = 0;
    }
    (*count)++;
    last = f;
  }
  return sec == k ? start : -1;
}

static uint16_t num_sections(MenuLayer *m, void *ctx) {
  return (uint16_t)(1 + folder_count() + (app_get()->plan->more_others ? 1 : 0));
}

static uint16_t num_rows(MenuLayer *m, uint16_t section, void *ctx) {
  if (section == 0) return 1;
  int k = section - 1, count;
  if (k < folder_count()) return folder_start(k, &count) >= 0 ? (uint16_t)count : 0;
  return 1;  // "+N more on your phone"
}

static int16_t header_height(MenuLayer *m, uint16_t section, void *ctx) { return 26; }

static void draw_header(GContext *ctx, const Layer *cell, uint16_t section, void *data) {
  GRect b = layer_get_bounds(cell);
  graphics_context_set_text_color(ctx, UI_QUIET);
  const char *text = s_head;
  if (section == 0) {
    int weeks = app_get()->plan->streak_weeks;
    char wait[40];
    fmt_waiting(wait, sizeof wait);
    if (weeks > 0) {
      char streak[24];
      snprintf(streak, sizeof streak, fmt_str(S_WEEK_STREAK), weeks);
      snprintf(s_head, sizeof s_head, "%s  %s", streak, wait);
    } else {
      snprintf(s_head, sizeof s_head, "%s", wait);
    }
  } else if (section - 1 < folder_count()) {
    int count, start = folder_start(section - 1, &count);
    const char *f = start >= 0 ? app_get()->plan->others[screen_other_at(start)].folder : "";
    snprintf(s_folder, sizeof s_folder, "%s", f[0] ? f : fmt_str(S_OTHER_ROUTINES));
    text = s_folder;
  } else {
    text = "";
  }
  graphics_draw_text(ctx, text, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), GRect(6, 0, b.size.w - 12, b.size.h),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

static void main_line(const char **title, const char **sub) {
  const CorePlan *p = app_get()->plan;
  *sub = NULL;
  switch (screen_start_kind()) {
    case START_CONTINUE:
      *title = fmt_str(S_CONTINUE);
      *sub = p->workout.name;
      break;
    case START_USE_PHONE:
      *title = p->workout.name;
      *sub = fmt_str(S_USE_PHONE);
      break;
    case START_ROUTINE:
      *title = p->template_.name;
      snprintf(s_sub, sizeof s_sub, "%s, %d exercises", fmt_str(app_get()->picked ? S_PICKED : S_TODAY),
               p->template_.n_entries);
      *sub = s_sub;
      break;
    case START_ON_PHONE:
      *title = p->template_.name;
      *sub = fmt_str(S_START_ON_PHONE);
      break;
    case START_SYNCING:
      *title = fmt_str(S_SYNCING);
      break;
    default:
      *title = fmt_str(S_START_A_ROUTINE);
      break;
  }
}

static void draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *data) {
  const char *title = "", *sub = NULL;
  s_sig = screen_start_sig();
  if (idx->section == 0) {
    main_line(&title, &sub);
  } else if (idx->section - 1 < folder_count()) {
    int count, start = folder_start(idx->section - 1, &count);
    const CoreRoutine *r = &app_get()->plan->others[screen_other_at(start + idx->row)];
    title = r->name;
    if (r->flags & RT_PHONE_ONLY) sub = fmt_str(S_PHONE_ONLY);
  } else {
    snprintf(s_more, sizeof s_more, fmt_str(S_MORE_ON_PHONE), app_get()->plan->more_others);
    title = s_more;
  }
  menu_cell_basic_draw(ctx, cell, title, sub, NULL);
}

static void ask_close(void) {
  if (!s_ask || s_ask_closing) return;
  s_ask_closing = true;
  window_stack_remove(s_ask, true);
}

// Back: the window goes first, then the pick is over (that redraws Start under it).
static void ask_back(ClickRecognizerRef r, void *ctx) {
  ask_close();
  app_pick_cancel();
}
static void ask_clicks(void *ctx) { window_single_click_subscribe(BUTTON_ID_BACK, ask_back); }

static void ask_load(Window *w) {
  Layer *root = window_get_root_layer(w);
  GRect b = layer_get_bounds(root);
  window_set_background_color(w, GColorBlack);
  s_ask_text = text_layer_create(GRect(10, b.size.h / 2 - 50, b.size.w - 20, 100));
  text_layer_set_font(s_ask_text, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD));
  text_layer_set_text_alignment(s_ask_text, GTextAlignmentCenter);
  text_layer_set_text_color(s_ask_text, GColorWhite);
  text_layer_set_background_color(s_ask_text, GColorClear);
  layer_add_child(root, text_layer_get_layer(s_ask_text));
}
// Only what the window owns: no app calls here, the stack may be closing (review T8 R5).
static void ask_unload(Window *w) {
  text_layer_destroy(s_ask_text);
  s_ask_text = NULL;
  window_destroy(s_ask);
  s_ask = NULL;
  s_ask_closing = false;
}

// The asking window follows the pick: up while asking, its result once there, gone once ready.
static void ask_refresh(void) {
  int st = app_get()->pick;
  if (st == PICK_READY) {
    // ready: the picked routine is the main row now, and the highlight goes to it (review T8 R7)
    if (s_ask && !s_ask_closing && s_menu) menu_layer_set_selected_index(s_menu, (MenuIndex){ 0, 0 }, MenuRowAlignTop, false);
    ask_close();
    app_pick_seen();
    return;
  }
  if (!s_ask || s_ask_closing || !s_ask_text) return;
  const char *t = st == PICK_CHANGED ? fmt_str(S_PICK_CHANGED) : st == PICK_FAILED ? fmt_str(S_PICK_FAILED)
                                                                                    : fmt_str(S_ASKING);
  text_layer_set_text(s_ask_text, t);
}

static void ask_push(void) {
  if (s_ask) return;
  s_ask = window_create();
  window_set_window_handlers(s_ask, (WindowHandlers){ .load = ask_load, .unload = ask_unload });
  window_set_click_config_provider(s_ask, ask_clicks);
  window_stack_push(s_ask, true);
  ui_heap("asking");
}

static void on_select(MenuLayer *m, MenuIndex *idx, void *ctx) {
  // the rows changed since they were drawn: draw them again, the press counts for nothing (R2)
  if (screen_start_sig() != s_sig) {
    ui_start_reload();
    return;
  }
  if (idx->section == 0) {
    if (screen_start_select()) ui_set_push();
    else ui_start_reload();  // a note may say why not
    return;
  }
  if (idx->section - 1 < folder_count()) {
    int count, start = folder_start(idx->section - 1, &count);
    if (start < 0 || idx->row >= count || screen_other_at(start + idx->row) < 0) return;  // r2 R2
    const CoreRoutine *r = &app_get()->plan->others[screen_other_at(start + idx->row)];
    if (r->flags & RT_PHONE_ONLY || core_live_running(app_get()->live)) return;
    ask_push();
    screen_pick(start + idx->row);
    ask_refresh();
  }
}

static void load(Window *w) {
  Layer *root = window_get_root_layer(w);
  GRect b = layer_get_bounds(root);
  window_set_background_color(w, GColorBlack);
  s_menu = menu_layer_create(b);
  menu_layer_set_normal_colors(s_menu, GColorBlack, GColorWhite);
  menu_layer_set_highlight_colors(s_menu, UI_ACCENT, GColorBlack);
  menu_layer_set_callbacks(s_menu, NULL, (MenuLayerCallbacks){
    .get_num_sections = num_sections,
    .get_num_rows = num_rows,
    .get_header_height = header_height,
    .draw_header = draw_header,
    .draw_row = draw_row,
    .select_click = on_select,
  });
  menu_layer_set_click_config_onto_window(s_menu, w);
  layer_add_child(root, menu_layer_get_layer(s_menu));
}

static void unload(Window *w) {
  menu_layer_destroy(s_menu);
  s_menu = NULL;
  window_destroy(s_win);
  s_win = NULL;
}

void ui_start_push(void) {
  if (s_win) return;
  s_win = window_create();
  window_set_window_handlers(s_win, (WindowHandlers){ .load = load, .unload = unload });
  window_stack_push(s_win, true);
  ui_heap("start");
}

void ui_start_reload(void) {
  if (s_menu) menu_layer_reload_data(s_menu);
  ask_refresh();
}

void ui_start_remove(void) {
  if (s_ask) window_stack_remove(s_ask, false);
  if (s_win) window_stack_remove(s_win, false);  // unload destroys it
}

bool ui_start_shown(void) { return s_win != NULL; }

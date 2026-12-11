// ui_debug.c: the debug menu for the first hardware check (Task 8 replaces it with the Start screen).
// It only starts, logs on and discards a workout named "Pebble test", so a test never touches a real
// workout.
//
// PEBBLE: a MenuLayer asks its callbacks how many rows there are and draws each row when it comes
// into view; Up and Down move the highlight, Select calls back. menu_layer_reload_data redraws.
#include "ui.h"
#include "app.h"

#define TEST_ROUTINE "Pebble test"

enum { R_STATUS, R_START, R_LOG, R_DISCARD, R_SYNC, R_PAUSE, R_SEND, R_DELETE };

static Window *s_win;
static MenuLayer *s_menu;
static bool s_armed_discard, s_armed_delete;  // "press again" for what cannot be undone
static char s_sub[8][48];

static int row_count(void) { return app_get()->ss.prompt ? 8 : 6; }

// Whether a routine's name is the test routine's, capitals aside.
static bool is_test(const char *name) {
  const char *t = TEST_ROUTINE;
  for (; *name && *t; name++, t++) {
    char a = *name >= 'A' && *name <= 'Z' ? *name + 32 : *name, b = *t >= 'A' && *t <= 'Z' ? *t + 32 : *t;
    if (a != b) return false;
  }
  return !*name && !*t;
}

static bool test_running(void) {
  App *a = app_get();
  return core_live_running(a->live) && is_test(a->plan->workout.name) &&
         !(a->plan->workout.flags & WK_PHONE_ONLY);
}

// The test routine among the others the phone offers; -1 when there is none.
static int test_other(void) {
  const CorePlan *p = app_get()->plan;
  for (int i = 0; i < p->n_others; i++)
    if (is_test(p->others[i].name) && !(p->others[i].flags & RT_PHONE_ONLY)) return i;
  return -1;
}

static bool template_is_test(void) {
  const CorePlan *p = app_get()->plan;
  return (p->flags & PLAN_HAS_TEMPLATE) && is_test(p->template_.name);
}

// The first open set the watch can log: not cardio, not phone-only.
static bool next_set(int *ei, int *si, int *side) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  for (int e = 0; e < w->n_entries; e++) {
    const CoreEntry *en = &w->entries[e];
    if (en->mode == MODE_CARDIO || (en->flags & EX_PHONE_ONLY)) continue;
    int s = core_set_index(w, &a->ss, e, -1);
    if (s < 0 || !core_set_boxes(en, &en->sets[s])) continue;
    *ei = e;
    *si = s;
    *side = core_side_up(&en->sets[s]);
    return true;
  }
  return false;
}

// With every set done: the first loggable set again, as an edit (the gate needs 20 events waiting,
// whatever the size of the test routine).
static bool again_set(int *ei, int *si, int *side) {
  const CoreWorkout *w = &app_get()->plan->workout;
  for (int e = 0; e < w->n_entries; e++) {
    const CoreEntry *en = &w->entries[e];
    if (en->mode == MODE_CARDIO || (en->flags & EX_PHONE_ONLY) || en->n_sets == 0 || !core_set_boxes(en, &en->sets[0]))
      continue;
    *ei = e;
    *si = 0;
    *side = (en->sets[0].flags & SET_SIDES) ? SIDE_L : SIDE_NONE;
    return true;
  }
  return false;
}

static bool loggable(int *ei, int *si, int *side, bool *again) {
  *again = false;
  if (next_set(ei, si, side)) return true;
  *again = true;
  return again_set(ei, si, side);
}

static void set_values(const CoreSet *s, int side, int32_t *wt, int *r, int *sec) {
  *wt = side == SIDE_L && s->wl ? s->wl : side == SIDE_R && s->wr ? s->wr : s->w;
  *r = side == SIDE_L && s->rl ? s->rl : side == SIDE_R && s->rr ? s->rr : (int)s->r;
  if (*r <= 0) *r = 5;
  *sec = s->sec > 0 ? s->sec : 30;
}

static void waiting_line(char *buf, size_t n) {
  App *a = app_get();
  if (a->unsent_sets > 0) snprintf(buf, n, "%d set%s waiting to sync", a->unsent_sets, a->unsent_sets == 1 ? "" : "s");
  else if (a->unsent_other > 0) snprintf(buf, n, "Waiting to sync");
  else if (a->accepted > 0) snprintf(buf, n, "Sent, waiting for your phone");
  else snprintf(buf, n, "All synced");
}

static void describe(int row, const char **title, char *sub, size_t n) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  sub[0] = 0;
  switch (row) {
    case R_STATUS:
      *title = a->link.active ? "Syncing..." : a->ss.prompt ? "Earlier pairing" : a->js == LINK_OK ? "Phone: ok"
             : a->js == LINK_AWAY ? "Phone: away" : a->js == LINK_UNPAIRED ? "Not paired" : "Phone: not heard yet";
      waiting_line(sub, n);
      break;
    case R_START:
      if (core_live_running(a->live)) {
        *title = a->live == LIVE_OWN ? "Running (watch)" : "Running (phone)";
        snprintf(sub, n, "%s", w->name);
      } else if (template_is_test()) {
        *title = "Start " TEST_ROUTINE;
        snprintf(sub, n, "%d exercises", a->plan->template_.n_entries);
      } else if (test_other() >= 0) {
        *title = "Get " TEST_ROUTINE;
        snprintf(sub, n, "Asks your phone for it");
      } else {
        *title = "Start " TEST_ROUTINE;
        snprintf(sub, n, app_has_plan() ? "Not on your phone" : "No plan yet");
      }
      break;
    case R_LOG: {
      *title = "Log next set";
      int ei, si, side;
      bool again;
      if (!test_running()) {
        snprintf(sub, n, core_live_running(a->live) ? "Only for " TEST_ROUTINE : "No workout");
      } else if (!loggable(&ei, &si, &side, &again)) {
        snprintf(sub, n, "Nothing the watch can log");
      } else {
        if (again) *title = "Log a set again";
        const CoreEntry *en = &w->entries[ei];
        int32_t wt;
        int r, sec;
        set_values(&en->sets[si], side, &wt, &r, &sec);
        char kg[12];
        core_fmt_weight(kg, sizeof kg, wt);
        uint8_t has = core_set_boxes(en, &en->sets[si]);
        if (has & HAS_SEC) snprintf(sub, n, "%s%s %ds", side ? (side == SIDE_L ? "L " : "R ") : "", en->name, sec);
        else if (has & HAS_W) snprintf(sub, n, "%s%s %sx%d", side ? (side == SIDE_L ? "L " : "R ") : "", en->name, kg, r);
        else snprintf(sub, n, "%s%s x%d", side ? (side == SIDE_L ? "L " : "R ") : "", en->name, r);
      }
      break;
    }
    case R_DISCARD:
      *title = s_armed_discard ? "Press again to discard" : "Discard";
      snprintf(sub, n, test_running() ? w->name : core_live_running(a->live) ? "Only for " TEST_ROUTINE : "No workout");
      break;
    case R_SYNC:
      *title = "Sync now";
      snprintf(sub, n, "%s", a->note);
      break;
    case R_PAUSE:
      *title = a->paused ? "Resume syncing" : "Pause syncing";
      snprintf(sub, n, a->paused ? "Paused: sets wait on the watch" : "For the big-plan test");
      break;
    case R_SEND:
      *title = "Send to this account";
      snprintf(sub, n, "%d set%s from before", a->unsent_sets, a->unsent_sets == 1 ? "" : "s");
      break;
    case R_DELETE:
      *title = s_armed_delete ? "Press again to delete" : "Delete them";
      snprintf(sub, n, "Never sent");
      break;
  }
}

static uint16_t num_rows(MenuLayer *m, uint16_t section, void *ctx) { return (uint16_t)row_count(); }

static void draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *data) {
  const char *title = "";
  int row = idx->row;
  describe(row, &title, s_sub[row], sizeof s_sub[row]);
  menu_cell_basic_draw(ctx, cell, title, s_sub[row][0] ? s_sub[row] : NULL, NULL);
}

static void log_next(void) {
  App *a = app_get();
  int ei, si, side;
  bool again;
  if (!test_running() || !loggable(&ei, &si, &side, &again)) return;
  const CoreEntry *en = &a->plan->workout.entries[ei];
  int32_t wt;
  int r, sec;
  set_values(&en->sets[si], side, &wt, &r, &sec);
  time_t t;
  uint16_t ms = time_ms(&t, NULL);
  CoreEvent ev;
  core_make_set_event(&ev, &a->plan->workout, ei, si, side, wt, r, sec, core_set_boxes(en, &en->sets[si]),
                      (uint32_t)t, ms, 0, 0);
  APP_LOG(APP_LOG_LEVEL_INFO, "log %s: entry %d set %d side %d ex %s sid '%s' wid %s", again ? "again" : "next", ei, si, side,
          ev.ex_id, ev.sid, ev.wid);
  int res = app_record(&ev);
  APP_LOG(APP_LOG_LEVEL_INFO, "logged %d, row done %d", res, (a->plan->workout.entries[ei].sets[si].flags & SET_DONE) != 0);
  if (res == OB_OK) vibes_short_pulse();
  else snprintf(a->note, sizeof a->note, "%s", res == OB_FULL ? "Watch is full" : "Couldn't save. Try again.");
}

static void discard(void) {
  App *a = app_get();
  if (!test_running()) return;
  time_t t;
  uint16_t ms = time_ms(&t, NULL);
  CoreEvent ev;
  core_make_end_event(&ev, EV_DISCARD, a->plan->workout.id, (uint32_t)t, ms);
  if (app_record(&ev) != OB_OK) snprintf(a->note, sizeof a->note, "Couldn't save. Try again.");
}

static void on_select(MenuLayer *m, MenuIndex *idx, void *ctx) {
  int row = idx->row;
  if (row != R_DISCARD) s_armed_discard = false;
  if (row != R_DELETE) s_armed_delete = false;
  switch (row) {
    case R_STATUS:
    case R_SYNC:
      app_sync();
      break;
    case R_START:
      if (core_live_running(app_get()->live)) break;
      if (template_is_test()) app_start();
      else if (test_other() >= 0) app_pick(app_get()->plan->others[test_other()].rids);
      break;
    case R_LOG:
      log_next();
      break;
    case R_DISCARD:
      if (!test_running()) break;
      if (s_armed_discard) {
        s_armed_discard = false;
        discard();
      } else {
        s_armed_discard = true;
      }
      break;
    case R_PAUSE:
      app_get()->paused = !app_get()->paused;
      if (!app_get()->paused) app_sync();
      break;
    case R_SEND:
      app_resolve_prompt(true);
      break;
    case R_DELETE:
      if (s_armed_delete) {
        s_armed_delete = false;
        app_resolve_prompt(false);
      } else {
        s_armed_delete = true;
      }
      break;
  }
  app_changed();
}

static void load(Window *w) {
  Layer *root = window_get_root_layer(w);
  s_menu = menu_layer_create(layer_get_bounds(root));
  menu_layer_set_callbacks(s_menu, NULL, (MenuLayerCallbacks){
    .get_num_rows = num_rows,
    .draw_row = draw_row,
    .select_click = on_select,
  });
  menu_layer_set_normal_colors(s_menu, GColorBlack, GColorWhite);
  menu_layer_set_highlight_colors(s_menu, UI_ACCENT, GColorBlack);
  menu_layer_set_click_config_onto_window(s_menu, w);
  layer_add_child(root, menu_layer_get_layer(s_menu));
}

static void unload(Window *w) {
  menu_layer_destroy(s_menu);
  s_menu = NULL;
  window_destroy(s_win);
  s_win = NULL;
}

void ui_debug_push(void) {
  if (s_win) return;
  s_win = window_create();
  window_set_window_handlers(s_win, (WindowHandlers){ .load = load, .unload = unload });
  window_stack_push(s_win, true);
}

void ui_debug_remove(void) {
  if (s_win) window_stack_remove(s_win, false);
}

void ui_debug_reload(void) {
  if (s_menu) menu_layer_reload_data(s_menu);
}

bool ui_debug_shown(void) { return s_win != NULL; }

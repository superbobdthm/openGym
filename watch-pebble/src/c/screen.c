// screen.c: what the screens show and what their buttons do (see screen.h). No drawing here: the
// host tests build this file with the app over a stand-in pebble.h.
#include "screen.h"
#include <string.h>

// --- Start

int screen_start_kind(void) {
  App *a = app_get();
  const CorePlan *p = a->plan;
  if (core_live_running(a->live))
    return (p->workout.flags & WK_PHONE_ONLY) ? START_USE_PHONE : START_CONTINUE;
  // A new pairing whose plan has not come, or a plan stored but not shown yet (Task 7 fixes R5).
  if (p->pair != a->h.pair || (a->unconfirmed && !(p->flags & PLAN_HAS_TEMPLATE))) return START_SYNCING;
  if (!(p->flags & PLAN_HAS_TEMPLATE) || !p->template_.rids[0]) return START_NONE;
  return (p->template_.flags & WK_PHONE_ONLY) ? START_ON_PHONE : START_ROUTINE;
}

bool screen_start_select(void) {
  switch (screen_start_kind()) {
    case START_CONTINUE:
      return true;
    case START_ROUTINE:
      return app_start();  // records the Start, or says why not (a note)
    default:
      return false;
  }
}

// The others in folder order: a folder's routines together, folders in the order they first come.
int screen_others_count(void) { return app_get()->plan->n_others; }

int screen_other_at(int i) {
  const CorePlan *p = app_get()->plan;
  int k = 0;
  for (int f = 0; f < p->n_others; f++) {
    bool first = true;  // f is the first routine of its folder
    for (int j = 0; j < f; j++)
      if (strcmp(p->others[j].folder, p->others[f].folder) == 0) first = false;
    if (!first) continue;
    for (int j = f; j < p->n_others; j++) {
      if (strcmp(p->others[j].folder, p->others[f].folder) != 0) continue;
      if (k++ == i) return j;
    }
  }
  return -1;
}

void screen_pick(int i) {
  int j = screen_other_at(i);
  if (j < 0) return;
  const CoreRoutine *r = &app_get()->plan->others[j];
  if (r->flags & RT_PHONE_ONLY) return;
  app_pick(r->rids);
}

// --- Set

// The numbers being edited, and what they belong to: kept while the workout, row and side are the same.
static struct {
  uint32_t wid_hash, key;
  int side;
  int32_t w;
  int r, sec, focus;
} s_draft;
static SetView s_view;
// What the last view showed, taken when it was made: the user acts on that.
static struct {
  uint32_t wid, key;
  int side;
} s_drawn;

static bool row_open(const CoreWorkout *w, const CoreSession *ss, int ei, int si) {
  if (ei < 0 || ei >= w->n_entries || si < 0 || si >= w->entries[ei].n_sets) return false;
  const CoreSet *s = &w->entries[ei].sets[si];
  return !(s->flags & SET_DONE) && !core_is_skipped(ss, core_row_key(w, ei, si)) && !core_is_passed(ss, w, ei);
}

// Where the selected row is now: by its key; false when it is not open any more (or none is selected).
static bool find_selected(const CoreWorkout *w, const CoreSession *ss, int *ei, int *si) {
  if (!ss->sel_row) return false;
  for (int e = 0; e < w->n_entries; e++)
    for (int s = 0; s < w->entries[e].n_sets; s++)
      if (core_row_key(w, e, s) == ss->sel_row) {
        if (!row_open(w, ss, e, s)) return false;
        *ei = e;
        *si = s;
        return true;
      }
  return false;
}

// An entry the watch cannot log: cardio or phone-only (Select passes over it).
static bool phone_entry(const CoreEntry *e) { return e->mode == MODE_CARDIO || (e->flags & EX_PHONE_ONLY); }

// The row to do when none is selected: the phone's current exercise if open, else the next open one.
static int open_from(const CoreWorkout *w, const CoreSession *ss, int from) {
  if (from < 0 || from >= w->n_entries) from = 0;
  for (int k = 0; k < w->n_entries; k++) {
    int e = (from + k) % w->n_entries;
    if (core_is_passed(ss, w, e)) continue;
    if (core_set_index(w, ss, e, -1) >= 0) return e;
  }
  return -1;
}

static void select_row(CoreSession *ss, const CoreWorkout *w, int ei, int si) {
  uint32_t key = ei >= 0 && si >= 0 ? core_row_key(w, ei, si) : 0;
  if (ss->sel_row == key) return;
  ss->sel_row = key;
  app_save_session();  // a selection lost to a close is found again from the plan: no error to show
}

static void set_values(const CoreSet *s, int side, int32_t *wt, int *r, int *sec) {
  *wt = side == SIDE_L && s->wl ? s->wl : side == SIDE_R && s->wr ? s->wr : s->w;
  *r = side == SIDE_L && s->rl ? s->rl : side == SIDE_R && s->rr ? s->rr : (int)s->r;
  *sec = s->sec;
}

const SetView *screen_set(void) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  CoreSession *ss = &a->ss;
  SetView *v = &s_view;
  memset(v, 0, sizeof *v);
  v->partner = -1;
  memset(&s_drawn, 0, sizeof s_drawn);
  if (!core_live_running(a->live)) return v;  // SET_NONE
  s_drawn.wid = core_fnv(w->id);
  if (w->flags & WK_PHONE_ONLY) {
    v->kind = SET_PHONE_WK;
    return v;
  }
  int ei, si;
  if (!find_selected(w, ss, &ei, &si)) {
    ei = open_from(w, ss, w->cur);
    si = ei >= 0 ? core_set_index(w, ss, ei, -1) : -1;
    select_row(ss, w, ei, si);
  }
  if (ei < 0 || si < 0) {
    v->kind = SET_ALL_DONE;
    return v;
  }
  const CoreEntry *e = &w->entries[ei];
  const CoreSet *row = &e->sets[si];
  v->ei = ei;
  v->si = si;
  v->side = core_side_up(row);
  v->partner = core_partner(w, ei);
  if (!(row->flags & SET_WARMUP)) {
    for (int k = 0; k < e->n_sets; k++)
      if (!(e->sets[k].flags & SET_WARMUP)) {
        v->set_of++;
        if (k <= si) v->set_no++;
      }
  }
  s_drawn.key = core_row_key(w, ei, si);
  s_drawn.side = v->side;
  v->has = core_set_boxes(e, row) & (BOX_W | BOX_R | BOX_S);
  if (phone_entry(e) || !v->has) {
    v->kind = SET_PHONE;
    return v;
  }
  v->kind = SET_ROW;
  uint32_t wid = core_fnv(w->id), key = core_row_key(w, ei, si);
  if (s_draft.wid_hash != wid || s_draft.key != key || s_draft.side != v->side) {
    s_draft.wid_hash = wid;
    s_draft.key = key;
    s_draft.side = v->side;
    set_values(row, v->side, &s_draft.w, &s_draft.r, &s_draft.sec);
    // the outlined box starts on weight (the spec; Zepp starts on reps)
    s_draft.focus = (v->has & BOX_W) ? BOX_W : (v->has & BOX_R) ? BOX_R : BOX_S;
  }
  v->w = s_draft.w;
  v->r = s_draft.r;
  v->sec = s_draft.sec;
  v->focus = s_draft.focus;
  return v;
}

// The set shown (wid, key, side as drawn) is still the one to do now; the view is made again.
static int still_shown(uint32_t wid, uint32_t key, int side);

const SetView *screen_set_last(void) { return &s_view; }

int screen_set_turn(int steps) {
  int moved = still_shown(s_drawn.wid, s_drawn.key, s_drawn.side);
  if (moved) return moved;
  const SetView *v = &s_view;
  if (v->kind != SET_ROW) return 0;
  const CoreEntry *e = &app_get()->plan->workout.entries[v->ei];
  if (s_draft.focus == BOX_W) {
    int unit = e->unit;
    s_draft.w = core_step_weight(s_draft.w, e->step, unit, steps);
  } else if (s_draft.focus == BOX_R) {
    s_draft.r = core_step_reps(s_draft.r, steps);
  } else {
    int sec = s_draft.sec + steps * 5;
    s_draft.sec = sec < 0 ? 0 : sec > 3600 ? 3600 : sec;
  }
  return 0;
}

int screen_set_switch(void) {
  int moved = still_shown(s_drawn.wid, s_drawn.key, s_drawn.side);
  if (moved) return moved;
  const SetView *v = &s_view;
  if (v->kind != SET_ROW) return 0;
  if (s_draft.focus == BOX_W && (v->has & BOX_R)) s_draft.focus = BOX_R;
  else if (s_draft.focus == BOX_R && (v->has & BOX_W)) s_draft.focus = BOX_W;
  return 0;
}

static int still_shown(uint32_t wid, uint32_t key, int side) {
  App *a = app_get();
  if (!wid || !core_live_running(a->live) || core_fnv(a->plan->workout.id) != wid) return SCREEN_GONE;
  // Made again only to compare: what counts as drawn stays what was drawn until draw() runs, so a
  // second press before the redraw is refused too.
  SetView was_view = s_view;
  uint32_t was_wid = s_drawn.wid;
  const SetView *v = screen_set();
  bool same = (v->kind == SET_ROW || v->kind == SET_PHONE) && s_drawn.key == key && s_drawn.side == side;
  s_view = was_view;
  s_drawn.wid = was_wid;
  s_drawn.key = key;
  s_drawn.side = side;
  return same ? 0 : SCREEN_MOVED;
}

// After a set (or a pass, or a skip) at (ei, si): the next one selected.
static void move_on(int ei, int si) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  bool rest;  // Task 9: a rest comes here when it says so; until then, straight to the next set
  int ni = core_next(w, &a->ss, ei, si, &rest);
  int nsi = ni >= 0 && ni < w->n_entries ? core_set_index(w, &a->ss, ni, -1) : -1;
  select_row(&a->ss, w, nsi >= 0 ? ni : -1, nsi);
}

static int log_set(int sec_held) {
  App *a = app_get();
  const SetView *v = &s_view;
  const CoreWorkout *w = &a->plan->workout;
  const CoreEntry *e = &w->entries[v->ei];
  int ei = v->ei, si = v->si;
  uint16_t ms;
  uint32_t at = app_now(&ms);
  CoreEvent ev;
  core_make_set_event(&ev, w, ei, si, v->side, s_draft.w, s_draft.r, sec_held >= 0 ? sec_held : s_draft.sec,
                      core_set_boxes(e, &e->sets[si]), at, ms, 0, 0);  // heart rate: Task 11
  int r = app_record(&ev);
  if (r != OB_OK) return r;  // nothing changed: the same set stays up with its numbers
  s_draft.key = 0;           // the next set starts from its own numbers, weight outlined
  move_on(ei, si);
  app_changed();
  return OB_OK;
}

int screen_set_select(void) {
  // what the user saw: the view as it was last drawn, checked against the workout now
  int moved = still_shown(s_drawn.wid, s_drawn.key, s_drawn.side);
  if (moved) return moved;
  const SetView *v = &s_view;
  if (v->kind == SET_PHONE) {
    App *a = app_get();
    if (!core_pass_entry(&a->ss, &a->plan->workout, v->ei)) return OB_FULL;
    move_on(v->ei, -1);
    app_save_session();
    app_changed();
    return OB_OK;
  }
  if (v->has == BOX_S) return SCREEN_MOVED;  // a hold is logged by its Stop
  return log_set(-1);
}

int screen_set_skip(void) {
  int moved = still_shown(s_drawn.wid, s_drawn.key, s_drawn.side);
  if (moved) return moved;
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  if (!core_skip(&a->ss, core_row_key(w, s_view.ei, s_view.si))) return OB_FULL;
  move_on(s_view.ei, -1);  // after Skip set, si = -1 (Task 1 note)
  app_save_session();
  app_changed();
  return OB_OK;
}

// A hold: what it is for is fixed when it starts; the Stop checks it still is.
static struct {
  bool on;
  uint32_t wid, key;
  int side;
} s_hold;

bool screen_hold_begin(void) {
  uint32_t wid = s_drawn.wid, key = s_drawn.key;
  int side = s_drawn.side;
  if (still_shown(wid, key, side)) return false;  // the plank drawn is not the one to do now
  const SetView *v = &s_view;
  if (v->kind != SET_ROW || v->has != BOX_S) return false;
  s_hold.on = true;
  s_hold.wid = wid;
  s_hold.key = key;
  s_hold.side = side;
  return true;
}

int screen_hold_stop(uint32_t sec) {
  if (!s_hold.on) return SCREEN_MOVED;
  s_hold.on = false;
  int moved = still_shown(s_hold.wid, s_hold.key, s_hold.side);
  if (moved) return moved;
  return log_set(sec > 3600 ? 3600 : (int)sec);
}

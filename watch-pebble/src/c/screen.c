// screen.c: what the screens show and what their buttons do (see screen.h). No drawing here: the
// host tests build this file with the app over a stand-in pebble.h.
#include "screen.h"
#include "hr.h"
#include <string.h>

// --- Start

int screen_start_kind(void) {
  App *a = app_get();
  const CorePlan *p = a->plan;
  if (core_live_running(a->live))
    return (p->workout.flags & WK_PHONE_ONLY) ? START_USE_PHONE : START_CONTINUE;
  // A new pairing whose plan has not come, or a plan stored but not shown yet (Task 7 fixes R5).
  if (p->pair != a->h.pair || (a->unconfirmed && !(p->flags & PLAN_HAS_TEMPLATE))) return START_SYNCING;
  if (!(p->flags & PLAN_HAS_TEMPLATE)) return START_NONE;
  // phone-only first: JS sends such a template with no ids (review T8 R9)
  if (p->template_.flags & WK_PHONE_ONLY) return START_ON_PHONE;
  return p->template_.rids[0] ? START_ROUTINE : START_NONE;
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

static uint32_t mix(uint32_t h, const char *s) { return h * 31u ^ core_fnv(s); }

uint32_t screen_start_sig(void) {
  App *a = app_get();
  const CorePlan *p = a->plan;
  int kind = screen_start_kind();
  uint32_t h = (uint32_t)kind + 1 + a->h.pair * 7u;
  if (kind == START_CONTINUE || kind == START_USE_PHONE) h = mix(h, p->workout.id);
  else if (kind == START_ROUTINE || kind == START_ON_PHONE) h = mix(mix(h, p->template_.rids), p->template_.name);
  for (int i = 0; i < screen_others_count(); i++) {
    const CoreRoutine *r = &p->others[screen_other_at(i)];
    h = mix(mix(mix(h, r->folder), r->rids), r->name);
    h = h * 31u + r->flags;
  }
  return h * 31u + (uint32_t)p->more_others;
}

// --- Set
//
// The rule (review T8 R1-R4): what the user acts on is the frame last drawn, its set found again by
// identity (workout, row key, side) and checked to be the same kind of set (boxes, unit). Checking
// changes nothing; only draw (screen_set) selects a row or resets the numbers being edited.

// The numbers being edited, and what they belong to: kept while the workout, row and side are the same.
static struct {
  uint32_t wid_hash, key;
  int side, unit, has;  // another unit or other boxes: the edit is not for this set (r2 R1)
  int32_t w;
  int r, sec, focus;
} s_draft;

// A set as the screen showed it: who it is, and what kind of set it was.
typedef struct {
  uint32_t wid, key;
  int side, kind, has, unit;
  int wait[4];  // "All sets done": its waiting line (unsent sets, other, accepted, skipped note)
  uint32_t name;  // and the workout's name it shows (review T10 r3 R2)
} Frame;

static SetView s_view;     // the view last drawn, values as shown
static Frame s_drawn;      // its frame
static uint32_t s_open;    // the workout Set was opened for (0: whatever runs)

static bool row_open(const CoreWorkout *w, const CoreSession *ss, int ei, int si) {
  if (ei < 0 || ei >= w->n_entries || si < 0 || si >= w->entries[ei].n_sets) return false;
  const CoreSet *s = &w->entries[ei].sets[si];
  return !(s->flags & SET_DONE) && !core_is_skipped(ss, core_row_key(w, ei, si)) && !core_is_passed(ss, w, ei);
}

// Where row key `key` is now, if it is still open.
static bool find_row(const CoreWorkout *w, const CoreSession *ss, uint32_t key, int *ei, int *si) {
  if (!key) return false;
  for (int e = 0; e < w->n_entries; e++)
    for (int s = 0; s < w->entries[e].n_sets; s++)
      if (core_row_key(w, e, s) == key) {
        if (!row_open(w, ss, e, s)) return false;
        *ei = e;
        *si = s;
        return true;
      }
  return false;
}

// Where row key `key` is now, open or not. A key from before the phone gave the rows ids is found by
// its place: the anchor keeps it when its move did not write (review T10 r3 R5).
static bool locate_row(const CoreWorkout *w, uint32_t key, int *ei, int *si) {
  if (!key) return false;
  for (int e = 0; e < w->n_entries; e++)
    for (int s = 0; s < w->entries[e].n_sets; s++)
      if (core_row_key(w, e, s) == key || core_place_key(w->entries[e].ex_id, e, s) == key) {
        *ei = e;
        *si = s;
        return true;
      }
  return false;
}

static uint32_t next_key(int ei, int si, int *rest_s);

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

// A side's numbers as JS sent them (it already put the row's in for a side without its own): a
// zero is a zero (review T8 R10).
static void set_values(const CoreSet *s, int side, int32_t *wt, int *r, int *sec) {
  bool sides = (s->flags & SET_SIDES) && side != SIDE_NONE;
  *wt = !sides ? s->w : side == SIDE_L ? s->wl : s->wr;
  *r = !sides ? (int)s->r : side == SIDE_L ? s->rl : s->rr;
  *sec = s->sec;
}

// The view of the workout now, and its frame. Changes nothing: the row it would select is in *sel.
static void make(SetView *v, Frame *f, uint32_t *sel) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  const CoreSession *ss = &a->ss;
  memset(v, 0, sizeof *v);
  memset(f, 0, sizeof *f);
  v->partner = -1;
  *sel = ss->sel_row;
  if (!core_live_running(a->live)) return;  // SET_NONE
  uint32_t wid = core_fnv(w->id);
  if (s_open && wid != s_open) return;  // another workout than the one opened: Start again (R2)
  f->wid = wid;
  if (w->flags & WK_PHONE_ONLY) {
    v->kind = f->kind = SET_PHONE_WK;
    return;
  }
  int ei, si;
  if (!find_row(w, ss, ss->sel_row, &ei, &si)) {
    // The selected row is done (its next selection did not save, or the phone did it): the next is
    // found from it, as after logging it (a superset's partner); else from the phone's exercise.
    // The last set logged here (kept with its event) comes first when the selection was chosen
    // before it: the selection saves after it failed (R11).
    const CoreOutboxHeader *h = &a->h;
    uint32_t anchor = h->last_wid == wid ? h->last_key : 0;
    uint32_t from[2] = { ss->sel_row, 0 };  // a newer selection gone: the phone's exercise (spec)
    if (anchor && ss->sel_seq < h->last_seq) {
      from[0] = anchor;
      from[1] = ss->sel_row;
    }
    uint32_t nk = 0;
    for (int k = 0; k < 2 && !(nk && find_row(w, ss, nk, &ei, &si)); k++) {
      int le, ls;
      nk = locate_row(w, from[k], &le, &ls) ? next_key(le, ls, NULL) : 0;
    }
    if (!nk || !find_row(w, ss, nk, &ei, &si)) {
      ei = open_from(w, ss, w->cur);
      si = ei >= 0 ? core_set_index(w, ss, ei, -1) : -1;
    }
    *sel = ei >= 0 && si >= 0 ? core_row_key(w, ei, si) : 0;
  }
  if (ei < 0 || si < 0) {
    v->kind = f->kind = SET_ALL_DONE;
    f->wait[0] = a->unsent_sets;
    f->wait[1] = a->unsent_other;
    f->wait[2] = a->accepted;
    f->wait[3] = a->ss.skipped_n;
    f->name = core_fnv(w->name);
    return;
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
  v->has = core_set_boxes(e, row) & (BOX_W | BOX_R | BOX_S);
  v->kind = phone_entry(e) || !v->has ? SET_PHONE : SET_ROW;
  f->key = core_row_key(w, ei, si);
  f->side = v->side;
  f->kind = v->kind;
  f->has = v->has;
  f->unit = e->unit;
  if (v->kind != SET_ROW) return;
  if (s_draft.wid_hash == wid && s_draft.key == f->key && s_draft.side == v->side && s_draft.unit == f->unit &&
      s_draft.has == f->has) {
    v->w = s_draft.w;
    v->r = s_draft.r;
    v->sec = s_draft.sec;
    v->focus = s_draft.focus;
  } else {
    set_values(row, v->side, &v->w, &v->r, &v->sec);
    // the outlined box starts on weight (the spec; Zepp starts on reps)
    v->focus = (v->has & BOX_W) ? BOX_W : (v->has & BOX_R) ? BOX_R : BOX_S;
  }
}

// A selection is saved, or not made: memory never says what storage does not (Global Constraints).
static bool select_key(uint32_t key) {
  CoreSession *ss = &app_get()->ss;
  if (ss->sel_row == key) return true;
  uint32_t was = ss->sel_row, was_seq = ss->sel_seq;
  ss->sel_row = key;
  ss->sel_seq = app_get()->h.seq;  // chosen knowing every set logged so far (R11)
  if (app_save_session()) return true;
  ss->sel_row = was;
  ss->sel_seq = was_seq;
  return false;
}

void screen_set_open(void) {
  App *a = app_get();
  s_open = core_live_running(a->live) ? core_fnv(a->plan->workout.id) : 0;
}

bool screen_set_bound(void) {
  App *a = app_get();
  return core_live_running(a->live) && (!s_open || core_fnv(a->plan->workout.id) == s_open);
}

static void end_reset(void);
static void finish_due(void);

void screen_reset(void) {
  end_reset();
  memset(&s_draft, 0, sizeof s_draft);
  memset(&s_view, 0, sizeof s_view);
  memset(&s_drawn, 0, sizeof s_drawn);
  s_open = 0;
}

const SetView *screen_set(void) {
  uint32_t sel;
  make(&s_view, &s_drawn, &sel);
  select_key(sel);  // not saved: found again the same way next time
  if (s_view.kind == SET_ROW) {
    s_draft.wid_hash = s_drawn.wid;
    s_draft.key = s_drawn.key;
    s_draft.side = s_drawn.side;
    s_draft.unit = s_drawn.unit;
    s_draft.has = s_drawn.has;
    s_draft.w = s_view.w;
    s_draft.r = s_view.r;
    s_draft.sec = s_view.sec;
    s_draft.focus = s_view.focus;
  }
  return &s_view;
}

const SetView *screen_set_last(void) { return &s_view; }

// The set of frame `want` is still the one to do: its place now in *ei/*si. Changes nothing.
static int target(const Frame *want, int *ei, int *si) {
  App *a = app_get();
  if (!want->wid || !core_live_running(a->live) || core_fnv(a->plan->workout.id) != want->wid) return SCREEN_GONE;
  SetView v;
  Frame f;
  uint32_t sel;
  make(&v, &f, &sel);
  if (!f.wid) return SCREEN_GONE;
  if (f.key != want->key || f.side != want->side || f.kind != want->kind || f.has != want->has ||
      f.unit != want->unit || memcmp(f.wait, want->wait, sizeof f.wait) != 0 ||
      f.name != want->name)
    return SCREEN_MOVED;
  *ei = v.ei;
  *si = v.si;
  return 0;
}

int screen_set_turn(int steps) {
  int ei, si, moved = target(&s_drawn, &ei, &si);
  if (moved) return moved;
  if (s_drawn.kind != SET_ROW) return 0;
  const CoreEntry *e = &app_get()->plan->workout.entries[ei];
  if (s_draft.focus == BOX_W) s_draft.w = core_step_weight(s_draft.w, e->step, e->unit, steps);
  else if (s_draft.focus == BOX_R) s_draft.r = core_step_reps(s_draft.r, steps);
  else {
    int sec = s_draft.sec + steps * 5;
    s_draft.sec = sec < 0 ? 0 : sec > 3600 ? 3600 : sec;
  }
  return 0;
}

int screen_set_switch(void) {
  int ei, si, moved = target(&s_drawn, &ei, &si);
  if (moved) return moved;
  if (s_drawn.kind != SET_ROW) return 0;
  if (s_draft.focus == BOX_W && (s_drawn.has & BOX_R)) s_draft.focus = BOX_R;
  else if (s_draft.focus == BOX_R && (s_drawn.has & BOX_W)) s_draft.focus = BOX_W;
  return 0;
}

// The row to select after (ei, si) is done, skipped or passed (si -1: the whole entry), as a key.
// *rest_s (when asked): the rest that comes first, in seconds, 0 for none (core_rest_after).
static uint32_t next_key(int ei, int si, int *rest_s) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  bool rest;
  int ni = core_next(w, &a->ss, ei, si, &rest);
  if (rest_s) *rest_s = core_rest_after(w, ei, ni, rest);
  // the row's other side comes next: that row, wherever it is in its entry now (r2)
  if (ni == ei && si >= 0 && row_open(w, &a->ss, ei, si)) return core_row_key(w, ei, si);
  int nsi = ni >= 0 && ni < w->n_entries ? core_set_index(w, &a->ss, ni, -1) : -1;
  return nsi >= 0 ? core_row_key(w, ni, nsi) : 0;
}

// A set logged with the values shown: the event first (what counts), then the next row selected,
// and only then the sync and the screens (they may replace the workout: review T8 R4).
static int log_set(int ei, int si, int side, int32_t wt, int r, int sec) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  const CoreEntry *e = &w->entries[ei];
  uint16_t ms;
  uint32_t at = app_now(&ms);
  CoreEvent ev;
  // the set's heart rate so far (Task 11), copied first: recording it may end an overdue rest, which
  // starts the next set's readings, and the event and the totals must have the same ones (review R3)
  app_hr_boundary();  // a rest that ended since the last check (on the phone) drops its readings (R2)
  CoreHr set;
  hr_set_get(&set);
  int hr_avg, hr_max;
  if (!core_hr_result(&set, &hr_avg, &hr_max)) hr_avg = hr_max = 0;
  core_make_set_event(&ev, w, ei, si, side, wt, r, sec, core_set_boxes(e, &e->sets[si]), at, ms, hr_avg, hr_max);
  int res = app_record_quiet(&ev);
  if (res != OB_OK) return res;  // nothing changed: the same set stays up with its numbers (its readings too)
  hr_set_begin();  // recorded: the next set starts over, its readings into the workout's totals
  if (set.n) {
    core_hr_merge(&a->ss, &set);
    if (!app_save_session()) APP_LOG(APP_LOG_LEVEL_WARNING, "heart-rate totals not saved");
  }
  s_draft.key = 0;               // the next set starts from its own numbers, weight outlined
  int rest_s;
  select_key(next_key(ei, si, &rest_s));
  // The rest it starts (Task 9), here and only here: a set logged (Select, or Hold's Stop), not a
  // skip, a pass or a redraw. Its change is the tick's own time, so the phone's rest for this tick
  // (stamped with it) is not taken for a newer one (spec "Rest").
  if (rest_s > 0) {
    CoreSession was = a->ss;
    uint64_t tick = (uint64_t)at * 1000 + ms;
    core_rest_set(&a->ss, tick + (uint64_t)rest_s * 1000, (uint32_t)rest_s, tick);
    app_rest_commit(&was, true);
  }
  if (open_from(w, &a->ss, 0) < 0) {  // its last open set: Finish, bound and put up before the sync (brief 1)
    finish_due();
    app_changed();
  }
  app_sync();
  app_changed();
  return OB_OK;
}

// Skip or pass: the session's change and the next selection saved together, or neither (R3).
static int session_step(bool skip, int ei, int si) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  CoreSession was = a->ss;
  bool room = skip ? core_skip(&a->ss, core_row_key(w, ei, si)) : core_pass_entry(&a->ss, w, ei);
  if (!room) {
    a->ss = was;
    return OB_FULL;
  }
  a->ss.sel_row = next_key(ei, -1, NULL);  // after a skip or a pass, si = -1 (Task 1 note); no rest
  a->ss.sel_seq = a->h.seq;
  if (!app_save_session()) {
    a->ss = was;
    return OB_FAIL;
  }
  if (!skip && open_from(w, &a->ss, 0) < 0) finish_due();  // Select passed the last open one
  hr_set_begin();  // what was read during a set skipped or passed is no set's (Task 11 review R2)
  app_changed();
  return OB_OK;
}

int screen_set_select(void) {
  int ei, si, moved = target(&s_drawn, &ei, &si);
  if (moved) return moved;
  if (s_drawn.kind == SET_PHONE) return session_step(false, ei, si);
  if (s_drawn.kind == SET_ALL_DONE) {  // Select on "All sets done": Finish
    finish_due();
    app_changed();
    return OB_OK;
  }
  if (s_drawn.kind != SET_ROW || s_drawn.has == BOX_S) return SCREEN_MOVED;  // a hold is logged by its Stop
  return log_set(ei, si, s_drawn.side, s_view.w, s_view.r, s_view.sec);
}

int screen_set_skip(void) {
  int ei, si, moved = target(&s_drawn, &ei, &si);
  if (moved) return moved;
  if (s_drawn.kind != SET_ROW && s_drawn.kind != SET_PHONE) return SCREEN_MOVED;
  return session_step(true, ei, si);
}

// A hold: what it is for is fixed when it starts (its own frame, apart from the Set screen's);
// the Stop finds that set again.
static struct {
  bool on;
  Frame f;
  int32_t w;
  int r;
} s_hold;

bool screen_hold_begin(void) {
  int ei, si;
  if (target(&s_drawn, &ei, &si)) return false;  // the plank drawn is not the one to do now
  if (s_drawn.kind != SET_ROW || s_drawn.has != BOX_S) return false;
  s_hold.on = true;
  s_hold.f = s_drawn;
  s_hold.w = s_view.w;
  s_hold.r = s_view.r;
  return true;
}

int screen_hold_stop(uint32_t sec) {
  if (!s_hold.on) return SCREEN_MOVED;
  int ei, si, moved = target(&s_hold.f, &ei, &si);
  if (moved) {
    s_hold.on = false;
    return moved;
  }
  int r = log_set(ei, si, s_hold.f.side, s_hold.w, s_hold.r, sec > 3600 ? 3600 : (int)sec);
  // not saved: the hold stays, its seconds with the caller, for another try (r2)
  if (r == OB_OK) s_hold.on = false;
  return r;
}

void screen_hold_drop(void) { s_hold.on = false; }

// --- Rest (Task 9): what the Rest screen shows, and its buttons, acting on the rest drawn.

static struct {
  uint32_t wid, gen;
  int kind;
} s_rest_drawn;

static int rest_kind_at(uint64_t now_ms) {
  App *a = app_get();
  if (a->unconfirmed) return REST_HIDE;  // whose rest it is is not known yet (review T9 round 2)
  if (!core_resume_in_rest(&a->ss, &a->plan->workout, a->live, (uint32_t)(now_ms / 1000))) return REST_HIDE;
  return core_rest_paused(&a->ss) ? REST_PAUSED_VIEW : REST_RUN;
}

bool screen_rest_up(void) { return app_get()->plan && rest_kind_at(app_now_ms()) != REST_HIDE; }

const RestView *screen_rest(void) {
  static RestView v;
  App *a = app_get();
  memset(&v, 0, sizeof v);
  uint64_t now_ms = app_now_ms();
  v.kind = rest_kind_at(now_ms);
  s_rest_drawn.kind = v.kind;
  s_rest_drawn.wid = core_fnv(a->plan->workout.id);
  s_rest_drawn.gen = a->ss.rest_gen;
  if (v.kind == REST_HIDE) return &v;
  uint32_t now = (uint32_t)(now_ms / 1000);
  v.left = v.kind == REST_PAUSED_VIEW ? a->ss.rest_left : (int)(a->ss.rest_end - now);
  v.total = (int)a->ss.rest_total > v.left ? (int)a->ss.rest_total : v.left;
  v.no_alarm = v.kind == REST_RUN && app_rest_no_alarm();
  // up next: the set to do now, worked out without recording Set's frame or saving a selection
  Frame f;
  uint32_t sel;
  make(&v.next, &f, &sel);
  return &v;
}

// The rest drawn is still the rest at `now_ms`: the same workout, number and kind. Else the press
// redraws. The press acts at that same time, so it cannot check before the end and act after it (R6).
static bool rest_still(uint64_t now_ms) {
  App *a = app_get();
  return s_rest_drawn.kind != REST_HIDE && s_rest_drawn.kind == rest_kind_at(now_ms) &&
         s_rest_drawn.wid == core_fnv(a->plan->workout.id) && s_rest_drawn.gen == a->ss.rest_gen;
}

int screen_rest_add(int delta_s) {
  uint64_t now = app_now_ms();
  if (!rest_still(now)) return SCREEN_MOVED;
  App *a = app_get();
  if (s_rest_drawn.kind != REST_RUN) return 0;  // paused on the phone: Up and Down do nothing
  CoreSession was = a->ss;
  core_rest_add(&a->ss, delta_s, (uint32_t)(now / 1000), now);
  if (!app_rest_commit(&was, false)) return OB_FAIL;
  app_changed();
  return OB_OK;
}

int screen_rest_skip(void) {
  uint64_t now = app_now_ms();
  if (!rest_still(now)) return SCREEN_MOVED;
  App *a = app_get();
  CoreSession was = a->ss;
  core_rest_clear(&a->ss, now);  // the watch's own change: a skip of a paused one too
  if (!app_rest_commit(&was, false)) return OB_FAIL;
  hr_set_begin();  // the next set's heart rate starts here (Task 11)
  app_changed();
  return OB_OK;
}

bool screen_open_on_set(bool launch) {
  App *a = app_get();
  if (!a->plan) return false;
  bool woke = app_rest_take_woke();
  if (screen_summary()) return false;  // it closes to Start: a rest's end under it is let go (T10)
  return screen_start_kind() == START_CONTINUE && (woke || (launch && screen_rest_up()));
}

// --- Finish, Discard, the summary (Task 10)

// What Finish and the Discard confirm show, and act on: a press counts only while it is still so.
typedef struct {
  uint32_t wid, pair;
  int live, done;
  int unsent_sets, unsent_other, accepted, skipped;  // the waiting line (fmt_waiting)
  CoreSummary sum;
} EndFrame;
typedef struct {
  uint32_t wid;   // the workout it opened for (0: none)
  EndFrame drawn; // as last drawn (wid 0: not drawn)
  FinishView view;
} EndScreen;
static EndScreen s_fin, s_dis;
static bool s_fin_due;

static void end_frame(EndFrame *f) {
  App *a = app_get();
  const CoreWorkout *w = &a->plan->workout;
  memset(f, 0, sizeof *f);
  if (!core_live_running(a->live)) return;
  f->wid = core_fnv(w->id);
  f->pair = a->h.pair;
  f->live = a->live;
  for (int e = 0; e < w->n_entries; e++)
    for (int k = 0; k < w->entries[e].n_sets; k++) {
      uint8_t fl = w->entries[e].sets[k].flags;
      f->done += ((fl & SET_DONE) != 0) + ((fl & SET_L_DONE) != 0) + ((fl & SET_R_DONE) != 0);
    }
  f->unsent_sets = a->unsent_sets;
  f->unsent_other = a->unsent_other;
  f->accepted = a->accepted;
  f->skipped = a->ss.skipped_n;
  f->sum = core_summary(w, 0, &a->ss);
  f->sum.duration_s = 0;  // the clock is not part of what is drawn
}

static bool end_same(const EndFrame *x, const EndFrame *y) {
  return x->wid == y->wid && x->pair == y->pair && x->live == y->live && x->done == y->done &&
         x->unsent_sets == y->unsent_sets && x->unsent_other == y->unsent_other && x->accepted == y->accepted && x->skipped == y->skipped &&
         x->sum.sets == y->sum.sets && x->sum.cut_entries == y->sum.cut_entries && x->sum.cut_sets == y->sum.cut_sets &&
         strcmp(x->sum.name, y->sum.name) == 0;
}

static void end_reset(void) {
  memset(&s_fin, 0, sizeof s_fin);
  memset(&s_dis, 0, sizeof s_dis);
  s_fin_due = false;
}

static void end_open(EndScreen *es) {
  App *a = app_get();
  memset(es, 0, sizeof *es);
  if (core_live_running(a->live)) es->wid = core_fnv(a->plan->workout.id);
}

static const FinishView *end_draw(EndScreen *es) {
  EndFrame now;
  end_frame(&now);
  memset(&es->view, 0, sizeof es->view);
  memset(&es->drawn, 0, sizeof es->drawn);
  if (!es->wid || now.wid != es->wid) return &es->view;  // FIN_GONE
  es->drawn = now;
  es->view.kind = FIN_SHOW;
  es->view.sum = now.sum;
  return &es->view;
}

static int end_select(EndScreen *es, int type) {
  EndFrame now;
  end_frame(&now);
  if (!es->wid || now.wid != es->wid) return SCREEN_GONE;
  if (!es->drawn.wid || !end_same(&now, &es->drawn)) return SCREEN_MOVED;
  int r = app_end(type);
  if (r == OB_OK) memset(es, 0, sizeof *es);
  return r;
}

// The last open set logged: Finish opens for this workout, before the sync can change it (brief 1).
static void finish_due(void) {
  end_open(&s_fin);
  s_fin_due = s_fin.wid != 0;
}

bool screen_finish_take(void) {
  bool due = s_fin_due;
  s_fin_due = false;
  return due;
}
bool screen_menu_finish(void) { end_open(&s_fin); return s_fin.wid != 0; }
bool screen_menu_discard(void) { end_open(&s_dis); return s_dis.wid != 0; }
const FinishView *screen_finish(void) { return end_draw(&s_fin); }
const FinishView *screen_discard(void) { return end_draw(&s_dis); }
int screen_finish_select(void) { return end_select(&s_fin, EV_FINISH); }
int screen_discard_select(void) { return end_select(&s_dis, EV_DISCARD); }

const AppEnded *screen_summary(void) {
  App *a = app_get();
  if (!a->shown.on) return NULL;
  if (a->shown.pair != a->h.pair) {  // another pairing now: never shown under it
    memset(&a->shown, 0, sizeof a->shown);
    return NULL;
  }
  return &a->shown;
}
void screen_summary_close(void) { memset(&app_get()->shown, 0, sizeof app_get()->shown); }

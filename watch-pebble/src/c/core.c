// core.c: see core.h. Navigation is a port of watch-zepp/lib/session.js (sideUp, setIndex, next),
// with skips kept by row key instead of by exercise and position.
#include "core.h"

#include <stdio.h>
#include <string.h>

// PEBBLE: FNV-1a, a tiny well-known string hash. The watch keeps 4-byte hashes of row and workout
// ids instead of the ids themselves, so the session fits one 256-byte storage value.
uint32_t core_fnv(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) {
    h ^= (uint8_t)*s;
    h *= 16777619u;
  }
  return h ? h : 1;  // 0 is kept for "none"
}

uint32_t core_row_key(const CoreWorkout *w, int ei, int si) {
  const CoreEntry *e = &w->entries[ei];
  const CoreSet *s = &e->sets[si];
  if (s->sid[0]) return core_fnv(s->sid);
  char buf[CORE_EXID_LEN + 16];
  snprintf(buf, sizeof buf, "%s#%d#%d", e->ex_id, ei, si);
  return core_fnv(buf);
}

bool core_is_skipped(const CoreSession *ss, uint32_t key) {
  for (int i = 0; i < ss->n_skips; i++)
    if (ss->skips[i] == key) return true;
  return false;
}

bool core_skip(CoreSession *ss, uint32_t key) {
  if (core_is_skipped(ss, key)) return true;
  if (ss->n_skips >= CORE_MAX_SKIPS) return false;
  ss->skips[ss->n_skips++] = key;
  return true;
}

// An exercise's identity for a pass: its id and which time it comes in the workout, so the mark
// stays with it when the phone reorders the exercises. It shares the skip list with the rows.
static uint32_t entry_key(const CoreWorkout *w, int ei) {
  int nth = 0;
  for (int i = 0; i < ei; i++)
    if (strcmp(w->entries[i].ex_id, w->entries[ei].ex_id) == 0) nth++;
  char buf[CORE_EXID_LEN + 8];
  snprintf(buf, sizeof buf, "%s#e%d", w->entries[ei].ex_id, nth);
  return core_fnv(buf);
}

bool core_pass_entry(CoreSession *ss, const CoreWorkout *w, int ei) {
  if (ei < 0 || ei >= w->n_entries) return false;
  return core_skip(ss, entry_key(w, ei));
}

bool core_is_passed(const CoreSession *ss, const CoreWorkout *w, int ei) {
  return ei >= 0 && ei < w->n_entries && core_is_skipped(ss, entry_key(w, ei));
}

int core_side_up(const CoreSet *s) {
  if (!s || !(s->flags & SET_SIDES)) return SIDE_NONE;
  if (!(s->flags & SET_L_DONE)) return SIDE_L;
  if (!(s->flags & SET_R_DONE)) return SIDE_R;
  return SIDE_NONE;
}

int core_set_index(const CoreWorkout *w, const CoreSession *ss, int ei, int picked) {
  if (ei < 0 || ei >= w->n_entries || core_is_passed(ss, w, ei)) return -1;
  const CoreEntry *e = &w->entries[ei];
  if (picked >= 0 && picked < e->n_sets && !(e->sets[picked].flags & SET_DONE)) return picked;
  for (int i = 0; i < e->n_sets; i++)
    if (!(e->sets[i].flags & SET_DONE) && !core_is_skipped(ss, core_row_key(w, ei, i))) return i;
  return -1;
}

static bool open_entry(const CoreWorkout *w, const CoreSession *ss, int ei) {
  return core_set_index(w, ss, ei, -1) >= 0;
}

static int first_open(const CoreWorkout *w, const CoreSession *ss, int from, int to) {
  for (int i = from; i < to; i++)
    if (open_entry(w, ss, i)) return i;
  return -1;
}

int core_next(const CoreWorkout *w, const CoreSession *ss, int ei, int si, bool *rest) {
  *rest = false;
  if (ei < 0 || ei >= w->n_entries) return w->cur;
  const CoreEntry *e = &w->entries[ei];
  const int count = w->n_entries;
  // the other side of the same row comes straight after, without a rest
  if (si >= 0 && si < e->n_sets && core_side_up(&e->sets[si]) != SIDE_NONE && !core_is_passed(ss, w, ei))
    return ei;
  int o;
  if (e->group) {
    int lo = ei, hi = ei;
    while (lo > 0 && w->entries[lo - 1].group == e->group) lo--;
    while (hi + 1 < count && w->entries[hi + 1].group == e->group) hi++;
    if (hi > lo) {
      // a superset goes round in turns: the members after this one, then from the first
      for (int i = ei + 1; i <= hi; i++)
        if (open_entry(w, ss, i)) return i;
      for (int i = lo; i <= ei; i++)
        if (open_entry(w, ss, i)) { *rest = true; return i; }
      *rest = true;
      o = first_open(w, ss, hi + 1, count);
      if (o < 0) o = first_open(w, ss, 0, lo);
      return o >= 0 ? o : count;
    }
  }
  *rest = true;
  if (open_entry(w, ss, ei)) return ei;
  o = first_open(w, ss, ei + 1, count);
  if (o < 0) o = first_open(w, ss, 0, ei);
  return o >= 0 ? o : count;
}

// PEBBLE: one storage value holds at most 256 bytes (PERSIST_DATA_MAX_LENGTH). The session and each
// outbox event must each fit one, so they are written whole or not at all.
_Static_assert(sizeof(CoreSession) <= 256, "CoreSession must fit one storage value");
_Static_assert(sizeof(CoreEvent) <= 256, "CoreEvent must fit one storage value");

// --- Sets, events, summary, heart rate (Task 2): ports of watch-zepp/lib/session.js --------------

// Copy a C string into a fixed buffer, cut to fit and always terminated.
static void copy_str(char *dst, size_t n, const char *src) {
  size_t i = 0;
  if (src)
    for (; i + 1 < n && src[i]; i++) dst[i] = src[i];
  dst[i] = 0;
}

static bool valid_row(const CoreWorkout *w, int ei, int si) {
  return ei >= 0 && ei < w->n_entries && si >= 0 && si < w->entries[ei].n_sets;
}

uint8_t core_set_boxes(const CoreEntry *e, const CoreSet *s) {
  if (e->mode == MODE_CARDIO) return 0;
  if (e->mode == MODE_TIME) return HAS_SEC;
  if ((e->flags & EX_BODYWEIGHT) && !(s->has & HAS_W)) return HAS_R;
  return HAS_W | HAS_R;
}

void core_tick(CoreWorkout *w, int ei, int si, int side, int32_t wt, int r, int sec, uint8_t has, uint64_t at_ms) {
  if (!valid_row(w, ei, si)) return;
  CoreSet *s = &w->entries[ei].sets[si];
  if (side != SIDE_NONE && (s->flags & SET_SIDES)) {
    // markSide: one side done; the row follows both (the phone's syncSideAggregate)
    if (side == SIDE_L) {
      s->flags |= SET_L_DONE;
      if (has & HAS_W) s->wl = wt;
      if (has & HAS_R) s->rl = (int16_t)r;
    } else {
      s->flags |= SET_R_DONE;
      if (has & HAS_W) s->wr = wt;
      if (has & HAS_R) s->rr = (int16_t)r;
    }
    if ((s->flags & SET_L_DONE) && (s->flags & SET_R_DONE)) s->flags |= SET_DONE;
    s->r = (int16_t)(s->rl + s->rr);
    s->w = s->wl > s->wr ? s->wl : s->wr;
    s->has |= has & (HAS_W | HAS_R);
    if (at_ms > s->at) s->at = at_ms;
    return;
  }
  s->flags |= SET_DONE;
  if (has & HAS_W) s->w = wt;
  if (has & HAS_R) s->r = (int16_t)r;
  if (has & HAS_SEC) s->sec = (int16_t)sec;
  s->has |= has & (HAS_W | HAS_R | HAS_SEC);
  s->at = at_ms;
}

void core_make_set_event(CoreEvent *ev, const CoreWorkout *w, int ei, int si, int side, int32_t wt, int r, int sec,
                         uint8_t has, uint32_t at, uint16_t ms, int hr_avg, int hr_max) {
  memset(ev, 0, sizeof *ev);
  if (!valid_row(w, ei, si)) return;
  const CoreEntry *e = &w->entries[ei];
  const CoreSet *s = &e->sets[si];
  ev->type = EV_SET_DONE;
  copy_str(ev->wid, sizeof ev->wid, w->id);
  copy_str(ev->ex_id, sizeof ev->ex_id, e->ex_id);
  copy_str(ev->sid, sizeof ev->sid, s->sid);
  ev->ei = (uint8_t)ei;
  ev->si = (uint8_t)si;
  ev->side = (uint8_t)(side != SIDE_NONE && (s->flags & SET_SIDES) ? side : SIDE_NONE);
  ev->has = has & (HAS_W | HAS_R | HAS_SEC);
  if (ev->has & HAS_W) ev->w = wt;
  if (ev->has & HAS_R) ev->r = (int16_t)r;
  if (ev->has & HAS_SEC) ev->sec = (int16_t)sec;
  if (hr_avg > 0 && hr_max > 0) {
    ev->has |= HAS_HR;
    ev->hr_avg = (uint8_t)(hr_avg > 255 ? 255 : hr_avg);
    ev->hr_max = (uint8_t)(hr_max > 255 ? 255 : hr_max);
  }
  ev->at = at;
  ev->ms = ms;
}

void core_make_start_event(CoreEvent *ev, const char *wid, const char *rids, uint32_t at, uint16_t ms) {
  memset(ev, 0, sizeof *ev);
  ev->type = EV_START;
  copy_str(ev->wid, sizeof ev->wid, wid);
  copy_str(ev->rids, sizeof ev->rids, rids);
  ev->at = at;
  ev->ms = ms;
}

void core_make_end_event(CoreEvent *ev, int type, const char *wid, uint32_t at, uint16_t ms) {
  memset(ev, 0, sizeof *ev);
  ev->type = (uint8_t)type;
  copy_str(ev->wid, sizeof ev->wid, wid);
  ev->at = at;
  ev->ms = ms;
}

void core_assign_id(CoreOutboxHeader *h, CoreEvent *ev) {
  char digits[8];
  int n = 0;
  uint32_t v = ++h->seq;
  do {
    digits[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[v % 36];
    v /= 36;
  } while (v);
  char num[8];
  for (int i = 0; i < n; i++) num[i] = digits[n - 1 - i];
  num[n] = 0;
  snprintf(ev->id, sizeof ev->id, "%s-%s", h->prefix, num);
}

void core_start_from(CoreWorkout *dst, const CoreWorkout *tmpl, const char *wid, uint32_t at) {
  *dst = *tmpl;
  copy_str(dst->id, sizeof dst->id, wid);
  dst->start = at;
  dst->rest_state = REST_NONE;
  dst->phone_rest_left_s = dst->phone_rest_total_s = 0;
  dst->phone_rest_end_ms = dst->rest_at_ms = 0;
  dst->cur = 0;
  for (int i = 0; i < dst->n_entries; i++) {
    CoreEntry *e = &dst->entries[i];
    for (int j = 0; j < e->n_sets; j++) {
      CoreSet *s = &e->sets[j];
      s->flags &= (uint8_t)~(SET_DONE | SET_L_DONE | SET_R_DONE);
      s->sid[0] = 0;
      s->at = 0;
    }
  }
}

int32_t core_step_weight(int32_t w, int32_t step, int unit, int steps) {
  if (w < 0) w = 0;
  if (steps == 0) return w;
  if (step <= 0) step = unit == UNIT_LB ? 500 : 250;
  // an off-grid weight lands on the grid first: down to it going up, up to it going down
  int64_t k = steps > 0 ? w / step : (w + step - 1) / step;
  int64_t v = (k + steps) * step;
  if (v < 0) return 0;
  return v > INT32_MAX ? INT32_MAX : (int32_t)v;
}

int core_step_reps(int r, int steps) {
  int v = r + steps;
  return v < 0 ? 0 : v > 999 ? 999 : v;
}

void core_fmt_weight(char *buf, size_t n, int32_t hundredths) {
  const char *sign = hundredths < 0 ? "-" : "";
  uint32_t a = hundredths < 0 ? (uint32_t)(-(int64_t)hundredths) : (uint32_t)hundredths;
  unsigned whole = (unsigned)(a / 100), frac = (unsigned)(a % 100);
  if (frac == 0) snprintf(buf, n, "%s%u", sign, whole);
  else if (frac % 10 == 0) snprintf(buf, n, "%s%u.%u", sign, whole, frac / 10);
  else snprintf(buf, n, "%s%u.%02u", sign, whole, frac);
}

bool core_beats_best(const CoreEntry *e, int si) {
  if (si < 0 || si >= e->n_sets || !(e->flags & EX_HAS_BEST)) return false;
  const CoreSet *s = &e->sets[si];
  if (e->mode == MODE_TIME) return e->best_sec > 0 && s->sec > e->best_sec;
  if (e->mode == MODE_CARDIO || (e->best_w <= 0 && e->best_r <= 0)) return false;
  if (s->w != e->best_w) return s->w > 0 && ((e->flags & EX_ASSISTED) ? s->w < e->best_w : s->w > e->best_w);
  return s->r > e->best_r;
}

// PEBBLE: no floats, so the pound is 45359237 / 100000000 kg, in 64-bit integers, rounded half up.
// The whole part and the remainder are scaled apart, so a huge total cannot overflow.
static int64_t convert_volume(int64_t v, int to_unit) {
  const int64_t num = to_unit == UNIT_KG ? 45359237 : 100000000;
  const int64_t den = to_unit == UNIT_KG ? 100000000 : 45359237;
  return v / den * num + ((v % den) * num + den / 2) / den;
}

CoreSummary core_summary(const CoreWorkout *w, uint32_t end, const CoreSession *ss) {
  CoreSummary m;
  memset(&m, 0, sizeof m);
  copy_str(m.name, sizeof m.name, w->name);
  m.unit = w->unit;
  int64_t same = 0, other = 0;  // in the workout's unit, and in the other one
  for (int i = 0; i < w->n_entries; i++) {
    const CoreEntry *e = &w->entries[i];
    bool pr = false;
    int64_t v = 0;
    for (int j = 0; j < e->n_sets; j++) {
      const CoreSet *s = &e->sets[j];
      if (s->flags & SET_WARMUP) continue;
      if (s->flags & SET_SIDES) {
        if (s->flags & SET_L_DONE) v += (int64_t)s->wl * s->rl;
        if (s->flags & SET_R_DONE) v += (int64_t)s->wr * s->rr;
        if (s->flags & SET_DONE) m.sets++;
      } else if (s->flags & SET_DONE) {
        m.sets++;
        if (e->mode == MODE_REPS) v += (int64_t)s->w * s->r;
      }
      if ((s->flags & SET_DONE) && core_beats_best(e, j)) pr = true;
    }
    if (e->unit == w->unit) same += v;
    else other += v;
    if (pr) m.prs++;
    if (e->flags & EX_PHONE_ONLY) m.cut_entries++;
    m.cut_sets += e->more_sets;
  }
  m.cut_entries += w->more_entries;
  m.volume = same + convert_volume(other, w->unit);
  m.duration_s = w->start && end > w->start ? end - w->start : 0;
  if (ss && ss->hr_n) {
    m.hr_avg = (uint8_t)((2 * (uint64_t)ss->hr_sum + ss->hr_n) / (2 * (uint64_t)ss->hr_n));
    m.hr_max = ss->hr_max;
  }
  return m;
}

void core_hr_add(CoreHr *h, int bpm) {
  if (bpm <= 30 || bpm >= 240 || h->n == UINT16_MAX) return;
  h->sum += (uint32_t)bpm;
  h->n++;
  if (bpm > h->max) h->max = (uint16_t)bpm;
}

bool core_hr_result(const CoreHr *h, int *avg, int *max) {
  if (!h->n) return false;
  *avg = (int)((2 * (uint64_t)h->sum + h->n) / (2 * (uint64_t)h->n));
  *max = h->max;
  return true;
}

// --- The plan decoder (Task 4) ------------------------------------------------------------------
//
// Reads the bytes src/pkjs/plan.js makes; the layout is written out at the top of that file. Every
// read is bounds-checked; one bad value fails the whole plan, which is then not used at all.
//
// PEBBLE: the decoder is run twice, once to check and once to fill, so a bad plan never leaves a
// half-written CorePlan behind; checking needs no memory of its own (a NULL target is skipped).

typedef struct {
  const uint8_t *b;
  size_t len, pos;
  bool ok;
} Rd;

static const uint8_t *rd_take(Rd *r, size_t n) {
  if (!r->ok || r->len - r->pos < n) { r->ok = false; return NULL; }
  const uint8_t *p = r->b + r->pos;
  r->pos += n;
  return p;
}
static uint8_t rd_u8(Rd *r) { const uint8_t *p = rd_take(r, 1); return p ? p[0] : 0; }
static uint16_t rd_u16(Rd *r) { const uint8_t *p = rd_take(r, 2); return p ? (uint16_t)(p[0] | p[1] << 8) : 0; }
static uint32_t rd_u32(Rd *r) {
  const uint8_t *p = rd_take(r, 4);
  return p ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24 : 0;
}
static uint64_t rd_u64(Rd *r) { uint64_t lo = rd_u32(r); return lo | (uint64_t)rd_u32(r) << 32; }
static int16_t rd_i16(Rd *r) { return (int16_t)rd_u16(r); }
static int32_t rd_i32(Rd *r) { return (int32_t)rd_u32(r); }
// A string into a buffer of `cap` bytes; one that would not fit with its terminator fails the plan.
static void rd_str(Rd *r, char *dst, size_t cap) {
  uint8_t n = rd_u8(r);
  if (n >= cap) r->ok = false;
  const uint8_t *p = rd_take(r, n);
  if (dst && p) { memcpy(dst, p, n); dst[n] = 0; }
}
// A count up to `cap`.
static uint8_t rd_count(Rd *r, int cap) {
  uint8_t n = rd_u8(r);
  if (n > cap) r->ok = false;
  return r->ok ? n : 0;
}
// A value that must be one of 0..max.
static uint8_t rd_enum(Rd *r, uint8_t max) {
  uint8_t v = rd_u8(r);
  if (v > max) r->ok = false;
  return v;
}

#define PUT(dst, field, v) do { if (dst) (dst)->field = (v); else (void)(v); } while (0)

static void rd_set(Rd *r, CoreSet *s) {
  rd_str(r, s ? s->sid : NULL, CORE_SID_LEN);
  PUT(s, at, rd_u64(r));
  PUT(s, flags, rd_u8(r));
  PUT(s, has, rd_u8(r));
  PUT(s, w, rd_i32(r));
  PUT(s, wl, rd_i32(r));
  PUT(s, wr, rd_i32(r));
  PUT(s, r, rd_i16(r));
  PUT(s, rl, rd_i16(r));
  PUT(s, rr, rd_i16(r));
  PUT(s, sec, rd_i16(r));
}

static void rd_entry(Rd *r, CoreEntry *e) {
  rd_str(r, e ? e->ex_id : NULL, CORE_EXID_LEN);
  rd_str(r, e ? e->name : NULL, CORE_NAME_LEN);
  rd_str(r, e ? e->last : NULL, CORE_LAST_LEN);
  PUT(e, mode, rd_enum(r, MODE_CARDIO));
  PUT(e, flags, rd_u8(r));
  PUT(e, unit, rd_enum(r, UNIT_LB));
  PUT(e, group, (int8_t)rd_enum(r, CORE_MAX_ENTRIES));
  PUT(e, rest_s, rd_i16(r));
  PUT(e, step, rd_i32(r));
  PUT(e, best_w, rd_i32(r));
  PUT(e, best_r, rd_i16(r));
  PUT(e, best_sec, rd_i16(r));
  uint8_t n = rd_count(r, CORE_MAX_SETS);
  PUT(e, n_sets, n);
  PUT(e, more_sets, rd_u8(r));
  for (int i = 0; i < n && r->ok; i++) rd_set(r, e ? &e->sets[i] : NULL);
}

static void rd_workout(Rd *r, CoreWorkout *w) {
  rd_str(r, w ? w->id : NULL, CORE_WID_LEN);
  rd_str(r, w ? w->name : NULL, CORE_NAME_LEN);
  rd_str(r, w ? w->rids : NULL, CORE_RIDS_LEN);
  PUT(w, unit, rd_enum(r, UNIT_LB));
  PUT(w, flags, rd_u8(r));
  PUT(w, start, rd_u32(r));
  PUT(w, rest_state, rd_enum(r, REST_PAUSED));
  PUT(w, phone_rest_left_s, rd_u16(r));
  PUT(w, phone_rest_total_s, rd_u16(r));
  PUT(w, phone_rest_end_ms, rd_u64(r));
  PUT(w, rest_at_ms, rd_u64(r));
  uint8_t cur = rd_u8(r);
  PUT(w, rest_s, rd_i16(r));
  uint8_t n = rd_count(r, CORE_MAX_ENTRIES);
  if (n ? cur >= n : cur != 0) r->ok = false;
  PUT(w, cur, cur);
  PUT(w, n_entries, n);
  PUT(w, more_entries, rd_u8(r));
  for (int i = 0; i < n && r->ok; i++) rd_entry(r, w ? &w->entries[i] : NULL);
}

static uint32_t fnv_bytes(const uint8_t *b, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) {
    h ^= b[i];
    h *= 16777619u;
  }
  return h;
}

// One pass over the plan. `plan` gets everything, `tmpl` only the template; both NULL checks.
static bool plan_pass(const uint8_t *buf, size_t len, CorePlan *plan, CoreWorkout *tmpl) {
  if (!buf || len < 16 || buf[0] != 3) return false;
  const uint8_t *end = buf + len - 4;
  uint32_t sum = (uint32_t)end[0] | (uint32_t)end[1] << 8 | (uint32_t)end[2] << 16 | (uint32_t)end[3] << 24;
  if (fnv_bytes(buf, len - 4) != sum) return false;
  if (plan) memset(plan, 0, sizeof *plan);
  if (tmpl) memset(tmpl, 0, sizeof *tmpl);
  Rd rd = { buf, len - 4, 0, true };
  Rd *r = &rd;
  rd_u8(r);  // the version, checked above
  uint8_t flags = rd_u8(r);
  PUT(plan, flags, flags);
  PUT(plan, pair, rd_u32(r));
  PUT(plan, settings, rd_u8(r));
  PUT(plan, streak_weeks, rd_u8(r));
  if (flags & PLAN_HAS_WORKOUT) rd_workout(r, plan ? &plan->workout : NULL);
  if (flags & PLAN_HAS_TEMPLATE) rd_workout(r, plan ? &plan->template_ : tmpl);
  uint8_t n = rd_count(r, CORE_MAX_ROUTINES);
  PUT(plan, n_others, n);
  PUT(plan, more_others, rd_u8(r));
  for (int i = 0; i < n && r->ok; i++) {
    CoreRoutine *o = plan ? &plan->others[i] : NULL;
    rd_str(r, o ? o->name : NULL, CORE_NAME_LEN);
    rd_str(r, o ? o->folder : NULL, CORE_NAME_LEN);
    rd_str(r, o ? o->rids : NULL, CORE_RIDS_LEN);
    PUT(o, flags, rd_u8(r));
  }
  n = rd_count(r, CORE_MAX_ACKED);
  PUT(plan, n_acked, n);
  for (int i = 0; i < n && r->ok; i++) rd_str(r, plan ? plan->acked[i] : NULL, CORE_ID_LEN);
  n = rd_count(r, CORE_MAX_DISCARDED);
  PUT(plan, n_discarded, n);
  for (int i = 0; i < n && r->ok; i++) rd_str(r, plan ? plan->discarded[i] : NULL, CORE_WID_LEN);
  if (tmpl && !(flags & PLAN_HAS_TEMPLATE)) return false;
  return r->ok && r->pos == r->len;
}

bool core_plan_decode(const uint8_t *buf, size_t len, CorePlan *out) {
  if (!plan_pass(buf, len, NULL, NULL)) return false;
  return out ? plan_pass(buf, len, out, NULL) : true;
}

bool core_plan_decode_template(const uint8_t *buf, size_t len, CoreWorkout *out) {
  // checked whole first (buf[1] is the flags then), so `out` is only written when it will hold
  if (!plan_pass(buf, len, NULL, NULL) || !(buf[1] & PLAN_HAS_TEMPLATE)) return false;
  return plan_pass(buf, len, NULL, out);
}

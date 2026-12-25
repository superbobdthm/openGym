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

// A row's key by its place: "<ex_id>#<ei>#<si>".
static uint32_t place_key(const char *ex_id, int ei, int si) {
  char buf[CORE_EXID_LEN + 16];
  snprintf(buf, sizeof buf, "%s#%d#%d", ex_id, ei, si);
  return core_fnv(buf);
}

uint32_t core_place_key(const char *ex_id, int ei, int si) { return place_key(ex_id, ei, si); }

uint32_t core_row_key(const CoreWorkout *w, int ei, int si) {
  const CoreEntry *e = &w->entries[ei];
  const CoreSet *s = &e->sets[si];
  if (s->sid[0]) return core_fnv(s->sid);
  return place_key(e->ex_id, ei, si);
}

uint32_t core_event_row_key(const CoreEvent *ev) {
  return ev->sid[0] ? core_fnv(ev->sid) : place_key(ev->ex_id, ev->ei, ev->si);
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

int core_partner(const CoreWorkout *w, int ei) {
  if (ei < 0 || ei >= w->n_entries || !w->entries[ei].group) return -1;
  int g = w->entries[ei].group, lo = ei, hi = ei;
  while (lo > 0 && w->entries[lo - 1].group == g) lo--;
  while (hi + 1 < w->n_entries && w->entries[hi + 1].group == g) hi++;
  if (hi == lo) return -1;
  return ei < hi ? ei + 1 : lo;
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
    // the phone keeps no seconds per side: a timed side's hold stays on the row (review T8 R10)
    if (has & HAS_SEC) s->sec = (int16_t)sec;
    // done only when both sides are: a phone row marked done with a side open is not
    if ((s->flags & SET_L_DONE) && (s->flags & SET_R_DONE)) s->flags |= SET_DONE;
    else s->flags &= (uint8_t)~SET_DONE;
    s->r = (int32_t)s->rl + s->rr;
    s->w = s->wl > s->wr ? s->wl : s->wr;
    s->has |= has & (HAS_W | HAS_R);
    if (at_ms > s->at) s->at = at_ms;
    return;
  }
  s->flags |= SET_DONE;
  if (has & HAS_W) s->w = wt;
  if (has & HAS_R) s->r = r;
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
  // only values the phone half passes on (events.js): an event it refused would hold up the outbox
  if (ev->has & HAS_W) ev->w = wt < 0 ? 0 : wt;
  if (ev->has & HAS_R) ev->r = (int16_t)(r < 0 ? 0 : r > INT16_MAX ? INT16_MAX : r);
  if (ev->has & HAS_SEC) ev->sec = (int16_t)(sec < 0 ? 0 : sec > INT16_MAX ? INT16_MAX : sec);
  if (hr_avg > 0 && hr_max > 0) {
    ev->has |= HAS_HR;
    ev->hr_avg = (uint8_t)(hr_avg > 255 ? 255 : hr_avg);
    ev->hr_max = (uint8_t)(hr_max > 255 ? 255 : hr_max);
  }
  ev->at = at;
  ev->ms = ms > 999 ? 999 : ms;  // the wire's MS is 0..999
}

void core_make_start_event(CoreEvent *ev, const char *wid, const char *rids, uint32_t at, uint16_t ms) {
  memset(ev, 0, sizeof *ev);
  ev->type = EV_START;
  copy_str(ev->wid, sizeof ev->wid, wid);
  copy_str(ev->rids, sizeof ev->rids, rids);
  ev->at = at;
  ev->ms = ms > 999 ? 999 : ms;  // the wire's MS is 0..999
}

void core_make_end_event(CoreEvent *ev, int type, const char *wid, uint32_t at, uint16_t ms) {
  memset(ev, 0, sizeof *ev);
  ev->type = (uint8_t)type;
  copy_str(ev->wid, sizeof ev->wid, wid);
  ev->at = at;
  ev->ms = ms > 999 ? 999 : ms;  // the wire's MS is 0..999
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

// --- What the phone half takes (Task 10c): events.toJson's rules (events.js), for the fields
// link.c's write_event sends of each type. Kept equal by test/fixtures/event-validity.json.

// The page's sid pattern (events.js SID_RE): letters, digits, _ and -, 1 to 40 of them.
static bool sid_ok(const char *s) {
  if (!s[0]) return true;  // none sent
  for (const char *c = s; *c; c++)
    if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-'))
      return false;
  return strlen(s) <= 40;
}

// The routine ids of a start: not empty, and no empty one between the commas.
static bool rids_ok(const char *s) {
  if (!s[0] || s[0] == ',') return false;
  for (const char *c = s; *c; c++)
    if (*c == ',' && (c[1] == ',' || c[1] == 0)) return false;
  return true;
}

bool core_event_json_ok(const CoreEvent *ev) {
  if (ev->type < EV_START || ev->type > EV_DISCARD || !ev->id[0] || !ev->wid[0] || ev->at < 1 || ev->ms > 999)
    return false;
  if (ev->type == EV_START) return rids_ok(ev->rids);
  if (ev->type != EV_SET_DONE) return true;
  if (!ev->ex_id[0] || ev->ei >= CORE_MAX_ENTRIES || ev->si >= CORE_MAX_SETS || ev->side > SIDE_R) return false;
  if (((ev->has & HAS_W) && ev->w < 0) || ((ev->has & HAS_R) && ev->r < 0) || ((ev->has & HAS_SEC) && ev->sec < 0))
    return false;
  if ((ev->has & HAS_SEC) && (ev->has & (HAS_W | HAS_R))) return false;  // a hold sends seconds only
  return sid_ok(ev->sid);
}

bool core_event_sendable(const CoreEvent *ev, const char *prefix) {
  if (!core_event_json_ok(ev)) return false;
  size_t n = strlen(prefix);
  if (strncmp(ev->id, prefix, n) != 0 || ev->id[n] != '-' || !ev->id[n + 1]) return false;
  for (const char *c = ev->id + n + 1; *c; c++)  // core_assign_id's base 36 digits
    if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z'))) return false;
  return true;
}

void core_start_from(CoreWorkout *dst, const CoreWorkout *tmpl, const char *wid, uint32_t at) {
  if (dst != tmpl) *dst = *tmpl;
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
  int64_t wv = w, sv = step;
  int64_t k = steps > 0 ? wv / sv : (wv + sv - 1) / sv;
  int64_t v = (k + (int64_t)steps) * sv;
  if (v < 0) return 0;
  return v > INT32_MAX ? INT32_MAX : (int32_t)v;
}

int core_step_reps(int r, int steps) {
  int64_t v = (int64_t)r + steps;
  return v < 0 ? 0 : v > 999 ? 999 : (int)v;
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

uint32_t core_done_marks(const CoreWorkout *w) {
  uint32_t h = 2166136261u;  // FNV-1a over each row's position and its done marks
  for (int i = 0; i < w->n_entries && i < CORE_MAX_ENTRIES; i++)
    for (int j = 0; j < w->entries[i].n_sets && j < CORE_MAX_SETS; j++) {
      uint8_t m = w->entries[i].sets[j].flags & (SET_DONE | SET_L_DONE | SET_R_DONE);
      if (!m) continue;
      uint8_t b[3] = { (uint8_t)i, (uint8_t)j, m };
      for (int k = 0; k < 3; k++) h = (h ^ b[k]) * 16777619u;
    }
  return h;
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

void core_hr_merge(CoreSession *ss, const CoreHr *h) {
  if (!h->n) return;
  // a set that does not fit is left out of the average whole, so it stays true (Task 11 review N);
  // 65,535 readings of at most 240 cannot overflow the sum
  if ((uint32_t)ss->hr_n + h->n <= UINT16_MAX && (uint64_t)ss->hr_sum + h->sum <= UINT32_MAX) {
    ss->hr_n = (uint16_t)(ss->hr_n + h->n);
    ss->hr_sum += h->sum;
  }
  if (h->max > ss->hr_max) ss->hr_max = (uint8_t)(h->max > 255 ? 255 : h->max);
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
  if (p && memchr(p, 0, n)) r->ok = false;  // a NUL inside would cut the string short: another id
  if (dst && p && r->ok) { memcpy(dst, p, n); dst[n] = 0; }
}
// A count up to `cap`.
static uint8_t rd_count(Rd *r, int cap) {
  uint8_t n = rd_u8(r);
  if (n > cap) r->ok = false;
  return r->ok ? n : 0;
}
// A set's flags: the phone's only (the SET_MINE marks are the overlay's, never in plan bytes).
static uint8_t rd_flags(Rd *r) {
  uint8_t v = rd_u8(r);
  if (v & (SET_MINE | SET_MINE_L | SET_MINE_R)) r->ok = false;
  return v;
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
  PUT(s, flags, rd_flags(r));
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
  PUT(e, more_sets, rd_u16(r));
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
  PUT(w, more_entries, rd_u16(r));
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
  if (!buf || len < 16 || buf[0] != 4) return false;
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
  PUT(plan, more_others, rd_u16(r));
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

// --- What the watch keeps (Task 5) ------------------------------------------------------------------

#define SESSION_LAYOUT 1
#define ROOM_SET (CORE_OUTBOX_MAX - 4)    // the last 4 slots are kept for Finish and Discard
#define ROOM_START (CORE_OUTBOX_MAX - 8)  // and a Start leaves room for the finish it will need
#define FREE_MIN 50                       // with fewer free slots, accepted events give way
#define N_FINISHED ((int)(sizeof ((CoreSession *)0)->finished / sizeof ((CoreSession *)0)->finished[0]))

_Static_assert(1 + sizeof(CoreSession) <= 256, "the session and its layout byte must fit one storage value");

typedef struct { uint32_t slot, len; } PlanPtr;
typedef struct { uint32_t len; char wid[CORE_WID_LEN]; } OwnPtr;

bool core_live_running(int live) { return live == LIVE_PHONE || live == LIVE_OWN; }

static uint64_t event_ms(const CoreEvent *e) { return (uint64_t)e->at * 1000u + e->ms; }
static bool ends(int type) { return type == EV_FINISH || type == EV_DISCARD; }

static bool plan_shows(const CorePlan *plan, const char *wid) {
  return plan && (plan->flags & PLAN_HAS_WORKOUT) && wid[0] && strcmp(plan->workout.id, wid) == 0;
}

static bool in_acked(const CorePlan *plan, const char *id) {
  if (!id[0]) return false;
  for (int i = 0; i < plan->n_acked; i++)
    if (strcmp(plan->acked[i], id) == 0) return true;
  return false;
}

// The row an event names: by its sid when it has one (the page's rowOf), else by its place when
// the exercise there is the same.
static bool event_row(const CoreWorkout *w, const CoreEvent *e, int *ei, int *si) {
  if (e->sid[0]) {
    for (int i = 0; i < w->n_entries; i++)
      for (int j = 0; j < w->entries[i].n_sets; j++)
        if (strcmp(w->entries[i].sets[j].sid, e->sid) == 0) { *ei = i; *si = j; return true; }
    return false;
  }
  if (e->ei >= w->n_entries || e->si >= w->entries[e->ei].n_sets) return false;
  if (strcmp(w->entries[e->ei].ex_id, e->ex_id) != 0) return false;
  *ei = e->ei;
  *si = e->si;
  return true;
}

// Whether an event fits the row: a side's edit needs a row done by sides (the overlay applies nothing
// else, so nothing else is evidence either).
static bool row_fits(const CoreSet *s, const CoreEvent *e) { return e->side == SIDE_NONE || (s->flags & SET_SIDES); }

// Whether the row already has the event's side done at the event's time or later: then that edit
// is the newer one and wins. A row done with no time counts as newer (Zepp's applySnapshot).
static bool row_has_it(const CoreSet *s, const CoreEvent *e) {
  uint8_t need = SET_DONE;
  if (e->side != SIDE_NONE && (s->flags & SET_SIDES)) need = e->side == SIDE_L ? SET_L_DONE : SET_R_DONE;
  return (s->flags & need) && (s->at == 0 || s->at >= event_ms(e));
}

// --- The outbox

static uint32_t slot_key(uint32_t pos) { return KEY_EVENTS + pos % CORE_OUTBOX_MAX; }


bool core_outbox_load(const CorePersist *p, CoreOutboxHeader *h) {
  CoreOutboxHeader t;
  memset(&t, 0, sizeof t);
  // PEBBLE: a read returns the bytes the value has; a header stored before the anchor is shorter
  int n = p->read(KEY_OUTBOX, &t, sizeof t);
  if (n != (int)sizeof t && n != (int)CORE_OUTBOX_HEADER_V1) return false;
  if (t.first > t.sent || t.sent > t.end || t.end - t.first > CORE_OUTBOX_MAX) return false;
  t.prefix[sizeof t.prefix - 1] = 0;
  *h = t;
  return true;
}

bool core_outbox_save(const CorePersist *p, const CoreOutboxHeader *h) { return p->write(KEY_OUTBOX, h, sizeof *h); }

// --- Blocked records (Task 10c) ---------------------------------------------------------------------

static CoreBlockRam *s_obs;  // the app's look at the watched slot this launch (NULL in most tests)
void core_block_observe(CoreBlockRam *ram) { s_obs = ram; }

// The record a skip leaves: all zero but confirmed. Recognised on the raw bytes, before read_event
// terminates the strings, so a near-tombstone with stray bytes past a string's end is not one.
static bool is_tombstone(const CoreEvent *raw) {
  static const CoreEvent tomb = { .confirmed = 1 };
  return memcmp(raw, &tomb, sizeof tomb) == 0;
}

static int read_record(const CorePersist *p, const CoreOutboxHeader *h, uint32_t pos, CoreEvent *ev) {
  int r;
  if (p->read(slot_key(pos), ev, sizeof *ev) != (int)sizeof *ev) r = REC_FAIL;
  else if (is_tombstone(ev)) r = REC_TOMB;
  else {
    ev->id[sizeof ev->id - 1] = ev->wid[sizeof ev->wid - 1] = ev->ex_id[sizeof ev->ex_id - 1] = 0;
    ev->sid[sizeof ev->sid - 1] = ev->rids[sizeof ev->rids - 1] = 0;
    r = core_event_sendable(ev, h->prefix) ? REC_OK : REC_INVALID;
  }
  if (r != REC_FAIL && s_obs && s_obs->pos == pos) s_obs->ok = true;  // it read: the watch has no case
  return r;
}
static bool read_ok(const CorePersist *p, const CoreOutboxHeader *h, uint32_t pos, CoreEvent *ev) {
  return read_record(p, h, pos, ev) == REC_OK;
}

int core_outbox_record(const CorePersist *p, const CoreOutboxHeader *h, uint32_t pos, CoreEvent *ev) {
  return read_record(p, h, pos, ev);
}

bool core_outbox_read(const CorePersist *p, const CoreOutboxHeader *h, uint32_t pos, CoreEvent *ev) {
  return pos >= h->first && pos < h->end && read_ok(p, h, pos, ev);  // valid only, also when sent (10c R1)
}

// A Start nothing has confirmed and no finish or discard followed: the watch's own open workout,
// kept until the phone has it.
static bool open_start(const CorePersist *p, const CoreOutboxHeader *h, uint32_t pos, const CoreEvent *ev) {
  if (ev->type != EV_START || ev->confirmed) return false;
  CoreEvent e;
  for (uint32_t q = pos + 1; q < h->end; q++)
    if (read_ok(p, h, q, &e) && ends(e.type) && strcmp(e.wid, ev->wid) == 0) return false;
  return true;
}

int core_outbox_append(const CorePersist *p, CoreOutboxHeader *h, CoreEvent *ev) {
  CoreEvent e;
  uint32_t first = h->first;
  // confirmed events and tombstones go first; under pressure anything but a valid open Start (10c R5)
  for (int r; first < h->sent && ((r = read_record(p, h, first, &e)) == REC_TOMB || (r == REC_OK && e.confirmed));)
    first++;
  while (first < h->sent && CORE_OUTBOX_MAX - (h->end - first) < FREE_MIN) {
    if (read_ok(p, h, first, &e) && open_start(p, h, first, &e)) break;
    first++;
  }
  uint32_t room = ev->type == EV_SET_DONE ? ROOM_SET : ev->type == EV_START ? ROOM_START : CORE_OUTBOX_MAX;
  if (h->end + 1 - first > room) return OB_FULL;
  CoreOutboxHeader nh = *h;
  nh.first = first;
  // When the stored header spans every slot, the new event's slot still holds the oldest event it
  // names: the header that lets go of it is written first.
  if (h->end - h->first == CORE_OUTBOX_MAX) {
    CoreOutboxHeader one = *h;
    one.first = h->first + 1;  // the one slot it needs (first > h->first here); the rest with the event
    if (!core_outbox_save(p, &one)) return OB_FAIL;
    h->first = one.first;  // memory follows what is stored
  }
  core_assign_id(&nh, ev);
  if (ev->type == EV_SET_DONE) {  // the anchor goes with the event, in the header write below (R11)
    nh.last_wid = core_fnv(ev->wid);
    nh.last_key = core_event_row_key(ev);
    nh.last_seq = nh.seq;
  }
  ev->confirmed = 0;
  if (!p->write(slot_key(nh.end), ev, sizeof *ev)) return OB_FAIL;
  nh.end++;
  if (!core_outbox_save(p, &nh)) return OB_FAIL;
  *h = nh;
  return OB_OK;
}

bool core_outbox_settle(const CorePersist *p, CoreOutboxHeader *h, int n) {
  if (n <= 0) return true;
  CoreOutboxHeader nh = *h;
  uint32_t k = (uint32_t)n < h->end - h->sent ? (uint32_t)n : h->end - h->sent;
  nh.sent += k;
  if (!core_outbox_save(p, &nh)) return false;
  *h = nh;
  return true;
}

static uint32_t COUNTED[CORE_OUTBOX_MAX];  // rows counted so far (static: the watch's stack is small)

void core_outbox_counts(const CorePersist *p, const CoreOutboxHeader *h, int *unsent_sets, int *unsent_other, int *accepted) {
  int sets = 0, other = 0, acc = 0;
  CoreEvent e;
  for (uint32_t pos = h->first; pos < h->end; pos++) {
    if (!read_ok(p, h, pos, &e)) continue;
    if (pos < h->sent) {
      if (!e.confirmed) acc++;
      continue;
    }
    if (e.type != EV_SET_DONE) {
      other++;
      continue;
    }
    // a row once: its two sides, and its events from before and after the phone gave it an id
    char buf[CORE_WID_LEN + 16];
    snprintf(buf, sizeof buf, "%s#%d#%d", e.wid, e.ei, e.si);
    uint32_t k = core_fnv(buf);
    bool seen = false;
    for (int i = 0; i < sets && !seen; i++) seen = COUNTED[i] == k;
    if (!seen) COUNTED[sets++] = k;
  }
  *unsent_sets = sets;
  *unsent_other = other;
  *accepted = acc;
}

bool core_own_running(const CorePersist *p, const CoreOutboxHeader *h, const CorePlan *plan, const CoreSession *ss, char *out) {
  out[0] = 0;
  CoreEvent e;
  for (uint32_t pos = h->first; pos < h->end; pos++) {
    if (!read_ok(p, h, pos, &e) || e.confirmed) continue;
    // A Start the phone runs was adopted by the confirm before this (so the plan as the overlay left
    // it, with the own workout in the phone's place, gives the same answer as the phone's own plan).
    if (e.type == EV_START && ss->adopted != core_fnv(e.wid) && !core_is_ended(ss, plan, e.wid))
      copy_str(out, CORE_WID_LEN, e.wid);
    else if (ends(e.type) && strcmp(e.wid, out) == 0)
      out[0] = 0;
  }
  return out[0] != 0;
}

static bool mark_confirmed(const CorePersist *p, uint32_t pos, CoreEvent *e) {
  e->confirmed = 1;
  return p->write(slot_key(pos), e, sizeof *e);
}

bool core_note_ends(CoreSession *ss, const CorePersist *p, const CoreOutboxHeader *h) {
  bool changed = false;
  CoreEvent e;
  for (uint32_t pos = h->first; pos < h->end; pos++) {
    if (!read_ok(p, h, pos, &e) || !ends(e.type) || core_is_ended(ss, NULL, e.wid)) continue;
    core_mark_finished(ss, e.wid);
    changed = true;
  }
  return changed;
}

// The session as storage holds it: saved unless storage already has exactly this. False when that
// save fails.
static bool session_stored(const CorePersist *p, const CoreSession *ss) {
  static CoreSession stored;
  if (core_session_load(p, &stored) && memcmp(&stored, ss, sizeof stored) == 0) return true;
  return core_session_save(p, ss);
}

// The anchor (R11) moves to the phone's set id with the selection (core_adopt_keys), or a relaunch
// could not find the last set logged once the rows have ids. False when its write failed: nothing may
// be let go of then (the events are what the anchor stands in for), and the next confirm moves it.
static bool adopt_anchor(const CorePersist *p, CoreOutboxHeader *h, const CoreWorkout *w) {
  if (!h->last_key || h->last_wid != core_fnv(w->id)) return true;
  for (int ei = 0; ei < w->n_entries; ei++)
    for (int si = 0; si < w->entries[ei].n_sets; si++) {
      const CoreSet *s = &w->entries[ei].sets[si];
      if (!s->sid[0] || place_key(w->entries[ei].ex_id, ei, si) != h->last_key) continue;
      CoreOutboxHeader nh = *h;
      nh.last_key = core_fnv(s->sid);
      if (!core_outbox_save(p, &nh)) return false;
      *h = nh;
      return true;
    }
  return true;
}

int core_outbox_confirm(const CorePersist *p, CoreOutboxHeader *h, const CorePlan *plan, CoreSession *ss) {
  if (!plan || plan->pair != h->pair) return 0;  // another account's plan says nothing about these
  // What must outlive the events: the workouts they ended, a Start the phone discarded (ended for good,
  // before the discard leaves the phone's list), and a Start the phone now runs (its skips and
  // selection moved to the phone's set ids). In storage before any event is let go of, with whatever
  // else memory has that an earlier save lost.
  static CoreSession before;  // memory goes back to it if the save fails, so a retry saves again
  before = *ss;
  core_note_ends(ss, p, h);
  CoreEvent e;
  for (uint32_t pos = h->first; pos < h->end; pos++) {
    if (!read_ok(p, h, pos, &e) || e.type != EV_START) continue;
    if (core_is_ended(NULL, plan, e.wid)) core_mark_finished(ss, e.wid);
    else if (plan_shows(plan, e.wid)) ss->adopted = core_fnv(e.wid);
  }
  bool adopt = (plan->flags & PLAN_HAS_WORKOUT) && ss->adopted == core_fnv(plan->workout.id) && ss->wid_hash == ss->adopted;
  if (adopt) core_adopt_keys(ss, &plan->workout);
  if (!session_stored(p, ss)) {
    *ss = before;
    return -1;
  }
  if (adopt && !adopt_anchor(p, h, &plan->workout)) return -1;

  int marked = 0;
  bool ok = true;
  // What the phone shows: an acked id (sent or not: its ACK may have been lost), a Start of the
  // workout it runs; for an accepted set, also its row done there at its time or later.
  for (uint32_t pos = h->first; ok && pos < h->end; pos++) {
    if (!read_ok(p, h, pos, &e) || e.confirmed) continue;
    bool shown = in_acked(plan, e.id) || (e.type == EV_START && plan_shows(plan, e.wid));
    if (!shown && pos < h->sent && e.type == EV_SET_DONE && plan_shows(plan, e.wid)) {
      int ei, si;
      shown = event_row(&plan->workout, &e, &ei, &si) && row_fits(&plan->workout.entries[ei].sets[si], &e) &&
              row_has_it(&plan->workout.entries[ei].sets[si], &e);
    }
    if (shown) {
      ok = mark_confirmed(p, pos, &e);
      marked += ok;
    }
  }
  // What the server has and belongs to no running workout, neither the phone's nor the watch's own.
  char own[CORE_WID_LEN];
  core_own_running(p, h, plan, ss, own);
  for (uint32_t pos = h->first; ok && pos < h->sent; pos++) {
    if (!read_ok(p, h, pos, &e) || e.confirmed) continue;
    if (plan_shows(plan, e.wid) || strcmp(e.wid, own) == 0) continue;
    ok = mark_confirmed(p, pos, &e);
    marked += ok;
  }
  uint32_t first = h->first;
  for (int r; first < h->sent && ((r = read_record(p, h, first, &e)) == REC_TOMB || (r == REC_OK && e.confirmed));)
    first++;
  if (first != h->first) {
    CoreOutboxHeader nh = *h;
    nh.first = first;
    if (core_outbox_save(p, &nh)) *h = nh;  // else the next confirm lets them go: nothing is lost
  }
  return ok ? marked : -1;
}

// --- The session

bool core_session_save(const CorePersist *p, const CoreSession *ss) {
  uint8_t buf[1 + sizeof(CoreSession)];
  buf[0] = SESSION_LAYOUT;
  memcpy(buf + 1, ss, sizeof *ss);
  return p->write(KEY_SESSION, buf, sizeof buf);
}

bool core_session_load(const CorePersist *p, CoreSession *ss) {
  uint8_t buf[1 + sizeof(CoreSession)];
  memset(buf, 0, sizeof buf);
  // PEBBLE: a read returns the bytes the value has; a session saved before sel_seq is shorter (R11)
  int n = p->read(KEY_SESSION, buf, sizeof buf);
  if ((n != (int)sizeof buf && n != 1 + (int)CORE_SESSION_V2 && n != 1 + (int)CORE_SESSION_V1) || buf[0] != SESSION_LAYOUT)
    return false;
  memcpy(ss, buf + 1, sizeof *ss);
  if (ss->n_skips > CORE_MAX_SKIPS) ss->n_skips = CORE_MAX_SKIPS;
  if (ss->finished_next >= N_FINISHED) ss->finished_next = 0;
  ss->prompt = 0;  // the pairing question is gone (Task 10b): a session an older build saved with it open
  if (n != (int)sizeof buf) {  // an older size: no watched slot, nothing skipped (10c)
    ss->blk_pos = ss->blk_since = ss->blk_launch = ss->launches = 0;
    ss->skipped_n = 0;  // skip_gen: past an older size, zero (the buffer above)
  }
  return true;
}

void core_session_for(CoreSession *ss, const char *live_wid) {
  uint32_t k = live_wid && live_wid[0] ? core_fnv(live_wid) : 0;
  if (ss->wid_hash == k) return;
  CoreSession keep = *ss;
  memset(ss, 0, sizeof *ss);
  ss->wid_hash = k;
  ss->adopted = keep.adopted;
  ss->batch = keep.batch;
  ss->pair = keep.pair;
  ss->blk_pos = keep.blk_pos;  // the watched slot, the launch count and the note outlive a workout (10c)
  ss->blk_since = keep.blk_since;
  ss->blk_launch = keep.blk_launch;
  ss->launches = keep.launches;
  ss->skipped_n = keep.skipped_n;
  ss->skip_gen = keep.skip_gen;
  ss->rest_gen = keep.rest_gen;
  ss->wakeup_id = keep.wakeup_id;  // the app cancels the old rest's wakeup with it
  memcpy(ss->finished, keep.finished, sizeof ss->finished);
  ss->finished_next = keep.finished_next;
}

void core_mark_finished(CoreSession *ss, const char *wid) {
  if (!wid || !wid[0]) return;
  uint32_t k = core_fnv(wid);
  for (int i = 0; i < N_FINISHED; i++)
    if (ss->finished[i] == k) return;
  ss->finished[ss->finished_next % N_FINISHED] = k;
  ss->finished_next = (uint8_t)((ss->finished_next + 1) % N_FINISHED);
}

bool core_is_ended(const CoreSession *ss, const CorePlan *plan, const char *wid) {
  if (!wid || !wid[0]) return false;
  if (ss) {
    uint32_t k = core_fnv(wid);
    for (int i = 0; i < N_FINISHED; i++)
      if (ss->finished[i] == k) return true;
  }
  if (plan)
    for (int i = 0; i < plan->n_discarded; i++)
      if (strcmp(plan->discarded[i], wid) == 0) return true;
  return false;
}

bool core_adopt_keys(CoreSession *ss, const CoreWorkout *w) {
  bool moved = false;
  for (int ei = 0; ei < w->n_entries; ei++) {
    const CoreEntry *e = &w->entries[ei];
    for (int si = 0; si < e->n_sets; si++) {
      if (!e->sets[si].sid[0]) continue;
      // the place key carries the exercise id: a key moves only where the same exercise is
      uint32_t place = place_key(e->ex_id, ei, si), id = core_fnv(e->sets[si].sid);
      for (int i = 0; i < ss->n_skips; i++)
        if (ss->skips[i] == place) { ss->skips[i] = id; moved = true; }
      if (ss->sel_row == place) { ss->sel_row = id; moved = true; }
    }
  }
  return moved;
}

// --- Plan storage

static uint32_t plan_slot(uint32_t slot) { return slot ? KEY_SLOT_B : KEY_SLOT_A; }
static bool fits_slot(size_t len) { return len > 0 && len <= (size_t)CORE_SLOT_VALUES * 256; }

// `bytes` into the values from `key` on, leaving each value that already holds the same bytes.
static bool write_values(const CorePersist *p, uint32_t key, const uint8_t *bytes, size_t len) {
  uint8_t old[256];
  for (size_t off = 0; off < len; off += 256, key++) {
    size_t n = len - off < 256 ? len - off : 256;
    if (p->read(key, old, sizeof old) == (int)n && memcmp(old, bytes + off, n) == 0) continue;
    if (!p->write(key, bytes + off, n)) return false;
  }
  return true;
}

// 1 when every value read whole; 0 when one read short (a damaged record); -1 when one did not read.
static int read_values(const CorePersist *p, uint32_t key, uint8_t *buf, size_t len) {
  for (size_t off = 0; off < len; off += 256, key++) {
    size_t n = len - off < 256 ? len - off : 256;
    int r = p->read(key, buf + off, n);
    if (r != (int)n) return r < 0 ? -1 : 0;
  }
  return 1;
}

static bool read_plan_ptr(const CorePersist *p, PlanPtr *ptr) {
  return p->read(KEY_PLAN_PTR, ptr, sizeof *ptr) == (int)sizeof *ptr && ptr->slot <= 1 && fits_slot(ptr->len);
}

// The top bit of the stored length: the template was a pick when a Start claimed it (Task 7 review
// R3). A template is at most CORE_PLAN_MAX bytes, so the bit was always 0 before; such a pointer reads
// as not from a pick.
#define OWN_FROM_PICK 0x80000000u

static bool read_own_ptr_from(const CorePersist *p, OwnPtr *op, bool *from_pick) {
  if (p->read(KEY_OWN_PTR, op, sizeof *op) != (int)sizeof *op) return false;
  op->wid[sizeof op->wid - 1] = 0;
  if (from_pick) *from_pick = (op->len & OWN_FROM_PICK) != 0;
  op->len &= ~OWN_FROM_PICK;
  return fits_slot(op->len);
}
static bool read_own_ptr(const CorePersist *p, OwnPtr *op) { return read_own_ptr_from(p, op, NULL); }

static bool write_own_ptr(const CorePersist *p, uint32_t len, const char *wid) {
  OwnPtr op;
  memset(&op, 0, sizeof op);
  op.len = len;
  copy_str(op.wid, sizeof op.wid, wid);
  return p->write(KEY_OWN_PTR, &op, sizeof op);
}

// The workout id a Start would be given now ("watch-" and the outbox's next event id).
static void next_start_wid(const CoreOutboxHeader *h, char *wid, size_t n) {
  CoreOutboxHeader t = *h;
  CoreEvent ev;
  core_assign_id(&t, &ev);
  snprintf(wid, n, "watch-%s", ev.id);
}

// A pick that a Start claimed, where the Start never got into the outbox (a failed write, or the
// watch closed between the two): its wid is still the one the next Start would be given.
static bool claim_unstarted(const CoreOutboxHeader *h, const OwnPtr *op, bool from_pick) {
  char next[CORE_WID_LEN];
  if (!op->wid[0] || !from_pick) return false;
  next_start_wid(h, next, sizeof next);
  return strcmp(op->wid, next) == 0;
}

// The pairing a template's bytes were made for (plan bytes 2..5, little-endian).
static uint32_t bytes_pair(const uint8_t *b) {
  return (uint32_t)b[2] | (uint32_t)b[3] << 8 | (uint32_t)b[4] << 16 | (uint32_t)b[5] << 24;
}

// A pick is the pairing's it was made for: under any other it is not shown, claimed or restored
// (Task 7 fixes review R1). A Start's template (a committed Start) is not bound: the overlay decides.
bool core_own_pick(const CorePersist *p, const CoreOutboxHeader *h, char *wid) {
  OwnPtr op;
  bool from_pick;
  uint8_t head[6];
  if (!read_own_ptr_from(p, &op, &from_pick)) return false;
  if (op.wid[0] && !claim_unstarted(h, &op, from_pick)) return false;
  if (op.len < sizeof head || p->read(KEY_OWN, head, sizeof head) != (int)sizeof head) return false;
  if (!h->pair || bytes_pair(head) != h->pair) return false;
  copy_str(wid, CORE_WID_LEN, op.wid);
  return true;
}

int core_own_info(const CorePersist *p, char *wid, uint32_t *len) {
  OwnPtr op;
  int r = p->read(KEY_OWN_PTR, &op, sizeof op);  // once: a second read could fail where this worked
  if (r < 0) return -1;
  if (r != (int)sizeof op) return 0;
  op.wid[sizeof op.wid - 1] = 0;
  op.len &= ~OWN_FROM_PICK;
  if (!fits_slot(op.len)) return 0;
  copy_str(wid, CORE_WID_LEN, op.wid);
  *len = op.len;
  return 1;
}

bool core_own_unclaim_unstarted(const CorePersist *p, const CoreOutboxHeader *h) {
  OwnPtr op;
  int r = p->read(KEY_OWN_PTR, &op, sizeof op);  // once; a failed read is not "nothing to do"
  if (r < 0) return false;                       // (the caller tells absent from unreadable)
  if (r != (int)sizeof op) return true;
  op.wid[sizeof op.wid - 1] = 0;
  bool from_pick = (op.len & OWN_FROM_PICK) != 0;
  op.len &= ~OWN_FROM_PICK;
  if (!fits_slot(op.len) || !claim_unstarted(h, &op, from_pick)) return true;
  return write_own_ptr(p, op.len, "");
}

// The stored plan's length, by the rules core_reconcile reads the pointer by (Task 10a): -1 when the
// pointer key exists (`stored`, persist_exists: the SDK reads an absent key and an unreadable one the
// same) but did not read; 0 for no pointer or a malformed one (size, slot, length 0 or over
// CORE_PLAN_MAX); 1 with the length. reconcile() asks for exactly that much, not CORE_PLAN_MAX.
int core_plan_len(const CorePersist *p, bool stored, uint32_t *len) {
  PlanPtr ptr;
  int r = p->read(KEY_PLAN_PTR, &ptr, sizeof ptr);
  if (r < 0) return stored ? -1 : 0;
  if (r != (int)sizeof ptr || ptr.slot > 1 || ptr.len == 0 || ptr.len > CORE_PLAN_MAX) return 0;
  *len = ptr.len;
  return 1;
}

// `stored`: the pointer key exists. One that exists but does not read writes nothing: the slot this
// would pick may be the one in use (Task 10a, Codex brief R3). An absent one: slot A, as before.
bool core_plan_store(const CorePersist *p, const uint8_t *bytes, size_t len, bool stored) {
  if (!fits_slot(len)) return false;
  PlanPtr cur;
  int r = p->read(KEY_PLAN_PTR, &cur, sizeof cur);
  if (r < 0 && stored) return false;
  uint32_t slot = r == (int)sizeof cur && cur.slot == 0 && fits_slot(cur.len) ? 1 : 0;
  if (!write_values(p, plan_slot(slot), bytes, len)) return false;
  PlanPtr ptr = { slot, (uint32_t)len };
  return p->write(KEY_PLAN_PTR, &ptr, sizeof ptr);
}

size_t core_plan_load(const CorePersist *p, uint8_t *buf, size_t max) {
  PlanPtr ptr;
  if (!read_plan_ptr(p, &ptr) || ptr.len > max) return 0;
  return read_values(p, plan_slot(ptr.slot), buf, ptr.len) > 0 ? ptr.len : 0;
}

bool core_own_store(const CorePersist *p, const uint8_t *bytes, size_t len, const char *wid) {
  if (!fits_slot(len) || !p->remove(KEY_OWN_PTR)) return false;
  return write_values(p, KEY_OWN, bytes, len) && write_own_ptr(p, (uint32_t)len, wid);
}

bool core_own_copy_active(const CorePersist *p, const char *wid) {
  PlanPtr ptr;
  if (!read_plan_ptr(p, &ptr) || !p->remove(KEY_OWN_PTR)) return false;
  uint8_t buf[256];
  uint32_t i = 0;
  for (size_t off = 0; off < ptr.len; off += 256, i++) {
    size_t n = ptr.len - off < 256 ? ptr.len - off : 256;
    if (p->read(plan_slot(ptr.slot) + i, buf, n) != (int)n) return false;
    if (!write_values(p, KEY_OWN + i, buf, n)) return false;
  }
  return write_own_ptr(p, ptr.len, wid);
}

bool core_own_claim(const CorePersist *p, const char *wid) {
  OwnPtr op;
  if (!read_own_ptr(p, &op)) return false;
  if (strcmp(op.wid, wid) == 0) return true;
  if (op.wid[0]) return false;
  return write_own_ptr(p, op.len | OWN_FROM_PICK, wid);
}

size_t core_own_load(const CorePersist *p, const char *wid, uint8_t *buf, size_t max) {
  OwnPtr op;
  if (!read_own_ptr(p, &op) || strcmp(op.wid, wid) != 0 || op.len > max) return 0;
  return read_values(p, KEY_OWN, buf, op.len) > 0 ? op.len : 0;
}

// --- The live workout

int core_apply_event(CorePlan *plan, int live, const CoreEvent *ev, const CoreSession *ss,
                     CoreOwnTemplate own_template, void *ctx) {
  CoreWorkout *w = &plan->workout;
  bool on_live = core_live_running(live) && strcmp(w->id, ev->wid) == 0;
  switch (ev->type) {
    case EV_START:
      if (on_live || !ev->wid[0] || (ss && ss->adopted == core_fnv(ev->wid)) || core_is_ended(ss, plan, ev->wid)) return live;
      if (!own_template || !own_template(ev->wid, w, ctx)) return live;
      core_start_from(w, w, ev->wid, ev->at);
      plan->flags |= PLAN_HAS_WORKOUT;
      return LIVE_OWN;
    case EV_SET_DONE: {
      int ei, si;
      if (!on_live || !event_row(w, ev, &ei, &si)) return live;
      CoreSet *s = &w->entries[ei].sets[si];
      if (!row_fits(s, ev)) return live;
      // Only the watch's first edit of a place is weighed against the phone's: a later one follows the
      // watch's own (already applied) edit there, whatever the phone's stamp says.
      bool by_side = ev->side != SIDE_NONE && (s->flags & SET_SIDES);
      uint8_t mine = !by_side ? SET_MINE : ev->side == SIDE_L ? SET_MINE_L : SET_MINE_R;
      if (!(s->flags & mine) && row_has_it(s, ev)) return live;
      // On a per-side row the one stamp also stands for the other side's edit: while a side is done
      // it stays, so replaying one side never decides which edit of the other side wins.
      uint64_t at = s->at;
      bool keep_at = by_side && (s->flags & (SET_L_DONE | SET_R_DONE));
      core_tick(w, ei, si, ev->side, ev->w, ev->r, ev->sec, ev->has, event_ms(ev));
      if (keep_at) s->at = at;
      s->flags |= mine;
      return live;
    }
    case EV_FINISH:
    case EV_DISCARD:
      return on_live ? LIVE_OVER : live;
    default:
      return live;
  }
}

int core_overlay(CorePlan *plan, const CorePersist *p, const CoreOutboxHeader *h, const CoreSession *ss,
                 CoreOwnTemplate own_template, void *ctx) {
  int live = LIVE_NONE;
  if (plan->pair != h->pair) {  // the old account's plan: nothing of it is shown under this pairing
    uint32_t pair = plan->pair;
    memset(plan, 0, sizeof *plan);
    plan->pair = pair;
  }
  if ((plan->flags & PLAN_HAS_WORKOUT) && !core_is_ended(ss, plan, plan->workout.id)) {
    live = LIVE_PHONE;
  } else {
    memset(&plan->workout, 0, sizeof plan->workout);
    plan->flags &= (uint8_t)~PLAN_HAS_WORKOUT;
  }
  CoreEvent e;
  for (uint32_t pos = h->first; pos < h->end; pos++)
    if (read_ok(p, h, pos, &e) && !e.confirmed) live = core_apply_event(plan, live, &e, ss, own_template, ctx);
  return live;
}

int core_plan_transition(const char *old_wid, const CorePlan *plan, int live, const CoreSession *ss) {
  if (!old_wid || !old_wid[0]) return 0;
  bool same = strcmp(plan->workout.id, old_wid) == 0;
  if (same && core_live_running(live)) return 0;
  if ((same && live == LIVE_OVER) || core_is_ended(ss, NULL, old_wid)) return 2;
  return 1;
}

// --- Pairing

// A routine picked but not started is the old account's: once the new pairing is saved it is let go.
// Only tidying: the pick carries its pairing (core_own_pick), so if this fails, or a cut comes first,
// it is never shown under the new one; and until the new pairing is saved it stays the old one's
// (Task 7 fixes review R1). A Start's template (wid set) stays: the overlay decides.
static void drop_unclaimed_pick(const CorePersist *p, const CoreOutboxHeader *old) {
  OwnPtr op;
  bool from_pick;
  if (!read_own_ptr_from(p, &op, &from_pick)) return;
  if (op.wid[0] && !claim_unstarted(old, &op, from_pick)) return;
  p->remove(KEY_OWN_PTR);
}

// The last set logged (R11) is the old pairing's: under another it says nothing (review T10 R5).
static void drop_anchor(CoreOutboxHeader *h) { h->last_wid = h->last_key = h->last_seq = 0; }

// --- The watched slot (Task 10c; Doug 2026-12-24: invalid records skip at once, unreadable ones only
// after failing for CORE_BLOCK_WAIT_S across a restart and for CORE_BLOCK_LAUNCH_S in this launch with no
// good read; residual risk accepted, codex-brief-t10c split and round-3 ruling).

static void watch_clear(CoreSession *ss) {
  ss->blk_since = 0;
  ss->blk_pos = 0;
  ss->blk_launch = 0;
  if (s_obs) s_obs->pos = UINT32_MAX;
}

// A failed read of `pos`: watched when nothing is, or when it is lower than the watched slot (the
// lowest blocked one is watched, so alternating checks cannot restart the clock). True when the
// session changed (the caller saves it).
static bool block_seen(CoreSession *ss, uint32_t pos, uint32_t now) {
  bool changed = false;
  if (!ss->blk_since || pos < ss->blk_pos) {
    ss->blk_pos = pos;
    ss->blk_since = now ? now : 1;
    ss->blk_launch = ss->launches;
    if (s_obs) {
      s_obs->pos = pos;
      s_obs->first = 0;
      s_obs->ok = false;
    }
    changed = true;
  }
  if (s_obs && s_obs->pos == pos && !s_obs->first) s_obs->first = now ? now : 1;
  return changed;
}

static bool block_due(const CoreSession *ss, uint32_t pos, uint32_t now) {
  return ss->blk_since && ss->blk_pos == pos && now >= ss->blk_since + CORE_BLOCK_WAIT_S &&
         ss->blk_launch < ss->launches && s_obs && s_obs->pos == pos && !s_obs->ok && s_obs->first &&
         now >= s_obs->first + CORE_BLOCK_LAUNCH_S;
}

// The skip: the tombstone written over the record is the commit; then a front record's `sent` moves on
// (a failed header write leaves a tombstone at the front, drained by the next check).
static bool tomb_write(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, uint32_t pos) {
  static const CoreEvent tomb = { .confirmed = 1 };
  if (!p->write(slot_key(pos), &tomb, sizeof tomb)) return false;
  if (pos == h->sent) {
    CoreOutboxHeader nh = *h;
    nh.sent = pos + 1;
    if (core_outbox_save(p, &nh)) *h = nh;
  }
  if (ss->blk_since && ss->blk_pos == pos) watch_clear(ss);
  if (ss->skipped_n < 99) ss->skipped_n++;
  ss->skip_gen++;
  core_session_save(p, ss);  // the note's count (best effort: a failed save may not show it)
  return true;
}

bool core_block_settle(CoreSession *ss) {
  if (!ss->blk_since || !s_obs || s_obs->pos != ss->blk_pos || !s_obs->ok) return false;
  watch_clear(ss);
  return true;
}

int core_blocked_check(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, uint32_t now) {
  bool skipped = false, save = false;
  CoreEvent e;
  // the watched slot read this launch, or left the window: the watch ends
  if (core_block_settle(ss)) save = true;
  if (ss->blk_since && (ss->blk_pos < h->first || ss->blk_pos >= h->end)) {
    watch_clear(ss);
    save = true;
  }
  // the watched slot below `sent` (r3.1: looked at on every sync, so it cannot wait for ever)
  if (ss->blk_since && ss->blk_pos < h->sent) {
    uint32_t pos = ss->blk_pos;
    if (read_record(p, h, pos, &e) != REC_FAIL) {
      watch_clear(ss);
      save = true;
    } else {
      save = block_seen(ss, pos, now) || save;
      if (block_due(ss, pos, now) && tomb_write(p, h, ss, pos)) skipped = true, save = false;
    }
  }
  // the front: tombstones drained, then the record at `sent`
  uint32_t s = h->sent;
  while (s < h->end && read_record(p, h, s, &e) == REC_TOMB) s++;
  if (s != h->sent) {
    CoreOutboxHeader nh = *h;
    nh.sent = s;
    if (!core_outbox_save(p, &nh)) {
      if (save) core_session_save(p, ss);
      return (skipped ? BLK_SKIPPED : 0) | BLK_HOLD;
    }
    *h = nh;
  }
  bool stuck = false;  // a tombstone at the front whose header write failed: known, not read again (r2 R4)
  if (h->sent < h->end) {
    uint32_t front = h->sent;
    int r = read_record(p, h, front, &e);
    if (r == REC_INVALID) {
      if (tomb_write(p, h, ss, front)) skipped = true, save = false, stuck = h->sent == front;
    } else if (r == REC_FAIL) {
      save = block_seen(ss, front, now) || save;
      if (block_due(ss, front, now) && tomb_write(p, h, ss, front)) skipped = true, save = false, stuck = h->sent == front;
    }
  }
  if (save) core_session_save(p, ss);
  bool held = stuck || (h->sent < h->end && read_record(p, h, h->sent, &e) == REC_TOMB);  // its header write failed
  return (skipped ? BLK_SKIPPED : 0) | (held ? BLK_HOLD : 0);
}

// Another pairing: what the watch had not sent goes, and nothing the old pairing's server took is this
// one's to confirm (Doug 2026-12-24: "Always drop them"; the pairing question is gone). Before the
// header lets the events go, every Finish and Discard among them goes into the session's ended ring and
// the rest (the old pairing's) is cleared, and that session is saved: an end whose ring entry never got
// saved is not lost with its event (Task 10b brief R1, R2). An event that does not read refuses the
// re-pair, since it could be such an end. PAIR_FAIL: the header and events are as they were; the session
// may already hold the ends and the cleared rest, which are true either way.
int core_pair_heard(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, uint32_t pair) {
  return core_pair_heard_at(p, h, ss, pair, 0);
}

// An unreadable record refuses the re-pair (it could be an end whose ring entry is not saved) until it
// has persisted by the watch's rule; then it goes with the rest (10c R3). Tombstones and records that
// could never be sent hold nothing to keep.
int core_pair_heard_at(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, uint32_t pair, uint32_t now) {
  if (pair == h->pair) {
    ss->prompt = 0;
    return PAIR_SAME;
  }
  CoreEvent e;
  if (core_block_settle(ss)) core_session_save(p, ss);
  // One pass, each record read once (a second read could fail where the first worked: 10c code r2
  // R1). An unreadable record that has persisted gets its tombstone (the skip, so the next one can be
  // watched: 10c code R1); one that has not refuses the re-pair, watched for the next try. Every end
  // that read goes into `ns`'s ring; a tombstone's save may store some of them early, true either way.
  CoreSession ns = *ss;
  for (uint32_t pos = h->first; pos < h->end; pos++) {
    int r = read_record(p, h, pos, &e);
    if (r == REC_OK && ends(e.type) && !core_is_ended(&ns, NULL, e.wid)) core_mark_finished(&ns, e.wid);
    if (r != REC_FAIL) continue;
    if (block_due(&ns, pos, now)) {
      bool ok = tomb_write(p, h, &ns, pos);
      *ss = ns;
      if (!ok) return PAIR_FAIL;
      continue;
    }
    if (block_seen(&ns, pos, now)) core_session_save(p, &ns);
    *ss = ns;
    return PAIR_FAIL;
  }
  ns.blk_since = 0;  // nothing unreadable is left in the window, which goes with the re-pair
  core_rest_clear(&ns, 0);
  ns.prompt = 0;
  if (!core_session_save(p, &ns)) return PAIR_FAIL;
  *ss = ns;
  CoreOutboxHeader nh = *h;
  nh.sent = nh.end;
  nh.first = nh.sent;
  nh.pair = pair;
  drop_anchor(&nh);
  if (!core_outbox_save(p, &nh)) return PAIR_FAIL;
  drop_unclaimed_pick(p, h);
  *h = nh;
  return PAIR_ADOPTED;
}


// --- The exchange with the phone half (Task 6) ------------------------------------------------------

// The next exchange number, stored before anything is sent: after a relaunch an answer to an earlier
// exchange still carries an older number, and is never taken for the new one's.
static bool next_batch(CoreSession *ss, const CorePersist *p) {
  uint32_t was = ss->batch;
  ss->batch = was + 1 ? was + 1 : 1;  // 0 is JS's "unasked"
  if (core_session_save(p, ss)) return true;
  ss->batch = was;
  return false;
}

static void link_start(CoreLink *l, const CoreSession *ss, const CoreOutboxHeader *h, int kind, uint32_t now) {
  uint8_t *buf = l->buf;
  memset(l, 0, sizeof *l);
  l->buf = buf;
  l->batch = ss->batch;
  l->pair = h->pair;
  l->sent_from = h->sent;
  l->kind = (uint8_t)kind;
  l->deadline = now + CORE_LINK_SECONDS;
  l->active = true;
}

bool core_link_begin(CoreLink *l, CoreSession *ss, const CorePersist *p, const CoreOutboxHeader *h, uint32_t now) {
  if (!next_batch(ss, p)) return false;
  link_start(l, ss, h, XCH_SYNC, now);
  CoreEvent e;
  for (uint32_t pos = h->sent; pos < h->end && l->sent_n < CORE_BATCH_MAX; pos++) {
    if (!read_ok(p, h, pos, &e)) break;  // the rest wait behind a blocked record (core_blocked_check skips it)
    bool again = false;  // an id already in this batch: the phone half would count it once (10c R1)
    for (int k = 0; k < l->sent_n; k++) again = again || strcmp(l->sent_ids[k], e.id) == 0;
    if (again) break;
    copy_str(l->sent_ids[l->sent_n++], CORE_ID_LEN, e.id);
  }
  return true;
}

bool core_link_begin_pick(CoreLink *l, CoreSession *ss, const CorePersist *p, const CoreOutboxHeader *h, uint32_t now) {
  if (!next_batch(ss, p)) return false;
  link_start(l, ss, h, XCH_PICK, now);
  return true;
}

void core_link_cancel(CoreLink *l) { l->active = false; }

bool core_link_expired(const CoreLink *l, uint32_t now) { return l->active && now >= l->deadline; }

static int link_end(CoreLink *l, int bits) {
  l->active = false;
  return bits | LK_DONE;
}
static int link_fail(CoreLink *l, int bits) { return link_end(l, bits | LK_FAILED); }

static int link_part(CoreLink *l, const CoreMsg *m) {
  const uint16_t need = MSG_PART | MSG_PARTS | MSG_PLAN;
  if ((m->has & need) != need || !l->linked) return link_fail(l, 0);
  // one it has, sent again (its ack was lost): known even once the plan is taken and the buffer gone
  if (l->next > 0 && m->parts == l->parts && m->part >= 0 && m->part < l->next) return 0;
  if (!l->buf || (l->parts > 0 && l->next >= l->parts)) return link_fail(l, 0);  // complete: nothing more
  if (m->parts < 1 || m->parts > CORE_PARTS_MAX || m->part < 0 || m->part >= m->parts ||
      (l->next > 0 && m->parts != l->parts) || m->part != l->next)
    return link_fail(l, 0);
  if (!m->plan || m->plan_len == 0 || m->plan_len > CORE_PART_MAX || l->len + m->plan_len > CORE_PLAN_MAX)
    return link_fail(l, 0);
  memcpy(l->buf + l->len, m->plan, m->plan_len);
  l->len += m->plan_len;
  l->parts = (uint8_t)m->parts;
  l->next++;
  if (l->next < l->parts) return 0;
  return l->kind == XCH_PICK ? link_end(l, LK_PLAN_READY) : LK_PLAN_READY;  // a sync's ACK is still to come
}

int core_link_on_message(CoreLink *l, const CoreMsg *m) {
  if (!l->active || !(m->has & MSG_BATCH) || m->batch != l->batch) return 0;
  if (m->has & MSG_LINK) {
    if (l->linked) return 0;  // a status again: the first stands
    l->linked = true;
    l->link = (uint8_t)(m->link == LINK_OK || m->link == LINK_UNPAIRED ? m->link : LINK_AWAY);
    l->link_pair = (m->has & MSG_PAIR) ? m->pair : 0;
    if (l->link == LINK_AWAY) return link_fail(l, LK_STATUS);
    // unpaired, or paired to another account than these events': JS asked the server nothing
    if (l->link == LINK_UNPAIRED || l->link_pair != l->pair) return link_end(l, LK_STATUS);
    return LK_STATUS;
  }
  if (m->has & MSG_PART) return link_part(l, m);
  if (m->has & MSG_ACK) return l->kind == XCH_SYNC && m->ack ? LK_ACK : link_fail(l, 0);
  if (m->has & MSG_PICKED) return l->kind == XCH_PICK ? link_end(l, LK_PICK_MISSING) : link_fail(l, 0);
  return 0;
}

int core_link_plan_use(const CoreLink *l, const CoreOutboxHeader *h) {
  if (h->pair != l->pair) return USE_BAD;  // the watch heard another pairing meanwhile
  if (!l->buf || l->parts == 0 || l->next != l->parts || !core_plan_decode(l->buf, l->len, NULL)) return USE_BAD;
  const uint8_t *b = l->buf;
  uint32_t pair = (uint32_t)b[2] | (uint32_t)b[3] << 8 | (uint32_t)b[4] << 16 | (uint32_t)b[5] << 24;
  if (pair != l->pair) return USE_BAD;  // JS re-paired during the exchange: not these events' account
  uint8_t flags = b[1];
  if (l->kind == XCH_PICK)
    return (flags & PLAN_HAS_TEMPLATE) && !(flags & (PLAN_DEBUG | PLAN_NO_SNAPSHOT)) ? USE_TEMPLATE : USE_BAD;
  if (flags & PLAN_DEBUG) return USE_DEBUG;
  if (flags & PLAN_NO_SNAPSHOT) return USE_KEEP;
  return USE_INSTALL;
}

int core_link_settle(CoreLink *l, const CoreOutboxHeader *h, const char *csv) {
  bool ok = l->active && l->kind == XCH_SYNC && l->plan_ok && csv && l->pair == h->pair && l->sent_from == h->sent;
  l->active = false;
  if (!ok) return 0;
  int n = 0;
  const char *c = csv;
  while (n < l->sent_n && *c) {
    size_t k = strlen(l->sent_ids[n]);
    if (strncmp(c, l->sent_ids[n], k) != 0 || (c[k] != ',' && c[k] != 0)) break;
    c += k;
    if (*c == ',') c++;
    n++;
  }
  return n;
}

bool core_plan_install(const CorePersist *p, const uint8_t *bytes, size_t len, CorePlan *plan, bool stored) {
  // checked whole before anything is written: a plan that does not hold changes nothing
  if (!core_plan_decode(bytes, len, NULL) || !core_plan_store(p, bytes, len, stored)) return false;
  return core_plan_decode(bytes, len, plan);
}

int core_plan_show(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, CorePlan *plan, int *live,
                   const char *old_wid, CoreOwnTemplate own_template, void *ctx, bool *confirmed) {
  int c = core_outbox_confirm(p, h, plan, ss);  // against the phone's workout, before the overlay replaces it
  if (confirmed) *confirmed = c >= 0;
  *live = core_overlay(plan, p, h, ss, own_template, ctx);
  int tr = core_plan_transition(old_wid, plan, *live, ss);
  core_session_for(ss, *live != LIVE_NONE ? plan->workout.id : "");
  core_session_save(p, ss);
  return tr;
}

bool core_pick_take(const CorePersist *p, const CoreOutboxHeader *h, const CoreSession *ss, CorePlan *plan,
                    const uint8_t *bytes, size_t len) {
  char own[CORE_WID_LEN];
  if (core_own_running(p, h, plan, ss, own) || !core_plan_decode_template(bytes, len, NULL)) return false;
  if (len < 6 || bytes_pair(bytes) != h->pair) return false;  // made for another pairing
  if (!core_own_store(p, bytes, len, "") || !core_plan_decode_template(bytes, len, &plan->template_)) return false;
  plan->flags |= PLAN_HAS_TEMPLATE;  // a pick on a day with no routine can be started too (review R2)
  return true;
}

bool core_reconcile(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, CorePlan *plan, int *live,
                    uint8_t *buf, size_t cap, CoreOwnTemplate own_template, void *ctx, bool stored) {
  bool ok;
  // A pointer that reads but names no valid plan is no plan, as is one whose values read short (T10 r3
  // R4); one that does not read, or a plan whose values do not read, is there but unread (a busy bus):
  // nothing changes, read again later (T10 r2 R4).
  size_t n = 0;
  PlanPtr ptr;
  int r = p->read(KEY_PLAN_PTR, &ptr, sizeof ptr);
  if (r < 0 && stored) return false;
  if (r == (int)sizeof ptr && ptr.slot <= 1 && fits_slot(ptr.len) && ptr.len <= CORE_PLAN_MAX) {
    // a buffer short of the pointer's plan is not "no plan": nothing changes, read again later (T10a)
    if (ptr.len > cap) return false;
    int got = read_values(p, plan_slot(ptr.slot), buf, ptr.len);
    if (got < 0) return false;
    if (got > 0) n = ptr.len;
  }
  if (n && core_plan_decode(buf, n, plan)) {
    ok = core_outbox_confirm(p, h, plan, ss) >= 0;  // the ends noted and stored first
  } else {
    memset(plan, 0, sizeof *plan);
    core_note_ends(ss, p, h);
    ok = session_stored(p, ss);
  }
  *live = core_overlay(plan, p, h, ss, own_template, ctx);
  core_session_for(ss, *live != LIVE_NONE ? plan->workout.id : "");
  return ok;
}

// --- Rest (Task 9)

bool core_rest_running(const CoreSession *ss) { return ss->rest_end != 0 && !ss->rest_paused; }
bool core_rest_paused(const CoreSession *ss) { return ss->rest_paused != 0; }

bool core_rest_owned(const CoreSession *ss, const CoreWorkout *live, int live_state) {
  return core_live_running(live_state) && live->id[0] && core_fnv(live->id) == ss->wid_hash;
}

int core_rest_after(const CoreWorkout *w, int ei, int ni, bool rest) {
  if (!rest || ei < 0 || ei >= w->n_entries || ni < 0 || ni >= w->n_entries) return 0;
  int sec = w->entries[ei].rest_s > 0 ? w->entries[ei].rest_s : w->rest_s;
  return sec > 0 ? sec : 0;
}

// A change's stamp: its time, or just past the last stamp the watch has, whichever is later. A phone
// whose clock runs ahead stamps its rests ahead; the watch's own changes after one it followed must
// still count as newer, or every plan would bring the same phone rest back over them (Task 9 emulator).
static uint64_t stamp(const CoreSession *ss, uint64_t t) { return t > ss->rest_changed_ms ? t : ss->rest_changed_ms + 1; }

// Every change makes a new rest: a new number, and no alarm armed for it yet.
static void rest_changed(CoreSession *ss) {
  ss->rest_gen++;
  ss->wakeup_id = -1;
}

void core_rest_set(CoreSession *ss, uint64_t end_ms, uint32_t total, uint64_t changed_ms) {
  ss->rest_end = (uint32_t)((end_ms + 999) / 1000);  // rounded up: never ends early
  ss->rest_total = total;
  ss->rest_paused = 0;
  ss->rest_left = 0;
  if (changed_ms) ss->rest_changed_ms = stamp(ss, changed_ms);
  rest_changed(ss);
}

void core_rest_clear(CoreSession *ss, uint64_t changed_ms) {
  ss->rest_end = 0;
  ss->rest_total = 0;
  ss->rest_paused = 0;
  ss->rest_left = 0;
  if (changed_ms) ss->rest_changed_ms = stamp(ss, changed_ms);
  rest_changed(ss);
}

int core_rest_follow(const CoreWorkout *live, int live_state, CoreSession *ss, uint64_t now_ms) {
  if (!core_rest_owned(ss, live, live_state)) return FOLLOW_NONE;
  bool ours = core_rest_running(ss) || core_rest_paused(ss);
  // A restAt too far past our clock to order by: not followed at all (review T9 N1, round 2).
  if (live->rest_at_ms > now_ms + CORE_REST_AHEAD_MS) return FOLLOW_NONE;
  // No restAt (an older phone): its running rest only when the watch has none, and no stamp taken.
  if (!live->rest_at_ms) {
    if (ours || live->rest_state != REST_RUNNING || live->phone_rest_end_ms <= now_ms) return FOLLOW_NONE;
    core_rest_set(ss, live->phone_rest_end_ms, live->phone_rest_total_s, 0);  // no stamp to take
    return FOLLOW_RUN;
  }
  if (live->rest_at_ms <= ss->rest_changed_ms) return FOLLOW_NONE;  // ours is as new (the echo of it)
  switch (live->rest_state) {
    case REST_RUNNING:
      if (live->phone_rest_end_ms <= now_ms) return FOLLOW_NONE;  // over already: never followed
      core_rest_set(ss, live->phone_rest_end_ms, live->phone_rest_total_s, live->rest_at_ms);
      return FOLLOW_RUN;
    case REST_PAUSED:
      core_rest_clear(ss, live->rest_at_ms);
      ss->rest_paused = 1;
      ss->rest_left = live->phone_rest_left_s;
      ss->rest_total = live->phone_rest_total_s;
      return FOLLOW_PAUSE;
    default:
      if (!ours) {  // nothing to end: the stamp is taken
        ss->rest_changed_ms = live->rest_at_ms;
        return FOLLOW_NONE;
      }
      core_rest_clear(ss, live->rest_at_ms);
      return FOLLOW_END;
  }
}

bool core_rest_add(CoreSession *ss, int delta_s, uint32_t now, uint64_t now_ms) {
  if (!core_rest_running(ss)) return false;
  int32_t left = (int32_t)ss->rest_end - (int32_t)now;
  if (delta_s < 0 && left <= -delta_s) {  // 15 s or less: a skip
    core_rest_clear(ss, now_ms);
    return true;
  }
  ss->rest_end = (uint32_t)((int32_t)ss->rest_end + delta_s);
  int32_t after = (int32_t)ss->rest_end - (int32_t)now;
  if (after > (int32_t)ss->rest_total) ss->rest_total = (uint32_t)after;
  ss->rest_changed_ms = stamp(ss, now_ms);
  rest_changed(ss);
  return false;
}

bool core_rest_expire(CoreSession *ss, const CoreWorkout *live, int live_state, int32_t cookie, uint32_t now) {
  if (!core_rest_running(ss) || !core_rest_owned(ss, live, live_state)) return false;
  if (cookie != (int32_t)ss->rest_gen || now < ss->rest_end) return false;
  core_rest_clear(ss, 0);
  return true;
}

bool core_resume_in_rest(const CoreSession *ss, const CoreWorkout *live, int live_state, uint32_t now) {
  if (!core_rest_owned(ss, live, live_state)) return false;
  return core_rest_paused(ss) || (core_rest_running(ss) && now < ss->rest_end);
}

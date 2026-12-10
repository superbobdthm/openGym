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
  return h;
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

void core_pass_entry(CoreSession *ss, int ei) {
  if (ei >= 0 && ei < 32) ss->passed |= 1u << ei;
}

bool core_is_passed(const CoreSession *ss, int ei) {
  return ei >= 0 && ei < 32 && (ss->passed & (1u << ei)) != 0;
}

int core_side_up(const CoreSet *s) {
  if (!(s->flags & SET_SIDES)) return SIDE_NONE;
  if (!(s->flags & SET_L_DONE)) return SIDE_L;
  if (!(s->flags & SET_R_DONE)) return SIDE_R;
  return SIDE_NONE;
}

int core_set_index(const CoreWorkout *w, const CoreSession *ss, int ei, int picked) {
  if (ei < 0 || ei >= w->n_entries || core_is_passed(ss, ei)) return -1;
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
  if (si >= 0 && si < e->n_sets && core_side_up(&e->sets[si]) != SIDE_NONE) return ei;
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

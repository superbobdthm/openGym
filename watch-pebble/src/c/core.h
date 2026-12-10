// core.h: the watch's pure logic. Nothing here includes pebble.h, so the same code builds for the
// watch and for the computer's own compiler, where test/core_test.c and test/sim_test.c run it.
//
// PEBBLE: a watch app is plain C with no floats in text and very little memory (about 125 KB of
// heap on a Pebble Time 2). Weights are kept as whole hundredths (62.25 kg = 6225), times as whole
// seconds or milliseconds, and every list has a fixed maximum so the memory use is known up front.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CORE_MAX_ENTRIES 24
#define CORE_MAX_SETS 12
#define CORE_MAX_ROUTINES 16
#define CORE_MAX_ACKED 80
#define CORE_MAX_SKIPS 32
#define CORE_MAX_DISCARDED 8
#define CORE_OUTBOX_MAX 600
#define CORE_BATCH_MAX 20
#define CORE_PLAN_MAX 40000
#define CORE_NAME_LEN 33
#define CORE_LAST_LEN 25
#define CORE_WID_LEN 48
#define CORE_EXID_LEN 24
#define CORE_SID_LEN 16
#define CORE_RIDS_LEN 96
#define CORE_ID_LEN 24

enum { MODE_REPS = 0, MODE_TIME = 1, MODE_CARDIO = 2 };
enum { SET_DONE = 1, SET_WARMUP = 2, SET_SIDES = 4, SET_L_DONE = 8, SET_R_DONE = 16 };
enum { HAS_W = 1, HAS_R = 2, HAS_SEC = 4, HAS_HR = 8 };  // set values and event fields
enum { EX_BODYWEIGHT = 1, EX_ASSISTED = 2, EX_PER_SIDE = 4, EX_HAS_BEST = 8, EX_PHONE_ONLY = 16 };
enum { WK_PHONE_ONLY = 1 };
enum { REST_NONE = 0, REST_RUNNING = 1, REST_PAUSED = 2 };
enum { PLAN_HAS_WORKOUT = 1, PLAN_HAS_TEMPLATE = 2, PLAN_NO_SNAPSHOT = 4, PLAN_HAS_READY = 8 };
enum { SIDE_NONE = 0, SIDE_L = 1, SIDE_R = 2 };
enum { UNIT_KG = 0, UNIT_LB = 1 };
enum { EV_START = 1, EV_SET_DONE = 2, EV_FINISH = 3, EV_DISCARD = 4 };

// One set row. `sid` is the phone's id for the row ("" when it has none yet); `at` is when it last
// changed (ms). A per-side row (SET_SIDES) keeps each side's weight and reps in wl/rl and wr/rr.
typedef struct {
  char sid[CORE_SID_LEN];
  uint64_t at;
  int32_t w, wl, wr;
  int16_t r, rl, rr, sec;
  uint8_t flags, has;
} CoreSet;

// One exercise of a workout, in its own unit (an lb exercise can sit in a kg workout).
typedef struct {
  char ex_id[CORE_EXID_LEN];
  char name[CORE_NAME_LEN];
  char last[CORE_LAST_LEN];
  uint8_t mode, flags, unit;
  int8_t group;  // superset group: 0 for none, else 1, 2... (a zeroed entry is in no superset)
  int16_t rest_s;
  int32_t step;
  int32_t best_w;
  int16_t best_r, best_sec;
  uint8_t n_sets, more_sets;  // more_sets: rows cut by CORE_MAX_SETS
  CoreSet sets[CORE_MAX_SETS];
} CoreEntry;

typedef struct {
  char id[CORE_WID_LEN];
  char name[CORE_NAME_LEN];
  char rids[CORE_RIDS_LEN];  // the routine ids it was built from, joined by ','
  uint8_t unit, flags;
  uint32_t start;
  uint8_t rest_state;
  uint16_t phone_rest_left_s, phone_rest_total_s;
  uint64_t phone_rest_end_ms, rest_at_ms;
  uint8_t cur;
  int16_t rest_s;
  uint8_t n_entries, more_entries;
  CoreEntry entries[CORE_MAX_ENTRIES];
} CoreWorkout;

typedef struct {
  char name[CORE_NAME_LEN];
  char folder[CORE_NAME_LEN];
  char rids[CORE_RIDS_LEN];
  uint8_t flags;
} CoreRoutine;

// What JS sends: the phone's workout, the routine to start, the others, and what the phone applied.
typedef struct {
  uint8_t flags;
  uint32_t pair;
  CoreWorkout workout;    // after the overlay: the live workout
  CoreWorkout template_;  // today's routine, or the picked one
  uint8_t n_others, more_others;
  CoreRoutine others[CORE_MAX_ROUTINES];
  uint8_t n_acked;
  char acked[CORE_MAX_ACKED][CORE_ID_LEN];
  uint8_t n_discarded;
  char discarded[CORE_MAX_DISCARDED][CORE_WID_LEN];
  uint8_t streak_weeks, settings;
} CorePlan;

// Everything the watch remembers about the workout in hand besides the plan and the outbox. It must
// fit one storage value (256 bytes) so it is saved whole or not at all.
typedef struct {
  uint32_t wid_hash, adopted;  // the workout it belongs to; its start adopted by the phone
  uint32_t batch, pair, sel_row;
  uint8_t n_skips, edit_reps, prompt, rest_paused;
  uint32_t skips[CORE_MAX_SKIPS];  // row keys skipped, and exercises passed over
  uint32_t rest_end, rest_total;
  uint64_t rest_changed_ms;
  uint32_t rest_gen;
  int32_t wakeup_id;
  uint16_t rest_left;
  uint32_t finished[5];
  uint8_t finished_next, hr_max;
  uint16_t hr_n;
  uint32_t hr_sum;
} CoreSession;

// One thing done on the watch, as it waits in the outbox. Self-describing: it names its workout,
// exercise, row and routine, so it means the same thing whenever it is sent.
typedef struct {
  char id[CORE_ID_LEN];
  uint8_t type, ei, si, side, has, hr_avg, hr_max, confirmed;
  char wid[CORE_WID_LEN];
  char ex_id[CORE_EXID_LEN];
  char sid[CORE_SID_LEN];
  char rids[CORE_RIDS_LEN];
  uint32_t at;
  uint16_t ms;
  int32_t w;
  int16_t r, sec;
} CoreEvent;

// first ≤ sent ≤ end are running positions; an event's slot is pos % CORE_OUTBOX_MAX.
typedef struct {
  uint32_t first, sent, end, seq, pair;
  char prefix[9];
} CoreOutboxHeader;

typedef struct {
  uint32_t sum;
  uint16_t n, max;
} CoreHr;

typedef struct {
  char name[CORE_NAME_LEN];
  uint8_t unit;
  uint16_t sets;
  int64_t volume;
  uint32_t duration_s;
  uint8_t prs, hr_avg, hr_max, cut_entries;
  uint16_t cut_sets;
} CoreSummary;

// Storage behind a small interface, so the tests can cut the power after any write.
typedef struct {
  bool (*write)(uint32_t key, const void *data, size_t len);
  int (*read)(uint32_t key, void *buf, size_t len);
  void (*remove)(uint32_t key);
} CorePersist;

// --- Navigation (Task 1) ---------------------------------------------------------------------

uint32_t core_fnv(const char *s);  // FNV-1a; never 0, which means "none"
// A row's identity: its sid when the phone gave one, else "<ex_id>#<ei>#<si>".
uint32_t core_row_key(const CoreWorkout *w, int ei, int si);
bool core_skip(CoreSession *ss, uint32_t key);  // false when CORE_MAX_SKIPS are used
bool core_is_skipped(const CoreSession *ss, uint32_t key);
// A cardio or phone-only exercise passed over, once for the exercise. Kept by its id and which time
// it comes in the workout, in the skip list (false when that is full).
bool core_pass_entry(CoreSession *ss, const CoreWorkout *w, int ei);
bool core_is_passed(const CoreSession *ss, const CoreWorkout *w, int ei);
int core_side_up(const CoreSet *s);  // SIDE_L, SIDE_R, or SIDE_NONE when not per side or both done
// The set to do in entry ei: `picked` when it is open, else the first not done and not skipped; -1.
int core_set_index(const CoreWorkout *w, const CoreSession *ss, int ei, int picked);
// Where to go after set (ei, si): returns an entry index (w->n_entries = Finish); *rest says
// whether a rest comes first. ei must be a valid entry (else w->cur comes back, no rest); an si
// outside the rows (-1 after Skip set) never gives the same row's other side a turn.
int core_next(const CoreWorkout *w, const CoreSession *ss, int ei, int si, bool *rest);

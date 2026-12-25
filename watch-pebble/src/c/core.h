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
// Marks in the live workout only (never in plan bytes: the decoder refuses them): the watch's own edit
// of the whole row, or of one side, is in it. A later edit of the watch to the same place follows it,
// whatever the phone's stamp, which was already weighed against the first.
enum { SET_MINE = 32, SET_MINE_L = 64, SET_MINE_R = 128 };
enum { HAS_W = 1, HAS_R = 2, HAS_SEC = 4, HAS_HR = 8 };  // set values and event fields
enum { EX_BODYWEIGHT = 1, EX_ASSISTED = 2, EX_PER_SIDE = 4, EX_HAS_BEST = 8, EX_PHONE_ONLY = 16 };
enum { WK_PHONE_ONLY = 1 };
enum { REST_NONE = 0, REST_RUNNING = 1, REST_PAUSED = 2 };
// PLAN_DEBUG: the largest plan, sent once for the hardware check; verified and logged, never installed
enum { PLAN_HAS_WORKOUT = 1, PLAN_HAS_TEMPLATE = 2, PLAN_NO_SNAPSHOT = 4, PLAN_HAS_READY = 8, PLAN_DEBUG = 16 };
enum { SIDE_NONE = 0, SIDE_L = 1, SIDE_R = 2 };
enum { UNIT_KG = 0, UNIT_LB = 1 };
enum { EV_START = 1, EV_SET_DONE = 2, EV_FINISH = 3, EV_DISCARD = 4 };

// One set row. `sid` is the phone's id for the row ("" when it has none yet); `at` is when it last
// changed (ms). A per-side row (SET_SIDES) keeps each side's weight and reps in wl/rl and wr/rr.
typedef struct {
  char sid[CORE_SID_LEN];
  uint64_t at;
  int32_t w, wl, wr;
  int32_t r;  // a per-side row's reps are its sides' sum, which can pass a side's range
  int16_t rl, rr, sec;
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
  uint8_t n_sets;
  uint16_t more_sets;  // rows cut by CORE_MAX_SETS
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
  uint8_t n_entries;
  uint16_t more_entries;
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
  uint8_t n_others;
  uint16_t more_others;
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
  uint8_t n_skips, edit_reps, prompt, rest_paused;  // prompt: reserved, always 0 (the pairing question, gone in 10b)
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
  uint32_t sel_seq;  // the outbox's event number when sel_row was chosen (R11); 0 in an older session
  // Task 10c: the outbox slot watched because it did not read (blk_since 0: none), when that began and
  // in which launch; the launch count; records skipped and not yet told. 0 in an older session.
  uint32_t blk_pos, blk_since, blk_launch, launches;
  uint8_t skipped_n;
  // every skip, wrapping (the note's count stops at 99, this never does): a skip is always seen, by the
  // re-pair and by the note's clearing (10c code r2 R7). In what was the struct's padding: same size.
  uint8_t skip_gen;
} CoreSession;
#define CORE_SESSION_V1 208u  // the size before sel_seq: still loaded
#define CORE_SESSION_V2 216u  // the size before the watched slot (Task 10c): still loaded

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
// last_wid/last_key/last_seq: the workout, row and event number of the last set logged here, written
// with its event, so a relaunch after failed selection saves still knows where the workout was
// (Task 10, R11; the session's sel_seq says whether its selection is older).
typedef struct {
  uint32_t first, sent, end, seq, pair;
  char prefix[9];
  uint32_t last_wid, last_key, last_seq;
} CoreOutboxHeader;
#define CORE_OUTBOX_HEADER_V1 32u  // the size before the anchor: still loaded, with no anchor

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
  uint8_t prs, hr_avg, hr_max;
  uint16_t cut_entries;
  uint32_t cut_sets;
} CoreSummary;

// Storage behind a small interface, so the tests can cut the power after any write.
typedef struct {
  bool (*write)(uint32_t key, const void *data, size_t len);
  int (*read)(uint32_t key, void *buf, size_t len);
  bool (*remove)(uint32_t key);  // true once the key is gone (or was never there)
} CorePersist;

// --- Navigation (Task 1) ---------------------------------------------------------------------

uint32_t core_fnv(const char *s);  // FNV-1a; never 0, which means "none"
// A row's identity: its sid when the phone gave one, else "<ex_id>#<ei>#<si>".
uint32_t core_row_key(const CoreWorkout *w, int ei, int si);
uint32_t core_place_key(const char *ex_id, int ei, int si);  // a row's key before the phone gave it an id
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
// The superset member whose turn comes after entry ei (the run of equal groups ei is in, wrapping
// to its first), or -1 when ei is not in a superset of two or more.
int core_partner(const CoreWorkout *w, int ei);

// --- Sets, events, summary, heart rate (Task 2) ------------------------------------------------

// The value boxes the set screen shows for a row, which are the values its event carries: a hold
// shows seconds only; a reps set shows reps, and weight unless it is a bodyweight exercise with no
// weight on the row; cardio is logged on the phone (0).
uint8_t core_set_boxes(const CoreEntry *e, const CoreSet *s);
// A set done on the watch: only the values in `has` change. On a per-side row one side is done; the
// row is done when both are, its reps are the sides' sum and its weight the heavier side's.
void core_tick(CoreWorkout *w, int ei, int si, int side, int32_t wt, int r, int sec, uint8_t has, uint64_t at_ms);
void core_make_set_event(CoreEvent *ev, const CoreWorkout *w, int ei, int si, int side, int32_t wt, int r, int sec,
                         uint8_t has, uint32_t at, uint16_t ms, int hr_avg, int hr_max);
void core_make_start_event(CoreEvent *ev, const char *wid, const char *rids, uint32_t at, uint16_t ms);
void core_make_end_event(CoreEvent *ev, int type, const char *wid, uint32_t at, uint16_t ms);
void core_assign_id(CoreOutboxHeader *h, CoreEvent *ev);
// Task 10c: what the phone half (events.toJson) takes, for the fields the watch sends of this type;
// and that plus an id of the watch's own form (`<prefix>-<base 36>`): a record that is not sendable can
// never go and is skipped (core_blocked_*).
bool core_event_json_ok(const CoreEvent *ev);
bool core_event_sendable(const CoreEvent *ev, const char *prefix);

// A stored record (Task 10c): it did not read (FAIL), the canonical tombstone a skip leaves (TOMB: all
// zero but confirmed, recognised on the raw bytes), one that reads but could never be sent (INVALID),
// or a valid event (OK). Every reader of the outbox counts only OK records.
enum { REC_FAIL = 0, REC_OK = 1, REC_TOMB = 2, REC_INVALID = 3 };
int core_outbox_record(const CorePersist *p, const CoreOutboxHeader *h, uint32_t pos, CoreEvent *ev);
// This launch's look at the watched slot, kept by the app (RAM): its position, the first failed read
// this launch (0: none yet), and whether it read this launch. A good read anywhere marks it.
typedef struct { uint32_t pos, first; bool ok; } CoreBlockRam;
void core_block_observe(CoreBlockRam *ram);
#define CORE_BLOCK_WAIT_S 600u    // an unreadable record is skipped only after 10 minutes of failing,
#define CORE_BLOCK_LAUNCH_S 120u  // across a restart, and 2 minutes of failing in this launch
// At a sync start, before core_link_begin: tombstones at the front drained (one header write), a
// record at `sent` that could never be sent skipped, an unreadable one watched and skipped once it
// persisted, the watched slot below `sent` looked at too. BLK_SKIPPED: a tombstone was written (the app
// works the live workout out again, whatever else failed); BLK_HOLD: a tombstone is still at the front
// (its header write failed): no exchange this time.
enum { BLK_SKIPPED = 1, BLK_HOLD = 2 };
int core_blocked_check(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, uint32_t now);
// The watched slot read well this launch: the watch ends (true: the caller saves the session). Called
// often by the app, so a good read is made durable soon, not only at the next sync (10c code R2).
bool core_block_settle(CoreSession *ss);
uint32_t core_event_row_key(const CoreEvent *ev);  // the row key of a set's event (core_row_key)  // "<prefix>-<seq in base 36>", seq first moves on
// A new workout from a routine: its exercises and targets, nothing done, no set ids yet.
void core_start_from(CoreWorkout *dst, const CoreWorkout *tmpl, const char *wid, uint32_t at);
// A weight moved by `steps` on the exercise's grid (an off-grid weight lands on it first), never below
// zero; step 0 means 2.5 kg or 5 lb. All in hundredths.
int32_t core_step_weight(int32_t w, int32_t step, int unit, int steps);
int core_step_reps(int r, int steps);  // 0 to 999
void core_fmt_weight(char *buf, size_t n, int32_t hundredths);  // "62.25", "62.5", "60", "0"
// Whether row si beats the exercise's best: heavier (lighter when assisted) or more reps at the
// same weight; a longer hold. False without a best, and for cardio.
bool core_beats_best(const CoreEntry *e, int si);
// The workout at its end: work sets done, volume in hundredths of the workout's unit, PRs, heart
// rate from the session totals (ss may be NULL), and what the watch could not show.
CoreSummary core_summary(const CoreWorkout *w, uint32_t end, const CoreSession *ss);
// Which done marks are on (a set, a warm-up, each side of a left/right row), a bit each: any change
// in them is a set's end for the heart rate (Task 11 r3; r4: the marks themselves, not a count, which
// missed one unticked and another ticked between two looks, nor a hash, which can collide).
#define CORE_DONE_BYTES ((CORE_MAX_ENTRIES * CORE_MAX_SETS * 3 + 7) / 8)
typedef struct { uint8_t b[CORE_DONE_BYTES]; } CoreDone;
void core_done_marks(const CoreWorkout *w, CoreDone *out);
void core_hr_add(CoreHr *h, int bpm);  // readings of 30 or less and 240 or more are dropped
bool core_hr_result(const CoreHr *h, int *avg, int *max);  // false with no readings
// A recorded set's readings into the workout's totals (Task 11): sum and count saturate, the max kept.
void core_hr_merge(CoreSession *ss, const CoreHr *h);

// --- The plan (Task 4) ---------------------------------------------------------------------------

enum { OPT_REST_HAPTICS = 1, OPT_SHOW_HR = 2, OPT_SHOW_LAST = 4, OPT_SHOW_NEXT = 8, OPT_STREAK = 16 };
enum { RT_PHONE_ONLY = 1 };  // a routine the watch cannot start (its ids do not fit)

// The plan from plan.js's bytes (layout: the top of src/pkjs/plan.js). False on short input, a wrong
// version, a bad checksum, counts over the caps or a value out of range; then `out` is left as it
// was. `out == NULL` checks only (a dry run).
bool core_plan_decode(const uint8_t *buf, size_t len, CorePlan *out);
// Only the template (a routine picked on the watch); false when the plan has none.
bool core_plan_decode_template(const uint8_t *buf, size_t len, CoreWorkout *out);

// --- What the watch keeps: outbox, session, plan storage, overlay, pairing (Task 5) --------------
//
// PEBBLE: storage is a small key-value store of values up to 256 bytes each. Every value here is
// written whole or not at all, and the order of writes is chosen so a power cut between any two
// leaves something the next launch can read back as a whole state, old or new.

enum { OB_OK = 0, OB_FULL = 1, OB_FAIL = 2 };
enum { LIVE_NONE = 0, LIVE_PHONE = 1, LIVE_OWN = 2, LIVE_OVER = 3 };
enum { PAIR_SAME = 0, PAIR_ADOPTED = 1, PAIR_FAIL = 3 };  // FAIL: an event did not read or a write failed: no drop
enum {
  KEY_VERSION = 1, KEY_PLAN_PTR = 2, KEY_OWN_PTR = 3, KEY_SESSION = 10, KEY_OUTBOX = 20,
  KEY_SLOT_A = 100, KEY_SLOT_B = 300, KEY_OWN = 500, KEY_EVENTS = 1000,
};
#define CORE_SLOT_VALUES 200  // 256-byte values per plan slot: 51,200 bytes for a plan of at most 40,000

// Fills `out` with the template saved for the watch Start of `wid`; false (and `out` untouched) when
// there is none.
typedef bool (*CoreOwnTemplate)(const char *wid, CoreWorkout *out, void *ctx);

bool core_live_running(int live);  // LIVE_PHONE or LIVE_OWN

// The outbox: events in order; [first, sent) the server accepted, [sent, end) are unsent.
bool core_outbox_load(const CorePersist *p, CoreOutboxHeader *h);
bool core_outbox_save(const CorePersist *p, const CoreOutboxHeader *h);
// Appends `ev` (its id assigned here). OB_FULL when there is no room for its kind; OB_FAIL when a
// write failed, and then the outbox is as it was.
int core_outbox_append(const CorePersist *p, CoreOutboxHeader *h, CoreEvent *ev);
bool core_outbox_read(const CorePersist *p, const CoreOutboxHeader *h, uint32_t pos, CoreEvent *ev);
// The server took the next n unsent events: one header write.
bool core_outbox_settle(const CorePersist *p, CoreOutboxHeader *h, int n);
// For the waiting line: unsent sets (a row once), other unsent events (Start, Finish, Discard), and
// accepted events the phone has not shown yet.
void core_outbox_counts(const CorePersist *p, const CoreOutboxHeader *h, int *unsent_sets, int *unsent_other, int *accepted);
// What a plan of this pairing says the phone has: an event whose id it lists is confirmed, sent or
// not (it is still sent); an accepted one also when its row is done there at its time or later, or
// when its workout is neither the phone's nor the watch's own running one. A watch Start the plan
// shows is adopted (its keys moved, the session saved before the Start is let go of). Ends in the
// outbox go into the session's ring first. Confirmed events at the front are let go of. Returns how
// many it marked, or -1 when a write failed: the plan holding the evidence must then be confirmed
// against again (core_reconcile) before another replaces it. A watch Start whose workout the plan
// lists as discarded goes into the ended ring too.
int core_outbox_confirm(const CorePersist *p, CoreOutboxHeader *h, const CorePlan *plan, CoreSession *ss);
// Every Finish and Discard in the outbox into the session's ring of ended workouts; true when that
// changed it (then the caller saves the session). At launch, before the overlay.
bool core_note_ends(CoreSession *ss, const CorePersist *p, const CoreOutboxHeader *h);
// The watch's own running workout, as the overlay will find it ("" and false when there is none). A
// Start or a pick must not replace the saved template while there is one.
bool core_own_running(const CorePersist *p, const CoreOutboxHeader *h, const CorePlan *plan, const CoreSession *ss, char *wid);

// The session: one storage value.
bool core_session_save(const CorePersist *p, const CoreSession *ss);
bool core_session_load(const CorePersist *p, CoreSession *ss);
void core_session_for(CoreSession *ss, const char *live_wid);  // another workout's session starts over
void core_mark_finished(CoreSession *ss, const char *wid);
bool core_is_ended(const CoreSession *ss, const CorePlan *plan, const char *wid);
// A watch-started workout seen with the phone's set ids: skips and the selection made by position
// move to those rows' ids (`w` is the phone's copy, in the same order as the watch's own).
bool core_adopt_keys(CoreSession *ss, const CoreWorkout *w);  // true when a key moved

// Plan bytes in two slots, a pointer written last; the own template in a third.
bool core_plan_store(const CorePersist *p, const uint8_t *bytes, size_t len, bool stored);
int core_plan_len(const CorePersist *p, bool stored, uint32_t *len);
size_t core_plan_load(const CorePersist *p, uint8_t *buf, size_t max);
bool core_own_store(const CorePersist *p, const uint8_t *bytes, size_t len, const char *wid);
bool core_own_copy_active(const CorePersist *p, const char *wid);  // the plan in use, as Start's template
bool core_own_claim(const CorePersist *p, const char *wid);
// A pick claimed by a Start that never got into the outbox is a pick again (wid ""). True when there
// was nothing to do or it was done; false when the write failed or the pointer read failed (absent
// reads the same way: the caller asks whether the key exists).
bool core_own_unclaim_unstarted(const CorePersist *p, const CoreOutboxHeader *h);
// The pick waiting for Start under this pairing: true with its wid ("", or a claim whose Start never
// got in), false when there is none or it was made for another pairing.
bool core_own_pick(const CorePersist *p, const CoreOutboxHeader *h, char *wid);
// The own-template slot's pointer: 1 with its wid and length, 0 when it reads as none, -1 when the
// read failed (absent, or unreadable: the SDK reports both as E_DOES_NOT_EXIST).
int core_own_info(const CorePersist *p, char *wid, uint32_t *len);
size_t core_own_load(const CorePersist *p, const char *wid, uint8_t *buf, size_t max);

// The live workout: the plan's, with what the watch did and the phone has not shown yet. A plan of
// another pairing than the outbox's is not used: only the watch's own workout can be live then.
int core_overlay(CorePlan *plan, const CorePersist *p, const CoreOutboxHeader *h, const CoreSession *ss,
                 CoreOwnTemplate own_template, void *ctx);
int core_apply_event(CorePlan *plan, int live, const CoreEvent *ev, const CoreSession *ss,
                     CoreOwnTemplate own_template, void *ctx);
// What became of the workout that was live (old_wid): 0 the same, 1 ended on the phone, 2 ended here.
int core_plan_transition(const char *old_wid, const CorePlan *plan, int live, const CoreSession *ss);

// Pairing: the pairing number JS reports. Another pairing drops what the watch had not sent (Task 10b).
int core_pair_heard(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, uint32_t pair);
// The same at time `now`: an unreadable record past the watch's persistence no longer refuses (10c).
int core_pair_heard_at(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, uint32_t pair, uint32_t now);

// --- The exchange with the phone half (Task 6) ------------------------------------------------------
// One numbered exchange at a time. A sync sends up to CORE_BATCH_MAX unsent events; JS answers with
// its status, the plan in parts and then the ids the server took. A pick asks for one routine's plan.

#define CORE_PART_MAX 2000    // plan bytes in one message
#define CORE_PARTS_MAX 20
#define CORE_LINK_SECONDS 30  // the watch gives up on an exchange after this

enum { MSG_BATCH = 1, MSG_LINK = 2, MSG_PAIR = 4, MSG_PART = 8, MSG_PARTS = 16, MSG_PLAN = 32, MSG_ACK = 64, MSG_PICKED = 128 };
enum { LINK_UNPAIRED = 0, LINK_OK = 1, LINK_AWAY = 2 };
enum { XCH_SYNC = 1, XCH_PICK = 2 };
enum { LK_STATUS = 1, LK_PLAN_READY = 2, LK_ACK = 4, LK_PICK_MISSING = 8, LK_FAILED = 16, LK_DONE = 32 };
// What an assembled plan is for: installed; a "no snapshot" one keeps the plan the watch has; the
// debug plan is only checked; a pick's gives its template; or it cannot be used (bad bytes, another
// pairing than the exchange's).
enum { USE_BAD = 0, USE_INSTALL = 1, USE_KEEP = 2, USE_DEBUG = 3, USE_TEMPLATE = 4 };

// One message from JS, as the app reads it out of the AppMessage.
typedef struct {
  uint16_t has;  // MSG_*: the fields that came
  uint32_t batch, pair;
  int32_t link, part, parts, picked;
  const uint8_t *plan;  // PLAN: the bytes, valid while the message is
  size_t plan_len;
  const char *ack;      // ACK: ids joined by ','
} CoreMsg;

typedef struct {
  uint32_t batch, pair, sent_from, deadline;  // pair: the outbox's at the start
  uint8_t kind, sent_n, parts, next;
  bool active, linked, plan_ok;  // plan_ok: the app took the plan (installed, kept, or the debug one checked)
  uint8_t link;         // the status heard, LINK_*
  uint32_t link_pair;   // and the pairing it named
  char sent_ids[CORE_BATCH_MAX][CORE_ID_LEN];
  uint8_t *buf;         // where the plan is put together: CORE_PLAN_MAX bytes the app lends (kept by begin)
  size_t len;
} CoreLink;

// A sync: the next exchange number saved first (false if that fails), the outbox's pairing and the first unsent position recorded, with up to CORE_BATCH_MAX unsent
// event ids from there: the events the app then sends, in order.
bool core_link_begin(CoreLink *l, CoreSession *ss, const CorePersist *p, const CoreOutboxHeader *h, uint32_t now);
bool core_link_begin_pick(CoreLink *l, CoreSession *ss, const CorePersist *p, const CoreOutboxHeader *h, uint32_t now);
void core_link_cancel(CoreLink *l);  // Back on "Asking your phone…": anything later is stale
// LK_* bits. A message of another exchange returns 0 and changes nothing; a part again is ignored; a
// part out of order, of more than CORE_PART_MAX bytes, or more than CORE_PARTS_MAX parts fails it.
int core_link_on_message(CoreLink *l, const CoreMsg *m);
// USE_*, for the assembled plan; USE_BAD as well once the outbox's pairing is no longer the exchange's.
int core_link_plan_use(const CoreLink *l, const CoreOutboxHeader *h);
// How many of the events sent match the start of `csv`, in order: only once the plan was taken
// (plan_ok) and while the outbox's pairing and first unsent position are still those of the start.
// The exchange is over after it, so an ACK again settles nothing.
int core_link_settle(CoreLink *l, const CoreOutboxHeader *h, const char *csv);
bool core_link_expired(const CoreLink *l, uint32_t now);

// A sync's plan, taken in the app's order. core_plan_install: checked, stored, decoded into *plan
// (false, with *plan and storage as they were, when the bytes do not hold or the store fails); the
// app then frees the assembly buffer before core_plan_show: the outbox confirmed against the phone's
// workout, the overlay, the session moved to the live workout and saved. Returns the transition;
// *confirmed false when the confirm could not write everything (then core_reconcile before the next
// exchange, so the evidence in the stored plan is used before a new plan replaces it).
bool core_plan_install(const CorePersist *p, const uint8_t *bytes, size_t len, CorePlan *plan, bool stored);
int core_plan_show(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, CorePlan *plan, int *live,
                   const char *old_wid, CoreOwnTemplate own_template, void *ctx, bool *confirmed);
// What a launch does with the header and session loaded: the outbox's ends into the session, the
// stored plan decoded into *plan (through buf, `cap` bytes), the outbox confirmed against it, the
// overlay, the session moved to the live workout. False when a write failed: try again later.
// `stored`: a plan is in storage (the SDK's read cannot tell absent from unreadable): if it does not
// read, nothing changes and it is false; an unreadable plan is not the phone ending the workout (T10 R4).
bool core_reconcile(const CorePersist *p, CoreOutboxHeader *h, CoreSession *ss, CorePlan *plan, int *live,
                    uint8_t *buf, size_t cap, CoreOwnTemplate own_template, void *ctx, bool stored);
// A pick's plan: its template stored as the own template (no Start yet) and shown as plan->template_;
// nothing else of it is taken. False while the watch's own workout runs (its template is still in
// use), or when the bytes hold no template, or the store fails.
bool core_pick_take(const CorePersist *p, const CoreOutboxHeader *h, const CoreSession *ss, CorePlan *plan,
                    const uint8_t *bytes, size_t len);

// --- Rest (spec "Rest"; Task 9). The session holds the watch's rest: running (rest_end, the end in
// whole seconds, rounded up so it never ends early), paused on the phone (rest_paused, rest_left), or
// none; rest_changed_ms, the time of its last change (a tick that starts a rest counts at the tick's
// AT * 1000 + MS); rest_gen, the rest's number, raised at every change (a wakeup's cookie); wakeup_id,
// the alarm armed for it (-1 none). A rest is the session's workout's: `live` must be running and be
// that workout (core_rest_owned), or nothing here acts on it.
enum { FOLLOW_NONE = 0, FOLLOW_RUN, FOLLOW_PAUSE, FOLLOW_END };
// A phone restAt further than this past the watch's clock is not trusted for order: as if it had none.
#define CORE_REST_AHEAD_MS 300000ull
bool core_rest_running(const CoreSession *ss);
bool core_rest_paused(const CoreSession *ss);
bool core_rest_owned(const CoreSession *ss, const CoreWorkout *live, int live_state);
// The rest after a set of entry `ei` logged, given core_next's answer (ni, rest): the finished
// exercise's rest seconds, else the workout's, when core_next says a rest comes, it is more than 0,
// and a set follows (Zepp, watch-zepp/page/index.js:476-478). 0: no rest.
int core_rest_after(const CoreWorkout *w, int ei, int ni, bool rest);
// The phone's rest in a plan for the session's workout (`now_ms` the watch's clock): followed only
// when its restAt is newer than rest_changed_ms, then restAt is taken as the watch's own; with no
// restAt, a running phone rest only when the watch has none; never a phone rest whose end has passed.
int core_rest_follow(const CoreWorkout *live, int live_state, CoreSession *ss, uint64_t now_ms);
// A rest ending at `end_ms` (ms, rounded up to the second); `changed_ms` its time (0: the stamp kept).
// A change's stamp is its time or just past the stamp before, whichever is later (a phone clock ahead).
void core_rest_set(CoreSession *ss, uint64_t end_ms, uint32_t total, uint64_t changed_ms);
// No rest: Skip (changed_ms its time) or the end (changed_ms 0 keeps the stamp).
void core_rest_clear(CoreSession *ss, uint64_t changed_ms);
// +15 / -15 on a running rest at `now` (s): -15 with 15 s or less left skips it. True when it ended.
bool core_rest_add(CoreSession *ss, int delta_s, uint32_t now, uint64_t now_ms);
// The end of the running rest numbered `cookie`, of the running live workout, due at `now`: true
// once (the rest cleared, rest_gen raised), false for anything else.
bool core_rest_expire(CoreSession *ss, const CoreWorkout *live, int live_state, int32_t cookie, uint32_t now);
// At a launch: is the rest still to be shown (running and not over, or paused)?
bool core_resume_in_rest(const CoreSession *ss, const CoreWorkout *live, int live_state, uint32_t now);

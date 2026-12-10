// Stories: the watch's storage and overlay driven the way the app drives them, on the golden plans
// in test/fixtures, with power cuts and relaunches in between. Run by scripts/test-c.sh.
#include <stdio.h>
#include <string.h>

#include "core.h"
#include "fake_persist.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define TEST(name) static void name(void)
#define RUN(name) do { int before = failures; name(); printf("%s %s\n", failures == before ? "ok  " : "FAIL", #name); } while (0)

static const CorePersist *FP = &FAKE_PERSIST;
static uint8_t BYTES[CORE_PLAN_MAX + 16];
static uint8_t TMP[CORE_PLAN_MAX + 16];
static CorePlan NEW_PLAN;

// What the app holds in memory.
static struct {
  CoreOutboxHeader h;
  CoreSession ss;
  CorePlan plan;  // after the overlay: plan.workout is the live workout
  int live;
} M;

static size_t fixture(const char *name, uint8_t *buf) {
  char path[128];
  snprintf(path, sizeof path, "test/fixtures/%s.bin", name);
  FILE *f = fopen(path, "rb");
  if (!f) { failures++; printf("  FAIL missing %s\n", path); return 0; }
  size_t n = fread(buf, 1, CORE_PLAN_MAX + 16, f);
  fclose(f);
  return n;
}

// The template a watch Start was built from, as saved at that Start.
static bool own_tmpl(const char *wid, CoreWorkout *out, void *ctx) {
  (void)ctx;
  size_t n = core_own_load(FP, wid, TMP, sizeof TMP);
  return n > 0 && core_plan_decode_template(TMP, n, out);
}

static const char *live_wid(void) { return core_live_running(M.live) ? M.plan.workout.id : ""; }

// A relaunch: everything from storage.
static void launch(void) {
  memset(&M, 0, sizeof M);
  if (!core_outbox_load(FP, &M.h)) {
    memset(&M.h, 0, sizeof M.h);
    strcpy(M.h.prefix, "pb");
    M.h.pair = 7;
  }
  if (!core_session_load(FP, &M.ss)) memset(&M.ss, 0, sizeof M.ss);
  size_t n = core_plan_load(FP, BYTES, sizeof BYTES);
  if (!n || !core_plan_decode(BYTES, n, &M.plan)) memset(&M.plan, 0, sizeof M.plan);
  M.live = core_overlay(&M.plan, FP, &M.h, &M.ss, own_tmpl, NULL);
  core_session_for(&M.ss, M.live != LIVE_NONE ? M.plan.workout.id : "");
}

// A plan from JS: stored, then decoded, confirmed and overlaid. Returns the transition, -1 on a failed store.
static int install(const char *name) {
  char old[CORE_WID_LEN];
  strcpy(old, live_wid());
  size_t n = fixture(name, BYTES);
  if (!core_plan_store(FP, BYTES, n)) return -1;
  if (!core_plan_decode(BYTES, n, &NEW_PLAN)) return -1;
  M.plan = NEW_PLAN;
  core_outbox_confirm(FP, &M.h, &M.plan, &M.ss);
  M.live = core_overlay(&M.plan, FP, &M.h, &M.ss, own_tmpl, NULL);
  int tr = core_plan_transition(old, &M.plan, M.live, &M.ss);
  core_session_for(&M.ss, M.live != LIVE_NONE ? M.plan.workout.id : "");
  core_session_save(FP, &M.ss);
  return tr;
}

// Start the plan's routine: its template saved for this Start, then the start event.
static int start(uint32_t at) {
  CoreOutboxHeader t = M.h;
  CoreEvent ev;
  core_assign_id(&t, &ev);  // the id the outbox gives next names the workout
  char wid[CORE_WID_LEN];
  snprintf(wid, sizeof wid, "watch-%s", ev.id);
  if (!core_own_copy_active(FP, wid)) return OB_FAIL;
  core_make_start_event(&ev, wid, M.plan.template_.rids, at, 0);
  int r = core_outbox_append(FP, &M.h, &ev);
  if (r != OB_OK) return r;
  M.live = core_apply_event(&M.plan, M.live, &ev, &M.ss, own_tmpl, NULL);
  core_session_for(&M.ss, wid);
  core_session_save(FP, &M.ss);
  return OB_OK;
}

static int tick(int ei, int si, int side, int32_t w, int r, uint32_t at) {
  CoreEvent ev;
  core_make_set_event(&ev, &M.plan.workout, ei, si, side, w, r, 0, HAS_W | HAS_R, at, 0, 0, 0);
  int res = core_outbox_append(FP, &M.h, &ev);
  if (res == OB_OK) M.live = core_apply_event(&M.plan, M.live, &ev, &M.ss, own_tmpl, NULL);
  return res;
}

static int finish(uint32_t at) {
  char wid[CORE_WID_LEN];
  strcpy(wid, M.plan.workout.id);
  CoreEvent ev;
  core_make_end_event(&ev, EV_FINISH, wid, at, 0);
  int r = core_outbox_append(FP, &M.h, &ev);
  if (r != OB_OK) return r;
  core_mark_finished(&M.ss, wid);
  core_session_save(FP, &M.ss);
  M.live = core_apply_event(&M.plan, M.live, &ev, &M.ss, own_tmpl, NULL);
  return OB_OK;
}

static const CoreSet *row(int ei, int si) { return &M.plan.workout.entries[ei].sets[si]; }
static bool is_done(int ei, int si) { return (row(ei, si)->flags & SET_DONE) != 0; }
static int events_of(int type) {
  int n = 0;
  CoreEvent e;
  for (uint32_t pos = M.h.first; pos < M.h.end; pos++)
    if (core_outbox_read(FP, &M.h, pos, &e) && e.type == type) n++;
  return n;
}

#define T0 1800000100u  // seconds; the fixtures' phone stamps are around 1800000050000 ms

// A fresh watch on plan-active, after two events it sent earlier (pb-1 and pb-2 in the plan's acked).
static void on_active(void) {
  fake_reset();
  launch();
  M.h.seq = 2;
  CHECK(install("plan-active") == 0);
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w1") == 0);
}

TEST(offline_start_ticks_survive_cuts) {
  static const int SETS[3][2] = { { 0, 1 }, { 0, 2 }, { 1, 0 } };
  int last = 0;
  for (int k = 1; k < 200; k++) {
    fake_reset();
    launch();
    CHECK(install("plan-asleep") == 0);
    CHECK(M.live == LIVE_NONE);
    int base = fake_writes;
    fake_cut_at = base + k;
    bool started = start(T0) == OB_OK, ticked[3] = { false, false, false }, finished = false;
    bool going = started;
    for (int i = 0; i < 3 && going; i++) going = ticked[i] = tick(SETS[i][0], SETS[i][1], SIDE_NONE, 4250, 9, T0 + 60 * (uint32_t)(i + 1)) == OB_OK;
    if (going) finished = finish(T0 + 300) == OB_OK;
    bool whole = fake_writes < fake_cut_at;  // the run never reached the cut
    fake_cut_at = 0;
    launch();
    if (!started) {
      CHECK(M.live == LIVE_NONE);
      CHECK(M.h.end == M.h.first);
    } else if (!finished) {
      CHECK(M.live == LIVE_OWN);
      CHECK(strcmp(M.plan.workout.id, "watch-pb-1") == 0);
      for (int i = 0; i < 3; i++) CHECK(is_done(SETS[i][0], SETS[i][1]) == ticked[i]);
      for (int i = 0; i < 3; i++) if (ticked[i]) CHECK(row(SETS[i][0], SETS[i][1])->w == 4250 && row(SETS[i][0], SETS[i][1])->r == 9);
      CHECK(!is_done(0, 3));
    } else {
      CHECK(!core_live_running(M.live));
      CHECK(events_of(EV_START) == 1 && events_of(EV_SET_DONE) == 3 && events_of(EV_FINISH) == 1);
      CHECK(core_is_ended(&M.ss, &M.plan, "watch-pb-1") || M.live == LIVE_OVER);
    }
    if (whole) { last = k; break; }
  }
  CHECK(last > 10);  // every write of the run was cut once
}

TEST(own_workout_kept_while_start_unconfirmed) {
  fake_reset();
  launch();
  CHECK(install("plan-asleep") == 0);
  CHECK(start(T0) == OB_OK);
  CHECK(M.live == LIVE_OWN && strcmp(M.plan.workout.id, "watch-pb-1") == 0);
  CHECK(tick(0, 1, SIDE_NONE, 4000, 10, T0 + 60) == OB_OK);
  CHECK(tick(0, 2, SIDE_NONE, 4000, 10, T0 + 120) == OB_OK);
  CHECK(core_skip(&M.ss, core_row_key(&M.plan.workout, 0, 3)));
  M.ss.sel_row = core_row_key(&M.plan.workout, 0, 4);
  CHECK(core_session_save(FP, &M.ss));
  CHECK(core_outbox_settle(FP, &M.h, 3));  // the server took all three

  CHECK(install("plan-asleep") == 0);
  CHECK(M.live == LIVE_OWN && strcmp(M.plan.workout.id, "watch-pb-1") == 0);
  CHECK(is_done(0, 1) && is_done(0, 2) && !is_done(0, 3));
  CHECK(install("plan-other") == 0);  // the phone runs another workout: the watch keeps its own
  CHECK(M.live == LIVE_OWN && strcmp(M.plan.workout.id, "watch-pb-1") == 0);
  CHECK(is_done(0, 1) && is_done(0, 2));
  CHECK(core_is_skipped(&M.ss, core_row_key(&M.plan.workout, 0, 3)));
  launch();
  CHECK(M.live == LIVE_OWN && is_done(0, 1) && is_done(0, 2));

  CHECK(install("plan-started") == 0);  // the phone took the start
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "watch-pb-1") == 0);
  CHECK(M.ss.adopted == core_fnv("watch-pb-1"));
  CHECK(strcmp(row(0, 1)->sid, "p0-1") == 0);  // the phone's copy is the base
  CHECK(is_done(0, 1) && is_done(0, 2) && !is_done(0, 3));  // the ticks by position
  CHECK(core_is_skipped(&M.ss, core_fnv("p0-3")));
  CHECK(M.ss.sel_row == core_fnv("p0-4"));
  CHECK(core_set_index(&M.plan.workout, &M.ss, 0, -1) == 0);
  int us, uo, ac;
  core_outbox_counts(FP, &M.h, &us, &uo, &ac);
  CHECK(us == 0 && uo == 0 && ac == 2);  // the ticks wait for the phone

  CHECK(install("plan-other") == 1);  // the phone moved on: not rebuilt
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
  core_outbox_counts(FP, &M.h, &us, &uo, &ac);
  CHECK(ac == 0);
  launch();
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
}

TEST(repeated_exercise_rows_separate) {
  on_active();
  CHECK(strcmp(M.plan.workout.entries[7].ex_id, M.plan.workout.entries[0].ex_id) == 0);
  CHECK(tick(7, 0, SIDE_NONE, 5000, 12, T0) == OB_OK);
  CHECK(is_done(7, 0) && !is_done(0, 1) && !is_done(7, 1));
  CHECK(core_outbox_settle(FP, &M.h, 1));
  CHECK(install("plan-active") == 0);
  CHECK(is_done(7, 0) && !is_done(0, 1) && !is_done(7, 1));
  launch();
  CHECK(is_done(7, 0) && !is_done(0, 1));
}

TEST(sides_kept_apart) {
  on_active();
  CHECK(row(1, 0)->flags & SET_SIDES);
  CHECK(tick(1, 0, SIDE_L, 2000, 9, T0) == OB_OK);
  CHECK(!is_done(1, 0));
  CHECK(tick(1, 0, SIDE_R, 2000, 8, T0 + 30) == OB_OK);
  CHECK(is_done(1, 0));
  CHECK((row(1, 0)->flags & (SET_L_DONE | SET_R_DONE)) == (SET_L_DONE | SET_R_DONE));
  CHECK(row(1, 0)->rl == 9 && row(1, 0)->rr == 8);
  CHECK(core_outbox_settle(FP, &M.h, 2));
  CHECK(install("plan-active") == 0);
  CHECK(is_done(1, 0) && row(1, 0)->rl == 9 && row(1, 0)->rr == 8);
  int us, uo, ac;
  core_outbox_counts(FP, &M.h, &us, &uo, &ac);
  CHECK(ac == 2);
}

TEST(newer_phone_edit_wins) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
  CHECK(is_done(0, 1) && row(0, 1)->w == 6000);
  CHECK(core_outbox_settle(FP, &M.h, 1));
  CHECK(install("plan-newer") == 0);
  CHECK(is_done(0, 1) && row(0, 1)->w == 6500);
  int us, uo, ac;
  core_outbox_counts(FP, &M.h, &us, &uo, &ac);
  CHECK(ac == 0);
  launch();
  CHECK(row(0, 1)->w == 6500);
}

TEST(untick_on_phone_sticks) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
  CHECK(core_outbox_settle(FP, &M.h, 1));
  CHECK(install("plan-untick") == 0);
  CHECK(!is_done(0, 1));
  launch();
  CHECK(!is_done(0, 1));
}

TEST(phone_ends_workout_detected) {
  on_active();
  char name[CORE_NAME_LEN];
  strcpy(name, M.plan.workout.name);
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);
  CoreSummary sum = core_summary(&M.plan.workout, T0 + 600, &M.ss);
  CHECK(install("plan-other") == 1);
  CHECK(strcmp(sum.name, name) == 0 && strcmp(sum.name, "Push day") == 0);
  CHECK(strcmp(M.plan.workout.id, "w2") == 0);
  CHECK(M.h.end - M.h.sent == 1);  // the tick still goes to the server
}

TEST(pairing_change_prompts_then_sends) {
  fake_reset();
  launch();
  CHECK(install("plan-asleep") == 0);
  CHECK(core_pair_heard(FP, &M.h, &M.ss, 7) == PAIR_SAME);
  CHECK(core_pair_heard(FP, &M.h, &M.ss, 9) == PAIR_ADOPTED);  // nothing unsent: the new pairing
  CHECK(M.h.pair == 9 && M.ss.prompt == 0);
  CoreOutboxHeader d;
  CHECK(core_outbox_load(FP, &d) && d.pair == 9);

  for (int run = 0; run < 2; run++) {
    fake_reset();
    launch();
    CHECK(install("plan-asleep") == 0);
    CHECK(start(T0) == OB_OK);
    CHECK(tick(0, 1, SIDE_NONE, 4000, 10, T0 + 60) == OB_OK);
    CHECK(core_pair_heard(FP, &M.h, &M.ss, 9) == PAIR_PROMPT);
    CHECK(M.ss.prompt == 1 && M.h.pair == 7);
    bool send = run == 0;
    CHECK(core_pair_resolve(FP, &M.h, &M.ss, 9, send));
    CHECK(M.ss.prompt == 0 && M.h.pair == 9);
    CHECK(core_outbox_load(FP, &d) && d.pair == 9);
    int us, uo, ac;
    core_outbox_counts(FP, &M.h, &us, &uo, &ac);
    if (send) {
      CHECK(us == 1 && uo == 1);
      CHECK(M.live == LIVE_OWN);
    } else {
      CHECK(us == 0 && uo == 0 && M.h.end == M.h.sent);
      launch();
      CHECK(!core_live_running(M.live));
    }
  }
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  RUN(offline_start_ticks_survive_cuts);
  RUN(own_workout_kept_while_start_unconfirmed);
  RUN(repeated_exercise_rows_separate);
  RUN(sides_kept_apart);
  RUN(newer_phone_edit_wins);
  RUN(untick_on_phone_sticks);
  RUN(phone_ends_workout_detected);
  RUN(pairing_change_prompts_then_sends);
  printf("%d failed\n", failures);
  return failures ? 1 : 0;
}

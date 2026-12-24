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

// What the app holds in memory.
static struct {
  CoreOutboxHeader h;
  CoreSession ss;
  CorePlan plan;  // after the overlay: plan.workout is the live workout
  int live;
  bool unconfirmed;  // the confirm against the stored plan failed a write: done again before an exchange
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

// A relaunch: everything from storage, settled against the stored plan before it is shown.
static void launch(void) {
  memset(&M, 0, sizeof M);
  if (!core_outbox_load(FP, &M.h)) {
    memset(&M.h, 0, sizeof M.h);
    strcpy(M.h.prefix, "pb");
    M.h.pair = 7;
  }
  if (!core_session_load(FP, &M.ss)) memset(&M.ss, 0, sizeof M.ss);
  M.unconfirmed = !core_reconcile(FP, &M.h, &M.ss, &M.plan, &M.live, BYTES, sizeof BYTES, own_tmpl, NULL, fake_there(KEY_PLAN_PTR));
}

// A plan from JS, the way the app takes it: stored and decoded, then confirmed, overlaid and the
// session saved. Returns the transition, -1 when it could not be taken.
static int install(const char *name) {
  char old[CORE_WID_LEN];
  strcpy(old, live_wid());
  size_t n = fixture(name, BYTES);
  if (!core_plan_install(FP, BYTES, n, &M.plan, fake_there(KEY_PLAN_PTR))) return -1;
  bool ok;
  int tr = core_plan_show(FP, &M.h, &M.ss, &M.plan, &M.live, old, own_tmpl, NULL, &ok);
  M.unconfirmed = !ok;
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

static int end_workout(int type, uint32_t at) {
  char wid[CORE_WID_LEN];
  strcpy(wid, M.plan.workout.id);
  CoreEvent ev;
  core_make_end_event(&ev, type, wid, at, 0);
  int r = core_outbox_append(FP, &M.h, &ev);
  if (r != OB_OK) return r;
  core_mark_finished(&M.ss, wid);
  core_session_save(FP, &M.ss);
  M.live = core_apply_event(&M.plan, M.live, &ev, &M.ss, own_tmpl, NULL);
  return OB_OK;
}
static int finish(uint32_t at) { return end_workout(EV_FINISH, at); }

static const CoreSet *row(int ei, int si) { return &M.plan.workout.entries[ei].sets[si]; }
static bool is_done(int ei, int si) { return (row(ei, si)->flags & SET_DONE) != 0; }

#define T0 1800000100u  // seconds; the fixtures' phone stamps are around 1800000050000 ms

// A fresh watch on plan-active, after two events it sent earlier (pb-1 and pb-2 in the plan's acked).
static void on_active(void) {
  fake_reset();
  launch();
  M.h.seq = 2;
  CHECK(install("plan-active") == 0);
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w1") == 0);
}

// The offline run: plan-asleep installed, Start, three ticks, Finish. With `retry`, a step whose
// write failed is tried once more, as the owner does after "Couldn't save. Try again."
static const int SETS[3][2] = { { 0, 1 }, { 0, 2 }, { 1, 0 } };
typedef struct { bool installed, started, ticked[3], finished; } Run;

static bool try_tick(int i) { return tick(SETS[i][0], SETS[i][1], SIDE_NONE, 4250, 9, T0 + 60 * (uint32_t)(i + 1)) == OB_OK; }

static Run offline_run(bool retry) {
  Run r;
  memset(&r, 0, sizeof r);
  launch();
  r.installed = install("plan-asleep") >= 0 || (retry && install("plan-asleep") >= 0);
  if (!r.installed) return r;
  r.started = start(T0) == OB_OK || (retry && start(T0) == OB_OK);
  if (!r.started) return r;
  for (int i = 0; i < 3; i++) {
    r.ticked[i] = try_tick(i) || (retry && try_tick(i));
    if (!r.ticked[i]) return r;
  }
  r.finished = finish(T0 + 300) == OB_OK || (retry && finish(T0 + 300) == OB_OK);
  return r;
}

// The outbox after a relaunch holds exactly the first `n` events of the run, in order.
static void check_queued(int n) {
  static const char *IDS[] = { "pb-1", "pb-2", "pb-3", "pb-4", "pb-5" };
  static const int TYPES[] = { EV_START, EV_SET_DONE, EV_SET_DONE, EV_SET_DONE, EV_FINISH };
  CHECK((int)(M.h.end - M.h.first) == n && M.h.sent == M.h.first);
  for (int i = 0; i < n && i < 5; i++) {
    CoreEvent e;
    CHECK(core_outbox_read(FP, &M.h, M.h.first + (uint32_t)i, &e));
    CHECK(strcmp(e.id, IDS[i]) == 0 && e.type == TYPES[i] && strcmp(e.wid, "watch-pb-1") == 0);
    if (TYPES[i] == EV_SET_DONE) CHECK(e.ei == SETS[i - 1][0] && e.si == SETS[i - 1][1] && e.w == 4250 && e.r == 9);
  }
}

TEST(offline_start_ticks_survive_cuts) {
  int last = 0;
  for (int k = 1; k < 400; k++) {
    fake_reset();
    fake_cut_at = k;
    Run r = offline_run(false);
    bool whole = fake_writes < fake_cut_at;
    fake_cut_at = 0;
    launch();
    int n = r.started + r.ticked[0] + r.ticked[1] + r.ticked[2] + r.finished;
    check_queued(n);
    if (!r.started) {
      CHECK(M.live == LIVE_NONE);
    } else if (!r.finished) {
      CHECK(M.live == LIVE_OWN && strcmp(M.plan.workout.id, "watch-pb-1") == 0);
      for (int i = 0; i < 3; i++) CHECK(is_done(SETS[i][0], SETS[i][1]) == r.ticked[i]);
      CHECK(!is_done(0, 3));
    } else {
      CHECK(!core_live_running(M.live));
      CHECK(core_is_ended(&M.ss, NULL, "watch-pb-1"));
    }
    if (whole) { last = k; break; }
  }
  CHECK(last > 20);  // every write of the run, the install's too, was cut once
}

TEST(offline_run_retries_one_failed_write) {
  int last = 0;
  for (int k = 1; k < 400; k++) {
    fake_reset();
    fake_fail_once = k;
    Run r = offline_run(true);
    bool whole = fake_writes < k;
    fake_fail_once = 0;
    CHECK(r.installed && r.started && r.ticked[0] && r.ticked[1] && r.ticked[2] && r.finished);
    launch();
    check_queued(5);  // each event once, in order, with its values
    CHECK(!core_live_running(M.live));
    CHECK(core_is_ended(&M.ss, NULL, "watch-pb-1"));
    if (whole) { last = k; break; }
  }
  CHECK(last > 20);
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
  CHECK(is_done(0, 0) && row(0, 0)->w == 6000 && row(0, 0)->r == 8 && row(0, 0)->at == 1800000050000ull);  // the twin row untouched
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
  on_active();  // the row's newer stamp alone, the tick's id not in acked
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);
  CHECK(core_outbox_settle(FP, &M.h, 1));
  CHECK(install("plan-stamp") == 0);
  CHECK(row(0, 1)->w == 6500);
  core_outbox_counts(FP, &M.h, &us, &uo, &ac);
  CHECK(ac == 0);
  on_active();  // and with the tick still unsent: the overlay alone
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);
  CHECK(install("plan-stamp") == 0);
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

// The Start the phone takes, cut at every write of that install; the next install settles it whole.
static void adopted_ok(void) {
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "watch-pb-1") == 0);
  CHECK(M.ss.adopted == core_fnv("watch-pb-1"));
  CHECK(is_done(0, 1) && is_done(0, 2) && !is_done(0, 3));
  CHECK(core_is_skipped(&M.ss, core_fnv("p0-3")) && M.ss.sel_row == core_fnv("p0-4"));
}

TEST(adoption_survives_cuts) {
  int last = 0;
  for (int k = 1; k < 100; k++) {
    fake_reset();
    launch();
    CHECK(install("plan-asleep") == 0);
    CHECK(start(T0) == OB_OK);
    CHECK(tick(0, 1, SIDE_NONE, 4000, 10, T0 + 60) == OB_OK);
    CHECK(tick(0, 2, SIDE_NONE, 4000, 10, T0 + 120) == OB_OK);
    CHECK(core_skip(&M.ss, core_row_key(&M.plan.workout, 0, 3)));
    M.ss.sel_row = core_row_key(&M.plan.workout, 0, 4);
    CHECK(core_session_save(FP, &M.ss));
    CHECK(core_outbox_settle(FP, &M.h, 3));
    fake_cut_at = fake_writes + k;
    install("plan-started");
    bool whole = fake_writes < fake_cut_at;
    fake_cut_at = 0;
    launch();
    if (M.live == LIVE_PHONE) {
      adopted_ok();
    } else {
      CHECK(M.live == LIVE_OWN && is_done(0, 1) && is_done(0, 2));
      CHECK(core_is_skipped(&M.ss, core_fnv("0025#0#3")) && M.ss.sel_row == core_fnv("0025#0#4"));
    }
    CHECK(install("plan-started") == 0);
    adopted_ok();
    CHECK(install("plan-other") == 1);
    CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
    if (whole) { last = k; break; }
  }
  CHECK(last > 2);
}

// A Finish whose ring entry was never saved, then a plan where the phone took its id but still runs
// the workout (it refused the Finish as stale): the watch never shows it running again.
TEST(finish_stays_ended_through_confirm) {
  int last = 0;
  for (int k = 1; k < 100; k++) {
    on_active();
    CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
    fake_fail_once = fake_writes + 3;                    // the Finish's event and header land, its session does not
    CHECK(finish(T0 + 60) == OB_OK);                     // pb-4
    fake_fail_once = 0;
    CHECK(core_outbox_settle(FP, &M.h, 2));
    launch();
    CHECK(!core_live_running(M.live));
    fake_cut_at = fake_writes + k;
    install("plan-stale");
    bool whole = fake_writes < fake_cut_at;
    fake_cut_at = 0;
    launch();
    CHECK(!core_live_running(M.live));
    CHECK(install("plan-stale") == 0);
    CHECK(!core_live_running(M.live));
    CHECK(core_is_ended(&M.ss, NULL, "w1"));
    if (whole) { last = k; break; }
  }
  CHECK(last > 2);
}

// The page applied a tick whose ACK the watch never got, and the owner then unticked it on the phone.
TEST(lost_ack_then_untick_respected) {
  static uint8_t UNTICK[CORE_PLAN_MAX + 16];
  size_t nu = fixture("plan-untick", UNTICK);
  int last = 0;
  for (int k = 1; k < 100; k++) {
    on_active();
    CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3, still unsent here
    fake_cut_at = fake_writes + k;
    install("plan-untick");
    bool whole = fake_writes < fake_cut_at;
    fake_cut_at = 0;
    launch();
    size_t n = core_plan_load(FP, TMP, sizeof TMP);
    bool untick = n == nu && memcmp(TMP, UNTICK, n) == 0;
    CHECK(is_done(0, 1) == !untick);
    CHECK(M.h.end - M.h.sent == 1);  // still sent, whatever it shows
    if (whole) { last = k; break; }
  }
  CHECK(last > 2);
}

// Re-pairing with the old account's workout on the watch: it is never shown under the new pairing.
TEST(repair_with_active_old_plan) {
  int last = 0;
  for (int k = 1; k < 10; k++) {
    on_active();  // nothing unsent
    fake_cut_at = fake_writes + k;
    core_pair_heard(FP, &M.h, &M.ss, 9);
    bool whole = fake_writes < fake_cut_at;
    fake_cut_at = 0;
    launch();
    if (M.h.pair == 9) CHECK(!core_live_running(M.live) && M.plan.n_others == 0 && !(M.plan.flags & PLAN_HAS_TEMPLATE));
    else CHECK(M.h.pair == 7 && M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w1") == 0);
    if (whole) { last = k; break; }
  }
  CHECK(last >= 1);
  for (int send = 0; send < 2; send++) {
    on_active();
    CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);
    CHECK(core_pair_heard(FP, &M.h, &M.ss, 9) == PAIR_PROMPT);
    fake_fail_once = fake_writes + 1;
    CHECK(!core_pair_resolve(FP, &M.h, &M.ss, 9, send));
    CHECK(M.ss.prompt == 1 && M.h.pair == 7);
    CHECK(core_pair_resolve(FP, &M.h, &M.ss, 9, send));
    launch();
    CHECK(M.h.pair == 9 && !core_live_running(M.live));
    CHECK((int)(M.h.end - M.h.sent) == send);  // Send keeps the tick to send; Delete drops it
    CHECK(M.h.first == M.h.sent);
  }
}

// A known v1 limit (design, Accepted limitations): the page caught up on a backlog, its 80 applied
// ids no longer name the watch's Start, and the phone has moved on. The watch cannot tell that Start
// from one still waiting, so it keeps the workout; Discard on the watch leaves it.
TEST(stale_start_left_by_discard) {
  fake_reset();
  launch();
  CHECK(install("plan-asleep") == 0);
  CHECK(start(T0) == OB_OK);                                    // pb-1
  CHECK(tick(0, 1, SIDE_NONE, 4000, 10, T0 + 60) == OB_OK);     // pb-2
  CHECK(tick(0, 2, SIDE_NONE, 4000, 10, T0 + 120) == OB_OK);    // pb-3
  CHECK(core_outbox_settle(FP, &M.h, 3));
  CHECK(install("plan-backlog") == 0);
  CHECK(M.live == LIVE_OWN && strcmp(M.plan.workout.id, "watch-pb-1") == 0);
  CHECK(!is_done(0, 1) && !is_done(0, 2));  // its ticks were applied there, so they no longer show here
  CHECK(end_workout(EV_DISCARD, T0 + 180) == OB_OK);
  CHECK(!core_live_running(M.live));
  launch();
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
}

// --- Task 6: the exchange, as the app runs it (app_sync, app_on_plan, app_on_ack) -----------------

static CoreLink L;
static uint8_t ASSEMBLY[CORE_PLAN_MAX];
static int SETTLED;

// Before an exchange: the stored plan's evidence used, if its confirm failed, before a new plan can
// replace it (the exchange's buffer, free until then, holds it).
// NO_MEMORY > 0: the app's buffer for the stored plan could not be had that many times (Task 10a):
// core_reconcile gets no room (cap 0), which defers, as the app's reconcile() does short of memory.
static int NO_MEMORY;
static bool confirm_first(void) {
  size_t cap = sizeof ASSEMBLY;
  if (M.unconfirmed && NO_MEMORY > 0) {
    NO_MEMORY--;
    cap = 0;
  }
  if (M.unconfirmed && !core_reconcile(FP, &M.h, &M.ss, &M.plan, &M.live, ASSEMBLY, cap, own_tmpl, NULL, fake_there(KEY_PLAN_PTR)))
    return false;
  M.unconfirmed = false;
  return true;
}
static bool sync_begin(uint32_t now) {
  L.buf = ASSEMBLY;
  return confirm_first() && core_link_begin(&L, &M.ss, FP, &M.h, now);
}
static bool pick_begin(uint32_t now) {
  L.buf = ASSEMBLY;
  return confirm_first() && core_link_begin_pick(&L, &M.ss, FP, &M.h, now);
}

static void take_plan(void) {
  switch (core_link_plan_use(&L, &M.h, &M.ss)) {
  case USE_INSTALL: {
    char old[CORE_WID_LEN];
    strcpy(old, live_wid());
    if (!core_plan_install(FP, L.buf, L.len, &M.plan, fake_there(KEY_PLAN_PTR))) return;
    bool ok;
    core_plan_show(FP, &M.h, &M.ss, &M.plan, &M.live, old, own_tmpl, NULL, &ok);
    M.unconfirmed = !ok;
    L.plan_ok = true;
    break;
  }
  case USE_KEEP:
  case USE_DEBUG:
    L.plan_ok = true;
    break;
  case USE_TEMPLATE:
    core_pick_take(FP, &M.h, &M.ss, &M.plan, L.buf, L.len);
    break;
  default:
    break;
  }
}

static int deliver(CoreMsg *m) {
  int r = core_link_on_message(&L, m);
  if (r & LK_PLAN_READY) take_plan();
  if (r & LK_ACK) {
    SETTLED = core_link_settle(&L, &M.h, &M.ss, m->ack);
    if (SETTLED) core_outbox_settle(FP, &M.h, SETTLED);
  }
  return r;
}
static CoreMsg js(uint32_t batch, uint16_t has) {
  CoreMsg m;
  memset(&m, 0, sizeof m);
  m.has = MSG_BATCH | has;
  m.batch = batch;
  return m;
}
static int js_link(uint32_t b, int link, uint32_t pair) {
  CoreMsg m = js(b, MSG_LINK | MSG_PAIR);
  m.link = link;
  m.pair = pair;
  return deliver(&m);
}
static int js_part(uint32_t b, int part, int parts, const uint8_t *bytes, size_t n) {
  CoreMsg m = js(b, MSG_PART | MSG_PARTS | MSG_PLAN);
  m.part = part;
  m.parts = parts;
  m.plan = bytes;
  m.plan_len = n;
  return deliver(&m);
}
static int js_plan(uint32_t b, const uint8_t *bytes, size_t n) {
  int parts = (int)((n + CORE_PART_MAX - 1) / CORE_PART_MAX), r = 0;
  for (int i = 0; i < parts; i++) {
    size_t at = (size_t)i * CORE_PART_MAX;
    r = js_part(b, i, parts, bytes + at, n - at < CORE_PART_MAX ? n - at : CORE_PART_MAX);
  }
  return r;
}
static int js_ack(uint32_t b, const char *csv) {
  CoreMsg m = js(b, MSG_ACK);
  m.ack = csv;
  SETTLED = -1;
  return deliver(&m);
}

static void reseal(uint8_t *b, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i + 4 < n; i++) { h ^= b[i]; h *= 16777619u; }
  b[n - 4] = (uint8_t)h; b[n - 3] = (uint8_t)(h >> 8); b[n - 2] = (uint8_t)(h >> 16); b[n - 1] = (uint8_t)(h >> 24);
}

// The stored plan is still `name`'s.
static bool stored_is(const char *name) {
  static uint8_t A[CORE_PLAN_MAX + 16], B[CORE_PLAN_MAX + 16];
  size_t na = fixture(name, A), nb = core_plan_load(FP, B, sizeof B);
  return na == nb && memcmp(A, B, na) == 0;
}

// on_active, then three ticks: pb-3, pb-4, pb-5.
static void three_unsent(void) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);
  CHECK(tick(1, 0, SIDE_NONE, 6000, 8, T0 + 60) == OB_OK);
  CHECK(tick(2, 0, SIDE_NONE, 6000, 8, T0 + 120) == OB_OK);
}

TEST(lost_reply_then_retry_settles_exactly) {
  three_unsent();
  CHECK(sync_begin(T0 + 130) && L.sent_n == 3);
  uint32_t b1 = L.batch;
  CHECK(core_link_expired(&L, T0 + 160));  // no answer in 30 s
  core_link_cancel(&L);
  CHECK(tick(3, 0, SIDE_NONE, 6000, 8, T0 + 170) == OB_OK);  // pb-6
  CHECK(sync_begin(T0 + 180) && L.batch == b1 + 1 && L.sent_n == 4);
  CHECK(strcmp(L.sent_ids[0], "pb-3") == 0 && strcmp(L.sent_ids[3], "pb-6") == 0);  // every unsent one again
  size_t n = fixture("plan-active", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY && L.plan_ok);
  CHECK(js_ack(L.batch, "pb-3,pb-4,pb-5") == LK_ACK && SETTLED == 3);  // the server took three
  CHECK(M.h.end - M.h.sent == 1);
  CoreEvent e;
  CHECK(core_outbox_read(FP, &M.h, M.h.sent, &e) && strcmp(e.id, "pb-6") == 0);
  launch();
  CHECK(M.h.end - M.h.sent == 1);  // as stored
}

TEST(stale_answer_ignored_during_next) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
  CHECK(sync_begin(T0));
  uint32_t b1 = L.batch;
  core_link_cancel(&L);  // it timed out
  CHECK(sync_begin(T0 + 40));
  uint32_t b2 = L.batch;
  size_t n = fixture("plan-newer", BYTES);
  CHECK(js_link(b2, LINK_OK, 7) == LK_STATUS);
  CHECK(js_part(b2, 0, 2, BYTES, 1000) == 0);
  static uint8_t OLD[CORE_PLAN_MAX + 16];
  size_t no = fixture("plan-untick", OLD);
  uint32_t sent = M.h.sent;
  CHECK(js_link(b1, LINK_OK, 7) == 0);  // exchange 1's answer, late
  CHECK(js_plan(b1, OLD, no) == 0);
  CHECK(js_ack(b1, "pb-3") == 0);
  CHECK(L.batch == b2 && L.active && L.next == 1 && L.len == 1000 && memcmp(ASSEMBLY, BYTES, 1000) == 0);
  CHECK(M.h.sent == sent && stored_is("plan-active"));
  CHECK(js_part(b2, 1, 2, BYTES + 1000, n - 1000) == LK_PLAN_READY && stored_is("plan-newer"));
  CHECK(js_ack(b2, "pb-3") == LK_ACK && SETTLED == 1);
}

TEST(ack_prefix_only) {
  three_unsent();
  CHECK(sync_begin(T0 + 130));
  size_t n = fixture("plan-active", BYTES);
  js_link(L.batch, LINK_OK, 7);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  CHECK(js_ack(L.batch, "pb-3,pb-5") == LK_ACK && SETTLED == 1);
  CHECK(M.h.end - M.h.sent == 2);
}

TEST(empty_ack_settles_nothing) {
  three_unsent();
  CHECK(sync_begin(T0 + 130));
  size_t n = fixture("plan-active", BYTES);
  js_link(L.batch, LINK_OK, 7);
  js_plan(L.batch, BYTES, n);
  uint32_t sent = M.h.sent;
  CHECK(js_ack(L.batch, "") == LK_ACK && SETTLED == 0 && !L.active);
  CHECK(js_ack(L.batch, "pb-3") == 0 && M.h.sent == sent);
}

TEST(repeated_ack_settles_once) {
  three_unsent();
  CHECK(sync_begin(T0 + 130));
  size_t n = fixture("plan-active", BYTES);
  js_link(L.batch, LINK_OK, 7);
  js_plan(L.batch, BYTES, n);
  CHECK(js_ack(L.batch, "pb-3") == LK_ACK && SETTLED == 1);
  uint32_t sent = M.h.sent;
  CHECK(js_ack(L.batch, "pb-3") == 0 && M.h.sent == sent);
}

TEST(no_snapshot_still_settles) {
  three_unsent();
  CHECK(sync_begin(T0 + 130));
  size_t n = fixture("plan-null", BYTES);
  js_link(L.batch, LINK_OK, 7);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY && L.plan_ok);
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w1") == 0 && is_done(0, 1));  // the old plan kept
  CHECK(stored_is("plan-active"));
  CHECK(js_ack(L.batch, "pb-3,pb-4,pb-5") == LK_ACK && SETTLED == 3 && M.h.sent == M.h.end);
}

TEST(pick_answer_takes_template_only) {
  on_active();
  uint8_t acked = M.plan.n_acked;
  CHECK(pick_begin(T0));
  size_t n = fixture("plan-other", BYTES);
  static CoreWorkout T;
  CHECK(core_plan_decode_template(BYTES, n, &T));
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == (LK_PLAN_READY | LK_DONE));
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w1") == 0 && M.plan.n_acked == acked);
  CHECK(strcmp(M.plan.template_.name, T.name) == 0);
  CHECK(stored_is("plan-active"));
  CHECK(core_own_load(FP, "", TMP, sizeof TMP) == n);
}

TEST(cancelled_pick_ignores_late_parts) {
  on_active();
  char name[CORE_NAME_LEN];
  strcpy(name, M.plan.template_.name);
  CHECK(pick_begin(T0));
  size_t n = fixture("plan-other", BYTES);
  js_link(L.batch, LINK_OK, 7);
  CHECK(js_part(L.batch, 0, 2, BYTES, 400) == 0);
  core_link_cancel(&L);  // Back on "Asking your phone…"
  CHECK(js_part(L.batch, 1, 2, BYTES + 400, n - 400) == 0);
  CHECK(strcmp(M.plan.template_.name, name) == 0 && core_own_load(FP, "", TMP, sizeof TMP) == 0);
}

TEST(plan_of_other_pairing_not_installed) {
  three_unsent();
  CHECK(sync_begin(T0 + 130));
  size_t n = fixture("plan-newer", BYTES);
  BYTES[2] = 9;
  reseal(BYTES, n);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY && !L.plan_ok);
  CHECK(stored_is("plan-active") && row(0, 1)->w == 6000);
  uint32_t sent = M.h.sent;
  CHECK(js_ack(L.batch, "pb-3") == LK_ACK && SETTLED == 0 && M.h.sent == sent);
}

TEST(plan_failure_settles_nothing) {
  for (int how = 0; how < 2; how++) {
    three_unsent();
    CHECK(sync_begin(T0 + 130));
    size_t n = fixture("plan-newer", BYTES);
    if (how == 0) {
      BYTES[30] ^= 1;  // the checksum fails
    } else {
      // the plan store's last write, the pointer, fails: counted on a copy of the storage first
      static FakeValue SAVED[FAKE_KEYS];
      memcpy(SAVED, FAKE, sizeof FAKE);
      int before = fake_writes;
      CHECK(core_plan_store(FP, BYTES, n, fake_there(KEY_PLAN_PTR)));
      int writes = fake_writes - before;
      memcpy(FAKE, SAVED, sizeof FAKE);
      fake_fail_once = fake_writes + writes;
    }
    js_link(L.batch, LINK_OK, 7);
    CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY && !L.plan_ok);
    fake_fail_once = 0;
    CHECK(stored_is("plan-active") && strcmp(M.plan.workout.id, "w1") == 0 && row(0, 1)->w == 6000);
    uint32_t sent = M.h.sent;
    CHECK(js_ack(L.batch, "pb-3") == LK_ACK && SETTLED == 0 && M.h.sent == sent);
    launch();
    CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w1") == 0);
  }
}

TEST(tick_during_exchange_not_settled) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);       // pb-3
  CHECK(tick(1, 0, SIDE_NONE, 6000, 8, T0 + 60) == OB_OK);  // pb-4
  CHECK(sync_begin(T0 + 70) && L.sent_n == 2);
  CHECK(tick(2, 0, SIDE_NONE, 6000, 8, T0 + 80) == OB_OK);  // pb-5, during the exchange
  size_t n = fixture("plan-active", BYTES);
  js_link(L.batch, LINK_OK, 7);
  js_plan(L.batch, BYTES, n);
  CHECK(js_ack(L.batch, "pb-3,pb-4,pb-5") == LK_ACK && SETTLED == 2);
  CHECK(M.h.end - M.h.sent == 1);
}


// --- Task 6 review

// A pick answered for pairing 7 while the watch took pairing 9: the old account's routine is not saved.
TEST(pick_reply_after_repair_not_taken) {
  on_active();
  char name[CORE_NAME_LEN];
  strcpy(name, M.plan.template_.name);
  CHECK(pick_begin(T0));
  size_t n = fixture("plan-other", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_part(L.batch, 0, 2, BYTES, 400) == 0);
  CHECK(core_pair_heard(FP, &M.h, &M.ss, 9) == PAIR_ADOPTED);  // nothing unsent: taken at once
  js_part(L.batch, 1, 2, BYTES + 400, n - 400);
  CHECK(core_own_load(FP, "", TMP, sizeof TMP) == 0);
  CHECK(strcmp(M.plan.template_.name, name) == 0);
}

// The same for a sync's plan: the old account's plan is not stored.
TEST(sync_plan_after_repair_not_installed) {
  on_active();
  CHECK(sync_begin(T0));
  size_t n = fixture("plan-newer", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_part(L.batch, 0, 2, BYTES, 1000) == 0);
  CHECK(core_pair_heard(FP, &M.h, &M.ss, 9) == PAIR_ADOPTED);
  js_part(L.batch, 1, 2, BYTES + 1000, n - 1000);
  CHECK(stored_is("plan-active") && !L.plan_ok);
}

// An ACK that comes once the pairing question is up settles nothing: the question still offers all.
TEST(ack_after_prompt_settles_nothing) {
  three_unsent();
  CHECK(sync_begin(T0 + 130));
  size_t n = fixture("plan-active", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  CHECK(core_pair_heard(FP, &M.h, &M.ss, 9) == PAIR_PROMPT);
  js_ack(L.batch, "pb-3,pb-4,pb-5");
  CHECK(SETTLED <= 0 && M.h.end - M.h.sent == 3);
}

// The page applied pb-3, its ACK was lost, the owner unticked it on the phone, and the write marking
// it confirmed failed. The stored plan's evidence is used before the next exchange, whose snapshot no
// longer lists pb-3: the untick stands.
TEST(failed_confirm_retried_before_next_exchange) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
  fake_fail_key = (int)(KEY_EVENTS + (M.h.end - 1) % CORE_OUTBOX_MAX);
  CHECK(install("plan-untick") == 0);
  CHECK(fake_fail_key < 0);  // that write did fail
  CHECK(sync_begin(T0 + 60));
  CHECK(!is_done(0, 1));
  size_t n = fixture("plan-untick-later", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  CHECK(js_ack(L.batch, "pb-3") == LK_ACK && SETTLED == 1);
  CHECK(!is_done(0, 1));
  launch();
  CHECK(!is_done(0, 1));
}

// Task 10a (Codex brief R1): the same, with the stored plan's reconcile short of memory for three
// syncs first. No exchange starts and the stored plan (the evidence) stays until it can be read.
static void short_of_memory_three_syncs(uint32_t now) {
  uint32_t ptr[2], after[2];
  CHECK(FP->read(KEY_PLAN_PTR, ptr, sizeof ptr) == (int)sizeof ptr);
  NO_MEMORY = 3;
  for (int k = 0; k < 3; k++) CHECK(!sync_begin(now + (uint32_t)k));
  CHECK(M.unconfirmed && NO_MEMORY == 0);
  CHECK(FP->read(KEY_PLAN_PTR, after, sizeof after) == (int)sizeof after && memcmp(ptr, after, sizeof ptr) == 0);
}

TEST(untick_evidence_kept_through_a_memory_shortage) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
  fake_fail_key = (int)(KEY_EVENTS + (M.h.end - 1) % CORE_OUTBOX_MAX);
  CHECK(install("plan-untick") == 0);
  CHECK(M.unconfirmed);
  short_of_memory_three_syncs(T0 + 50);
  CHECK(sync_begin(T0 + 60));
  CHECK(!is_done(0, 1));
  size_t n = fixture("plan-untick-later", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  CHECK(js_ack(L.batch, "pb-3") == LK_ACK && SETTLED == 1);
  CHECK(!is_done(0, 1));
  launch();
  CHECK(!is_done(0, 1));
}

TEST(adoption_evidence_kept_through_a_memory_shortage) {
  fake_reset();
  launch();
  CHECK(install("plan-asleep") == 0);
  CHECK(start(T0) == OB_OK);
  CHECK(tick(0, 1, SIDE_NONE, 4000, 10, T0 + 60) == OB_OK);
  CHECK(core_outbox_settle(FP, &M.h, 2));
  fake_fail_key = KEY_SESSION;
  install("plan-started");
  CHECK(M.unconfirmed);
  short_of_memory_three_syncs(T0 + 100);
  CHECK(sync_begin(T0 + 120));
  size_t n = fixture("plan-other", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
  launch();
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
}

// The phone discarded the watch's Start (plan-gone lists it); the write of the ended ring failed, and
// the stored plan is the only evidence. Short of memory meanwhile; once it reads, the discard is kept
// even though the next plan no longer lists it.
TEST(discard_evidence_kept_through_a_memory_shortage) {
  fake_reset();
  launch();
  CHECK(install("plan-asleep") == 0);
  CHECK(start(T0) == OB_OK);  // watch-pb-1
  fake_fail_key = KEY_SESSION;
  install("plan-gone");
  CHECK(M.unconfirmed);
  short_of_memory_three_syncs(T0 + 100);
  CHECK(sync_begin(T0 + 120));
  CHECK(!core_live_running(M.live));
  size_t n = fixture("plan-asleep", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  CHECK(!core_live_running(M.live));
  launch();
  CHECK(!core_live_running(M.live));
}

// The phone took the watch's Start, but saving that failed; the next snapshot shows another workout.
// The Start is not rebuilt.
TEST(failed_adoption_save_retried_before_next_exchange) {
  fake_reset();
  launch();
  CHECK(install("plan-asleep") == 0);
  CHECK(start(T0) == OB_OK);
  CHECK(tick(0, 1, SIDE_NONE, 4000, 10, T0 + 60) == OB_OK);
  CHECK(core_outbox_settle(FP, &M.h, 2));
  fake_fail_key = KEY_SESSION;
  install("plan-started");
  CHECK(fake_fail_key < 0);
  CHECK(sync_begin(T0 + 120));
  size_t n = fixture("plan-other", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
  launch();
  CHECK(M.live == LIVE_PHONE && strcmp(M.plan.workout.id, "w2") == 0);
}

// The page took the watch's Start (its ACK lost) and the owner discarded it on the phone. Once the
// discard has left the phone's list, the watch still does not rebuild it.
TEST(discarded_start_stays_ended) {
  fake_reset();
  launch();
  CHECK(install("plan-asleep") == 0);
  CHECK(start(T0) == OB_OK);  // watch-pb-1
  install("plan-gone");
  CHECK(!core_live_running(M.live));
  install("plan-asleep");
  CHECK(!core_live_running(M.live));
  launch();
  CHECK(!core_live_running(M.live));
}

// finish_stays_ended_through_confirm with no relaunch between: the ring the failed save lost is
// stored before the confirm lets the Finish go, at every cut.
TEST(finish_ring_saved_before_confirm_lets_go) {
  int last = 0;
  for (int k = 1; k < 100; k++) {
    on_active();
    CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
    fake_fail_once = fake_writes + 3;                    // the Finish's session write fails
    CHECK(finish(T0 + 60) == OB_OK);                     // pb-4
    fake_fail_once = 0;
    CHECK(core_outbox_settle(FP, &M.h, 2));
    fake_cut_at = fake_writes + k;
    install("plan-stale");
    bool whole = fake_writes < fake_cut_at;
    fake_cut_at = 0;
    launch();
    CHECK(!core_live_running(M.live));
    if (whole) { last = k; break; }
  }
  CHECK(last > 2);
}

// The app closed during exchange N; after the relaunch, N's late answer is ignored while N+1 assembles.
TEST(relaunch_then_late_answer_ignored) {
  on_active();
  CHECK(tick(0, 1, SIDE_NONE, 6000, 8, T0) == OB_OK);  // pb-3
  CHECK(sync_begin(T0));
  uint32_t b1 = L.batch;
  launch();
  memset(&L, 0, sizeof L);
  CHECK(sync_begin(T0 + 40) && L.batch == b1 + 1);
  CHECK(fixture("plan-newer", BYTES) > 1000);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_part(L.batch, 0, 2, BYTES, 1000) == 0);
  static uint8_t OLD[CORE_PLAN_MAX + 16];
  size_t no = fixture("plan-untick", OLD);
  uint32_t sent = M.h.sent;
  CHECK(js_link(b1, LINK_OK, 7) == 0);
  CHECK(js_plan(b1, OLD, no) == 0);
  CHECK(js_ack(b1, "pb-3") == 0);
  CHECK(L.active && L.next == 1 && L.len == 1000 && M.h.sent == sent && stored_is("plan-active"));
}

// The ACK's header write fails: the next exchange sends the same ids again.
TEST(failed_settle_write_resends_same_ids) {
  three_unsent();
  CHECK(sync_begin(T0 + 130));
  size_t n = fixture("plan-active", BYTES);
  CHECK(js_link(L.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(js_plan(L.batch, BYTES, n) == LK_PLAN_READY);
  fake_fail_key = KEY_OUTBOX;
  CHECK(js_ack(L.batch, "pb-3,pb-4,pb-5") == LK_ACK && SETTLED == 3);
  CHECK(fake_fail_key < 0 && M.h.end - M.h.sent == 3);
  CHECK(sync_begin(T0 + 200) && L.sent_n == 3 && strcmp(L.sent_ids[0], "pb-3") == 0);
  launch();
  CHECK(M.h.end - M.h.sent == 3);
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  RUN(offline_start_ticks_survive_cuts);
  RUN(offline_run_retries_one_failed_write);
  RUN(adoption_survives_cuts);
  RUN(finish_stays_ended_through_confirm);
  RUN(lost_ack_then_untick_respected);
  RUN(repair_with_active_old_plan);
  RUN(stale_start_left_by_discard);
  RUN(own_workout_kept_while_start_unconfirmed);
  RUN(repeated_exercise_rows_separate);
  RUN(sides_kept_apart);
  RUN(newer_phone_edit_wins);
  RUN(untick_on_phone_sticks);
  RUN(phone_ends_workout_detected);
  RUN(pairing_change_prompts_then_sends);
  RUN(lost_reply_then_retry_settles_exactly);
  RUN(stale_answer_ignored_during_next);
  RUN(ack_prefix_only);
  RUN(empty_ack_settles_nothing);
  RUN(repeated_ack_settles_once);
  RUN(no_snapshot_still_settles);
  RUN(pick_answer_takes_template_only);
  RUN(cancelled_pick_ignores_late_parts);
  RUN(plan_of_other_pairing_not_installed);
  RUN(plan_failure_settles_nothing);
  RUN(tick_during_exchange_not_settled);
  RUN(pick_reply_after_repair_not_taken);
  RUN(sync_plan_after_repair_not_installed);
  RUN(ack_after_prompt_settles_nothing);
  RUN(failed_confirm_retried_before_next_exchange);
  RUN(failed_adoption_save_retried_before_next_exchange);
  RUN(discarded_start_stays_ended);
  RUN(untick_evidence_kept_through_a_memory_shortage);
  RUN(adoption_evidence_kept_through_a_memory_shortage);
  RUN(discard_evidence_kept_through_a_memory_shortage);
  RUN(finish_ring_saved_before_confirm_lets_go);
  RUN(relaunch_then_late_answer_ignored);
  RUN(failed_settle_write_resends_same_ids);
  printf("%d failed\n", failures);
  return failures ? 1 : 0;
}

// app.c: the app's state and everything that changes it: launch, logging, the exchange with the
// phone half, pairing. The rules live in core.c; this file calls them in the order they need and
// talks to the Pebble's services.
#include <pebble.h>
#include "app.h"
#include "link.h"
#include "store.h"
#include "ui.h"
#include "hr.h"
#ifdef OG_DEMO
#include "demo_plan.h"
#endif

#define SYNC_EVERY_MS 15000  // an exchange every 15 s while the app is open

static App s_app;
static CoreBlockRam s_blk;      // this launch's look at the watched outbox slot (Task 10c)
static uint8_t *s_buf;            // where the plan's parts are put together, while an exchange needs it
static AppTimer *s_every, *s_expiry, *s_next;
static AppTimer *s_pick_timer;  // a pick gives up 30 s after it was chosen (the plan, Task 8)
// The rest (Task 9): its timer is the app's, not the Rest screen's, so a rest under Hold or the menu
// still warns and ends (brief 20).
static AppTimer *s_rest_timer;
static bool s_warned;           // the 10 s pulse was given for rest number s_warned_gen
static uint32_t s_warned_gen;
static bool s_rest_unsaved;     // a rest kept only in memory (its save failed): no alarm for it (brief 25)
static bool s_no_alarm;         // the alarm for the rest was refused: "No alarm outside the app"
static const CoreWorkout *s_start_tmpl;   // while a Start is recorded: its template, already in memory
static const char *s_start_wid;
// The own template's bytes read once, while a plan is shown or the stored plan reloaded: the replay
// takes them from here, so no later read can fail halfway through it (Task 7 fixes review R5).
static struct {
  bool on;
  uint8_t *bytes;  // NULL: nothing stored in the slot
  uint32_t len;
  char wid[CORE_WID_LEN];
} s_own;

App *app_get(void) { return &s_app; }

// PEBBLE: time_ms gives the wall clock in seconds and the milliseconds past it.
static uint32_t now_s(uint16_t *ms) {
  time_t t;
  uint16_t m = time_ms(&t, NULL);
  if (ms) *ms = m;
  return (uint32_t)t;
}

static void note(const char *text) {
  snprintf(s_app.note, sizeof s_app.note, "%s", text);
}

// PEBBLE: memory is the scarce thing (about 125 KB for everything). The plan is ~38 KB; plan bytes up
// to 40 KB are borrowed only while they are needed and given back at once.
static void heap_log(const char *when) {
  APP_LOG(APP_LOG_LEVEL_INFO, "heap free %d (%s)", (int)heap_bytes_free(), when);
}

static void free_buf(void) {
  free(s_buf);
  s_buf = NULL;
  s_app.link.buf = NULL;
}

// The template a watch Start was built from: the Start's own while it is being recorded, else the
// saved one that own_read() put in memory for a replay (reconcile, a plan's install). `ctx` is unused.
static bool own_tmpl(const char *wid, CoreWorkout *out, void *ctx) {
  (void)ctx;
  // the Start being recorded: its template is in memory already, no 40 KB needed (review R5)
  if (s_start_tmpl && strcmp(wid, s_start_wid) == 0) {
    if (out != s_start_tmpl) *out = *s_start_tmpl;
    return true;
  }
  if (s_own.on) return s_own.bytes && strcmp(wid, s_own.wid) == 0 && core_plan_decode_template(s_own.bytes, s_own.len, out);
  return false;  // every reconstruction runs with one of the two in memory (Task 10b, Codex N)
}

static void own_drop(void) {
  free(s_own.bytes);
  memset(&s_own, 0, sizeof s_own);
}

// The own template read for a replay: false when it is stored but can't be had (no memory for its
// few KB, a key that exists but did not read, bytes that do not hold together).
static bool own_read(void) {
  own_drop();
  s_own.on = true;
  char wid[CORE_WID_LEN];
  uint32_t len = 0;
  int r = core_own_info(&STORE, wid, &len);
  if (r < 0) return !persist_exists(KEY_OWN_PTR);  // PEBBLE: an existing key that reads as absent failed
  if (r == 0 || len == 0) return true;
  uint8_t *b = malloc(len);
  if (!b) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "no memory for the own template, %d asked, %d free", (int)len,
            (int)heap_bytes_free());
    return false;
  }
  if (core_own_load(&STORE, wid, b, len) != len || !core_plan_decode_template(b, len, NULL)) {
    free(b);
    return false;
  }
  s_own.bytes = b;
  s_own.len = len;
  snprintf(s_own.wid, sizeof s_own.wid, "%s", wid);
  return true;
}

// A routine picked on the watch waits in the own-template slot until Start: shown as the template
// again over whatever the last sync's plan says is today's. Only this pairing's pick (core_own_pick).
// A claim whose Start never got in is a pick still: read under the claim's wid, which the next Start
// is given again, and made a pick again when that can be written (Task 7 fixes review R3).
static bool restore_picked(void) {
  CorePlan *p = s_app.plan;
  char wid[CORE_WID_LEN];
  if (!core_own_pick(&STORE, &s_app.h, wid) || !own_tmpl(wid, &p->template_, NULL)) return false;
  if (wid[0] && !core_own_unclaim_unstarted(&STORE, &s_app.h)) APP_LOG(APP_LOG_LEVEL_WARNING, "pick still claimed");
  p->flags |= PLAN_HAS_TEMPLATE;
  return true;
}

static void count_waiting(void) {
  core_outbox_counts(&STORE, &s_app.h, &s_app.unsent_sets, &s_app.unsent_other, &s_app.accepted);
}

static bool session_save(void);
// Task 11: the heart-rate sensor sampled while a workout is live (own or the phone's), not otherwise.
// Not while the app closes: a rest that runs out on the way out redraws through here (review R1).
static bool s_closing;
static bool s_hr_resting;  // a rest was on at the last look: its end starts the next set's readings
static CoreDone s_hr_sets;  // the done marks at the last look: any change (here or on the phone) is a set's end
// Looked at by every reading (hr.c), every redraw and a set's log, so a boundary is found within one
// reading of it (Task 11 r2 R2).
void app_hr_boundary(void) {
  CoreSession *ss = &s_app.ss;
  // past its end counts as over, its timer not yet run (r2 R2)
  bool resting = core_rest_paused(ss) || (core_rest_running(ss) && now_s(NULL) < ss->rest_end);
  bool live = s_app.plan && core_live_running(s_app.live);
  CoreDone sets;  // warm-ups and each side too (r3), compared mark by mark (r4)
  if (live) core_done_marks(&s_app.plan->workout, &sets);
  else memset(&sets, 0, sizeof sets);
  // a rest ended however it ended (run out, skipped, Down, on the phone), or a set done with no rest
  // after it (on the phone): what was read before is no next set's (R2)
  if ((s_hr_resting && !resting) || memcmp(&sets, &s_hr_sets, sizeof sets) != 0) hr_set_begin();
  s_hr_resting = resting;
  s_hr_sets = sets;
}
static void hr_follow(void) {
  if (s_closing) return;
  bool live = s_app.plan && core_live_running(s_app.live);
  if (live && !hr_workout_on()) hr_workout_start();
  else if (!live && (hr_workout_on() || hr_pending())) hr_workout_stop();  // a refused reset again (R4)
  app_hr_boundary();
}
void app_changed(void) {
  count_waiting();
  // the watched outbox slot read well (the counts read it too): the watch ends now, saved (10c code R2)
  if (core_block_settle(&s_app.ss) && !session_save()) APP_LOG(APP_LOG_LEVEL_WARNING, "watch end not saved");
  hr_follow();
  ui_refresh();
}

// The stored plan decoded, the outbox confirmed against it, the overlay: at launch, and again before
// an exchange while the last confirm could not write.
// Short of memory, or a Start's template unreadable: nothing is changed, and it is done again before
// the next exchange (review R5). A pick stays picked meanwhile, so it is put back then.
static void after_replace(const char *old, const CoreSummary *sum, int transition, uint32_t was);
// Task 10a: the plan buffer is the stored plan's own length (core_plan_len, by the pointer rules
// core_reconcile keeps), never CORE_PLAN_MAX: the watch's heap is fixed, so a shortage would never pass
// and no exchange would ever start (2026-12-24). The own template is read first, since it is held
// across the overlay; the plan's buffer is taken last and given back first.
static bool s_quiet_end;  // a skip's reconcile under way: a vanished workout shows no summary (after_skip)
static bool reconcile(void) {
  bool stored = persist_exists(KEY_PLAN_PTR);
  uint32_t len = 0;
  int pl = core_plan_len(&STORE, stored, &len);
  if (pl < 0) {  // there, not read: nothing changes, read again later (not a second read that may differ)
    s_app.unconfirmed = true;
    return false;
  }
  uint8_t *buf = NULL;  // no plan (0): no buffer, and core_reconcile reads no plan
  if (!own_read()) {
    own_drop();
    s_app.unconfirmed = true;
    return false;
  }
  if (pl > 0 && !(buf = malloc(len))) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "reconcile: no memory for the plan, %d asked, %d free", (int)len,
            (int)heap_bytes_free());
    own_drop();
    s_app.unconfirmed = true;
    return false;
  }
  char old[CORE_WID_LEN] = "";  // the workout it may replace, and its summary, taken first (brief 6)
  CoreSummary sum;
  memset(&sum, 0, sizeof sum);
  if (core_live_running(s_app.live)) {
    snprintf(old, sizeof old, "%s", s_app.plan->workout.id);
    sum = core_summary(&s_app.plan->workout, now_s(NULL), &s_app.ss);
  }
  uint32_t was = s_app.ss.wid_hash;
  bool ok = core_reconcile(&STORE, &s_app.h, &s_app.ss, s_app.plan, &s_app.live, buf, buf ? len : 0, own_tmpl, NULL,
                           stored);
  s_app.unconfirmed = !ok;
  after_replace(old, &sum, core_plan_transition(old, s_app.plan, s_app.live, &s_app.ss), was);
  if (ok) s_quiet_end = false;  // a skip's reconcile done, however many tries it took (10c code r2 R5)
  // the stored plan's template is today's: a pick waiting for Start goes back over it (review R2)
  if (s_app.picked) s_app.picked = !core_live_running(s_app.live) && restore_picked();
  own_drop();
  free(buf);
  return ok;
}

// After a record was skipped (Task 10c): the live workout worked out again from the stored plan and
// the outbox, as after a reconcile (a skipped Start's own workout goes, its rest with it), whatever
// the step that skipped it did next.
// No summary comes of it: a vanished own workout was not ended on the phone (10c code R5). False when
// the reconcile could not be done: no exchange then (code R6), it is done first next time.
// Kept until a reconcile is done: a failed one is retried before the next exchange (r2 R5).
static bool after_skip(void) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "a record that could not go was skipped (%d)", (int)s_app.ss.skipped_n);
  s_quiet_end = true;
  bool ok = reconcile();
  if (!ok) APP_LOG(APP_LOG_LEVEL_WARNING, "after a skip: confirm again before the next exchange");
  app_rest_follow();
  app_changed();
  return ok;
}

bool app_has_plan(void) {
  const CorePlan *p = s_app.plan;
  return p->pair != 0 && p->pair == s_app.h.pair &&
         ((p->flags & (PLAN_HAS_WORKOUT | PLAN_HAS_TEMPLATE | PLAN_HAS_READY)) || core_live_running(s_app.live));
}

bool app_needs_pairing(void) {
  return (s_app.js == LINK_UNPAIRED || s_app.h.pair == 0) && !app_has_plan() && !core_live_running(s_app.live);
}

// A fresh outbox: no events, never paired, a random id prefix so this watch's ids are its own.
static void fresh_header(CoreOutboxHeader *h) {
  memset(h, 0, sizeof *h);
  srand(now_s(NULL) ^ (uint32_t)heap_bytes_free());
  snprintf(h->prefix, sizeof h->prefix, "%04x%04x", rand() & 0xffff, rand() & 0xffff);
}

// --- Rest (Task 9; spec "Rest", brief points 10, 18-20, 24, 25)

static uint64_t now_ms(void) {
  uint16_t ms;
  uint32_t s = now_s(&ms);
  return (uint64_t)s * 1000 + ms;
}
uint64_t app_now_ms(void) { return now_ms(); }

static bool haptics(void) { return s_app.plan && (s_app.plan->settings & OPT_REST_HAPTICS); }
static bool rest_owned(void) { return core_rest_owned(&s_app.ss, &s_app.plan->workout, s_app.live); }
static bool session_save(void);

static void rest_tick(void *data);
// The warning set for a rest (its number), so a refresh inside the last 10 s still gives it (review T9 R1).
static bool s_warn_set;
static uint32_t s_warn_set_gen;
#define REST_TIMER_MAX_MS 3600000u  // PEBBLE: an AppTimer's delay is 32-bit ms (49 days): look again hourly
// The app's timer for the running rest: the 10 s pulse (once per rest number), then its end. While
// whose workout is live is not known (the replay put off), its tick does nothing (rest_tick).
static void rest_timer_arm(void) {
  if (s_rest_timer) app_timer_cancel(s_rest_timer);
  s_rest_timer = NULL;
  if (!core_rest_running(&s_app.ss) || !rest_owned()) return;
  uint64_t now = now_ms(), end = (uint64_t)s_app.ss.rest_end * 1000;
  uint32_t gen = s_app.ss.rest_gen;
  bool warned = s_warned && s_warned_gen == gen;
  bool owed = !warned && s_warn_set && s_warn_set_gen == gen && now < end;  // its time came meanwhile
  bool warn = !warned && (end > now + 10000 || owed);
  uint64_t at = !warn ? end : owed && end <= now + 10000 ? now : end - 10000;
  uint64_t delay = at > now ? at - now : 0;
  if (warn) {  // owed from now on, even if the look below comes late, inside the last 10 s (round 2)
    s_warn_set = true;
    s_warn_set_gen = gen;
  }
  if (delay > REST_TIMER_MAX_MS) {
    delay = REST_TIMER_MAX_MS;
    warn = false;
  }
  s_rest_timer = app_timer_register((uint32_t)delay, rest_tick, warn ? (void *)1 : NULL);
}

// PEBBLE: a wakeup starts the app at a time, even when it is closed. An app may not have two within
// a minute of each other (pebble.h wakeup_schedule), so any other of ours goes first; the cookie is
// the rest's number, so an alarm for an earlier rest ends nothing. Only a rest in storage is armed:
// a launch must be able to recognise it (brief 25).
static void rest_arm(void) {
  // while whose workout is live is not known, no alarm is touched: the settle after the replay puts
  // it right (brief 24, review T9 round 2)
  if (s_app.unconfirmed) {
    rest_timer_arm();
    return;
  }
  wakeup_cancel_all();
  int32_t had = s_app.ss.wakeup_id;
  s_app.ss.wakeup_id = -1;
  s_no_alarm = false;
  if (core_rest_running(&s_app.ss) && rest_owned() && !s_rest_unsaved) {
    WakeupId id = wakeup_schedule((time_t)s_app.ss.rest_end, (int32_t)s_app.ss.rest_gen, false);
    if (id >= 0) s_app.ss.wakeup_id = id;
    else s_no_alarm = true;
    APP_LOG(APP_LOG_LEVEL_INFO, "rest %d: alarm %d at %d", (int)s_app.ss.rest_gen, (int)id, (int)s_app.ss.rest_end);
  }
  // its id kept for the next launch; not kept: that launch schedules it again (brief 18)
  if (s_app.ss.wakeup_id != had && !core_session_save(&STORE, &s_app.ss)) APP_LOG(APP_LOG_LEVEL_WARNING, "alarm id not saved");
  rest_timer_arm();
}

// Every save of the session: a rest kept only in memory is in storage now, so it gets its alarm.
static bool session_save(void) {
  if (!core_session_save(&STORE, &s_app.ss)) return false;
  if (s_rest_unsaved) {
    s_rest_unsaved = false;
    rest_arm();
  }
  return true;
}

// The one way a rest ends at its time: the app's timer, a wakeup while open, a launch by the wakeup.
// The alarm goes first, then the save, then the buzz: no alarm is left to bring the app back for it,
// and a failed save leaves a rest past its end, which the next launch ends silently (brief 19).
static bool s_woke;
static uint32_t s_woke_wid;
// `woke`: ended by its own wakeup, so the app opens on the next set; set before the screens redraw.
static bool rest_expire(int32_t cookie, bool buzz, bool woke) {
  if (!s_app.plan || !core_rest_expire(&s_app.ss, &s_app.plan->workout, s_app.live, cookie, now_s(NULL)))
    return false;
  wakeup_cancel_all();
  if (!session_save()) APP_LOG(APP_LOG_LEVEL_WARNING, "rest end not saved");
  if (s_rest_timer) app_timer_cancel(s_rest_timer);
  s_rest_timer = NULL;
  // the next set's readings start at the rest's end: a reading past it already did that, and is the
  // set's, so a timer that runs late does not clear it (Task 11 r3)
  app_hr_boundary();
  s_no_alarm = false;
  // PEBBLE: vibes_double_pulse is two short buzzes; only when the phone's rest haptics are on
  if (buzz && haptics()) vibes_double_pulse();
  APP_LOG(APP_LOG_LEVEL_INFO, "rest over (%s)", buzz ? "buzz" : "silent");
  if (woke) {
    s_woke = true;
    s_woke_wid = s_app.ss.wid_hash;
  }
  app_changed();
  return true;
}
bool app_rest_expired(int32_t cookie, bool buzz) { return rest_expire(cookie, buzz, false); }

static void rest_tick(void *data) {
  s_rest_timer = NULL;
  if (s_app.unconfirmed) return;  // put right when the replay is done (rest_settle)
  if (data) {  // 10 s left
    s_warned = true;
    s_warned_gen = s_app.ss.rest_gen;
    if (haptics()) vibes_short_pulse();
    rest_timer_arm();
    return;
  }
  if (!app_rest_expired((int32_t)s_app.ss.rest_gen, true)) rest_timer_arm();  // the clock is behind: soon
}

// A wakeup that came while whose workout is live was not known: acted on once it is (review T9 R3).
static bool s_wake_held, s_launch_due;
static int32_t s_wake_cookie;
static uint32_t s_launch_at;  // the launch's time: a rest over by then ends silently (brief 19)

static void on_wakeup(WakeupId id, int32_t cookie) {
  APP_LOG(APP_LOG_LEVEL_INFO, "wakeup %d cookie %d", (int)id, (int)cookie);
  if (s_app.unconfirmed) {
    if (!s_wake_held || cookie == (int32_t)s_app.ss.rest_gen) {  // the rest's own is not replaced
      s_wake_held = true;
      s_wake_cookie = cookie;
    }
    return;
  }
  app_rest_expired(cookie, true);
}

// The rest and its alarm put right, at launch, at exit, and after the live workout may have changed:
// a rest not of the running live workout goes; one past its end ends silently (owner 2026-12-11); a
// running one keeps its own alarm when that is still there at its end, else gets one; no rest, no
// alarm. While the replay is put off (short of memory), whose workout is live is not known: nothing
// is touched until it is done (brief 24).
// `closing`: at exit. The first settle after a launch (put off with the replay) counts as the launch's:
// an overdue rest then ends silently, unless the launch (or a wakeup since) was its own alarm; with
// the app open it buzzes, as its timer would have (review T9 R1, R3).
static void rest_settle_at(bool closing) {
  if (s_app.unconfirmed || !s_app.plan) return;
  bool launch = s_launch_due;
  s_launch_due = false;
  CoreSession *ss = &s_app.ss;
  if ((core_rest_running(ss) || core_rest_paused(ss)) && !rest_owned()) {
    core_rest_clear(ss, 0);
    if (!session_save()) APP_LOG(APP_LOG_LEVEL_WARNING, "rest clear not saved");
  }
  if (s_wake_held) {
    s_wake_held = false;
    rest_expire(s_wake_cookie, true, true);
  }
  if (core_rest_running(ss) && now_s(NULL) >= ss->rest_end) {
    app_rest_expired((int32_t)ss->rest_gen, !((launch && ss->rest_end <= s_launch_at) || closing));
    return;
  }
  if (core_rest_running(ss)) {
    if (s_rest_unsaved) {
      session_save();  // armed once it is in storage
    } else {
      time_t at;
      if (ss->wakeup_id >= 0 && wakeup_query(ss->wakeup_id, &at) && (uint32_t)at == ss->rest_end) s_no_alarm = false;
      else rest_arm();
    }
    rest_timer_arm();
    return;
  }
  wakeup_cancel_all();
  if (ss->wakeup_id != -1) {
    ss->wakeup_id = -1;
    core_session_save(&STORE, ss);
  }
  rest_timer_arm();
}
static void rest_settle(void) { rest_settle_at(false); }

// A workout ended (here, or by a plan): its rest and alarm let go now, also while the last confirm
// still needs a retry, since the workout is known (Task 10 brief 4). A rest of another workout stays
// for rest_settle.
static void alarm_retire(void);
static void rest_retire(const char *wid) {
  CoreSession *ss = &s_app.ss;
  if (ss->wid_hash && ss->wid_hash == core_fnv(wid)) core_rest_clear(ss, 0);
  alarm_retire();
}
// No rest left: no alarm, and none to arm.
static void alarm_retire(void) {
  CoreSession *ss = &s_app.ss;
  if (core_rest_running(ss) || core_rest_paused(ss)) return;
  wakeup_cancel_all();
  ss->wakeup_id = -1;
  s_rest_unsaved = false;
  if (!session_save()) APP_LOG(APP_LOG_LEVEL_WARNING, "rest retire not saved");
  rest_timer_arm();
}

// Is `wid` among the workouts the plan says the phone discarded?
static bool discarded_on_phone(const CorePlan *p, const char *wid) {
  for (int i = 0; i < p->n_discarded && i < CORE_MAX_DISCARDED; i++)
    if (strcmp(p->discarded[i], wid) == 0) return true;
  return false;
}

// A plan replaced the live workout `old` (its summary `sum`, taken before): ended on the phone
// (transition 1) shows that summary once, for this pairing; a discard there shows none. Either way
// an ended workout's rest, alarm and heart rate stop. `was`: the session's workout before the plan; when
// the session has moved off it, its alarm goes too, also with no workout in memory (a relaunch: T10 R3).
static void after_replace(const char *old, const CoreSummary *sum, int transition, uint32_t was) {
  if (was && s_app.ss.wid_hash != was) alarm_retire();
  if (!old[0] || transition == 0) return;
  rest_retire(old);
  hr_workout_stop();
  if (transition != 1 || s_quiet_end || discarded_on_phone(s_app.plan, old)) return;
  s_app.shown.on = true;
  s_app.shown.here = false;
  s_app.shown.pair = s_app.h.pair;
  s_app.shown.wid = core_fnv(old);
  s_app.shown.sum = *sum;
}

// The phone's rest in the plan now, followed by its stamp (core_rest_follow); then rest_settle.
// Not saved: not followed (the next plan says it again).
void app_rest_follow(void) {
  if (s_app.unconfirmed || !s_app.plan) return;
  CoreSession was = s_app.ss;
  bool unsaved = s_rest_unsaved;  // a save arms it (session_save): not again here (round 2)
  int f = core_rest_follow(&s_app.plan->workout, s_app.live, &s_app.ss, now_ms());
  if (f != FOLLOW_NONE || was.rest_changed_ms != s_app.ss.rest_changed_ms) {
    if (!session_save()) {
      s_app.ss = was;  // not followed; what was there is still put right (an old workout's alarm: R2)
      rest_settle();
      app_hr_boundary();
      return;
    }
    APP_LOG(APP_LOG_LEVEL_INFO, "rest follows the phone: %d", f);
    if (f != FOLLOW_NONE && !unsaved) rest_arm();
  }
  rest_settle();
  app_hr_boundary();  // ended on the phone: the readings since are the next set's (Task 11 review R2)
}

// A rest change on the watch, already made in the session (`was`: the session before it): saved,
// then armed. Not saved: put back as it was, its alarm untouched (false); or, for the rest of a set
// just logged (`keep`), kept in memory, with the app open only (brief 10).
bool app_rest_commit(const CoreSession *was, bool keep) {
  bool unsaved = s_rest_unsaved;
  if (session_save()) {
    if (!unsaved) rest_arm();  // else session_save armed it, as it is now (review T9 R4)
    return true;
  }
  if (!keep) {
    s_app.ss = *was;
    return false;
  }
  s_rest_unsaved = true;
  rest_timer_arm();
  return true;
}

bool app_rest_no_alarm(void) { return s_no_alarm || s_rest_unsaved; }

bool app_rest_take_woke(void) {
  bool w = s_woke && s_woke_wid == s_app.ss.wid_hash;  // its own workout still (round 2)
  s_woke = false;
  return w;
}

static void every(void *data) {
  s_every = app_timer_register(SYNC_EVERY_MS, every, NULL);
  app_sync();
}

int app_init(void) {
  // the launch's time, before any of its work: a rest still running now is not ended silently by the
  // launch's check, even if that work takes it past its end (review T9 round 3)
  s_launch_at = now_s(NULL);
  s_closing = s_hr_resting = s_quiet_end = false;  // a launch (the statics of a close on the computer's tests too)
  memset(&s_hr_sets, 0, sizeof s_hr_sets);
  hr_init();  // a sample period the last run left on is given back at the first look (Task 11 review R4)
  // a launch that stops here gives it back now: main.c's error screen never reaches app_deinit (r2 R4)
  if (!store_init()) {
    hr_workout_stop();
    return APP_NO_STORAGE;
  }
  // PEBBLE: malloc'd, not a global: a 38 KB global would be counted against the app's size at load.
  s_app.plan = malloc(sizeof(CorePlan));
  if (!s_app.plan) {
    hr_workout_stop();
    return APP_NO_MEMORY;
  }
  memset(s_app.plan, 0, sizeof(CorePlan));
  s_app.js = -1;
  if (!core_outbox_load(&STORE, &s_app.h)) {
    fresh_header(&s_app.h);
    if (!core_outbox_save(&STORE, &s_app.h)) APP_LOG(APP_LOG_LEVEL_ERROR, "outbox header not saved");
  }
  if (!core_session_load(&STORE, &s_app.ss)) memset(&s_app.ss, 0, sizeof s_app.ss);
  // Task 10c: this launch counted (an unreadable record is skipped only across a restart), and this
  // launch's look at the watched slot starts empty; a good read of it anywhere marks it.
  s_app.ss.launches++;
  if (!session_save()) APP_LOG(APP_LOG_LEVEL_WARNING, "launch count not saved");
  s_blk.pos = s_app.ss.blk_since ? s_app.ss.blk_pos : UINT32_MAX;
  s_blk.first = 0;
  s_blk.ok = false;
  core_block_observe(&s_blk);
#ifdef OG_DEMO
  // The demo plan (snap-active, pairing 7) when no plan is stored: the screens without a phone. (A
  // load into a small probe always failed for a real plan, so it overwrote one: Task 7 review N.)
  if (!persist_exists(KEY_PLAN_PTR) && core_plan_store(&STORE, DEMO_PLAN, sizeof DEMO_PLAN, false))
    core_pair_heard(&STORE, &s_app.h, &s_app.ss, 7);
#endif
  s_app.picked = true;  // a pick from before the close, if there is one: reconcile puts it back
  if (!reconcile()) APP_LOG(APP_LOG_LEVEL_WARNING, "launch confirm incomplete: again before the next exchange");
  // PEBBLE: launch_reason says a wakeup started the app; its cookie names the rest it was for.
  WakeupId wid;
  int32_t cookie;
  s_launch_due = true;
  if (launch_reason() == APP_LAUNCH_WAKEUP && wakeup_get_launch_event(&wid, &cookie)) {
    APP_LOG(APP_LOG_LEVEL_INFO, "launched by wakeup %d cookie %d", (int)wid, (int)cookie);
    s_wake_held = true;  // acted on in the launch's settle, once the replay is done
    s_wake_cookie = cookie;
  }
  app_rest_follow();
  wakeup_service_subscribe(on_wakeup);
  count_waiting();
  heap_log("start");
  s_every = app_timer_register(SYNC_EVERY_MS, every, NULL);
  hr_follow();  // a workout running at launch: sampled from the start (Task 11)
  return APP_OK;
}

void app_deinit(void) {
  if (core_block_settle(&s_app.ss)) session_save();  // a good read of the watched slot, kept (10c)
  s_closing = true;  // sampling stays off from here (review R1)
  hr_workout_stop();  // PEBBLE: the sample period outlives the app unless set back (hr.c)
  rest_settle_at(true);  // the alarm for a rest still to come, before the app closes (brief 24, 25)
  if (s_rest_timer) app_timer_cancel(s_rest_timer);
  s_rest_timer = NULL;
  if (s_every) app_timer_cancel(s_every);
  if (s_expiry) app_timer_cancel(s_expiry);
  if (s_next) app_timer_cancel(s_next);
  if (s_pick_timer) app_timer_cancel(s_pick_timer);
  free_buf();
  free(s_app.plan);
  s_app.plan = NULL;
}

// --- Logging

int app_record(CoreEvent *ev) {
  int r = app_record_quiet(ev);
  if (r != OB_OK) return r;
  app_sync();
  app_changed();
  return OB_OK;
}

// The event kept and applied, nothing else: no sync, no screen change, so the caller can finish
// what follows from it on the workout it acted on (review T8 R4).
int app_record_quiet(CoreEvent *ev) {
  // A pick read under a claim must be a pick again before another event moves the id the claim is
  // known by, whether or not the pick is shown now (a phone workout runs over it) (Task 7 fixes
  // review R3).
  // PEBBLE: a pointer that exists but did not read could be such a claim: the event waits.
  if (ev->type != EV_START && !core_own_unclaim_unstarted(&STORE, &s_app.h) && persist_exists(KEY_OWN_PTR))
    return OB_FAIL;
  int r = core_outbox_append(&STORE, &s_app.h, ev);
  if (r != OB_OK) return r;
  if (ev->type == EV_FINISH || ev->type == EV_DISCARD) core_mark_finished(&s_app.ss, ev->wid);
  s_app.live = core_apply_event(s_app.plan, s_app.live, ev, &s_app.ss, own_tmpl, NULL);
  // the in-memory template serves this one call only: the sync below may reload the plan, and its
  // replay must read the Start's saved template (Task 7 fixes review R2)
  s_start_tmpl = NULL;
  s_start_wid = NULL;
  if (ev->type == EV_START) core_session_for(&s_app.ss, ev->wid);
  // The event is what counts; a session that could not be saved is put right at the next launch.
  if (!session_save()) APP_LOG(APP_LOG_LEVEL_WARNING, "session not saved");
  rest_settle();  // a Start (or an end) moves the live workout: its rest and alarm with it
  return OB_OK;
}

int app_end(int type) {
  const CoreWorkout *w = &s_app.plan->workout;
  if (!core_live_running(s_app.live) || (type != EV_FINISH && type != EV_DISCARD)) return OB_FAIL;
  char wid[CORE_WID_LEN];
  snprintf(wid, sizeof wid, "%s", w->id);
  uint16_t ms;
  uint32_t at = now_s(&ms);
  CoreSummary sum = core_summary(w, at, &s_app.ss);  // as it was at the end
  CoreEvent ev;
  core_make_end_event(&ev, type, wid, at, ms);
  int r = app_record_quiet(&ev);
  if (r != OB_OK) return r;  // nothing changed: workout, rest, alarm and heart rate as they were
  rest_retire(wid);
  hr_workout_stop();
  if (type == EV_FINISH) {
    s_app.shown.on = true;
    s_app.shown.here = true;
    s_app.shown.pair = s_app.h.pair;
    s_app.shown.wid = core_fnv(wid);
    s_app.shown.sum = sum;
  }
  app_changed();  // the outcome up first (summary, or Start), then the sync (brief 4)
  app_sync();
  return OB_OK;
}


bool app_start(void) {
  CorePlan *p = s_app.plan;
  char own[CORE_WID_LEN];
  if (!(p->flags & PLAN_HAS_TEMPLATE) || !p->template_.rids[0] || core_live_running(s_app.live))
    return false;
  if (core_own_running(&STORE, &s_app.h, p, &s_app.ss, own)) return false;  // its template is still in use
  CoreOutboxHeader t = s_app.h;
  CoreEvent ev;
  core_assign_id(&t, &ev);  // the id the outbox gives next names the workout
  char wid[CORE_WID_LEN];
  snprintf(wid, sizeof wid, "watch-%s", ev.id);
  // the template's bytes go with the Start, so a relaunch can rebuild the workout
  bool kept = s_app.picked ? core_own_claim(&STORE, wid) : core_own_copy_active(&STORE, wid);
  if (!kept) {
    note("Couldn't save. Try again.");
    return false;
  }
  uint16_t ms;
  uint32_t at = now_s(&ms);
  core_make_start_event(&ev, wid, p->template_.rids, at, ms);
  s_start_tmpl = &p->template_;
  s_start_wid = wid;
  int r = app_record(&ev);
  s_start_tmpl = NULL;
  s_start_wid = NULL;
  if (r == OB_OK) s_app.picked = false;
  else note(r == OB_FULL ? "Watch is full. Open the Pebble app on your phone to sync." : "Couldn't save. Try again.");
  return r == OB_OK;
}

// --- The exchange

static void link_over(void);

static void on_expiry(void *data) {
  s_expiry = NULL;
  if (!s_app.link.active) return;
  if (!core_link_expired(&s_app.link, now_s(NULL))) {  // the clock moved: look again shortly
    s_expiry = app_timer_register(1000, on_expiry, NULL);
    return;
  }
  core_link_cancel(&s_app.link);
  note("No answer from your phone");
  link_over();
  app_changed();
}

static void start_pick(void);
static void next_sync(void *data) {
  if (data == NULL && s_next) app_timer_cancel(s_next);  // run now: the pending handoff is this one
  s_next = NULL;
  if (s_app.pick == PICK_WAITING) {  // a pick asked during the sync goes first
    start_pick();
    app_changed();  // asking, or failed: the screen says which (review T8 R7)
  } else {
    app_sync();
  }
}

// The exchange has ended, one way or another.
static void link_over(void) {
  free_buf();
  link_stop();
  if (s_expiry) {
    app_timer_cancel(s_expiry);
    s_expiry = NULL;
  }
  // a pick's exchange that ended with no answer taken: no phone, no answer, a failed send
  if (s_app.link.kind == XCH_PICK && s_app.pick == PICK_ASKING) s_app.pick = PICK_FAILED;
  if ((s_app.again || s_app.pick == PICK_WAITING) && !s_next)
    s_next = app_timer_register(200, next_sync, (void *)1);  // after this callback returns
  if (s_app.pick != PICK_WAITING) s_app.again = false;  // else the sync comes after the pick
}

static bool begin(bool pick) {
  if (s_app.link.active) {
    if (!pick) s_app.again = true;
    return false;
  }
  // PEBBLE: no Bluetooth link to the phone means no exchange: nothing is numbered or written for it.
  if (!connection_service_peek_pebble_app_connection()) {
    note("No phone in reach");
    return false;
  }
  if (s_app.unconfirmed) {  // the stored plan's evidence first (Task 6 review)
    if (!reconcile()) {
      note("Couldn't save. Try again.");
      app_changed();  // what it did show (a summary, another workout) reaches the screen (T10 R4)
      return false;
    }
    app_rest_follow();  // whose workout is live is known now: its rest and alarm (brief 24)
    app_changed();  // and the screens for it (Rest again), whether or not the exchange starts (round 3)
  }
  free_buf();
  uint32_t now = now_s(NULL);
  // A record that can never be sent, or one that has stayed unreadable, is skipped here, before the
  // exchange numbers anything (Task 10c); a skip means the live workout is worked out again.
  int blk = core_blocked_check(&STORE, &s_app.h, &s_app.ss, now);
  if ((blk & BLK_SKIPPED) && !after_skip()) return false;
  if (blk & BLK_HOLD) return false;  // a tombstone still at the front: drained at the next start (code R4)
  bool ok = pick ? core_link_begin_pick(&s_app.link, &s_app.ss, &STORE, &s_app.h, now)
                 : core_link_begin(&s_app.link, &s_app.ss, &STORE, &s_app.h, now);
  if (!ok) {
    note("Couldn't save. Try again.");
    return false;
  }
  if (s_expiry) app_timer_cancel(s_expiry);
  s_expiry = app_timer_register(CORE_LINK_SECONDS * 1000 + 500, on_expiry, NULL);
  return true;
}

void app_sync(void) {
  // a pick waiting for the link goes before any sync, the 15 s one too; the sync comes after it
  if (s_app.pick == PICK_WAITING && !s_app.link.active) {
    s_app.again = true;
    next_sync(NULL);
    return;
  }
  if (!begin(false)) return;
  s_app.again = false;
  link_send_sync();
  app_changed();
}

static void start_pick(void) {
  if (s_app.link.active) return;  // busy (a sync took the link first): it keeps waiting (r2 R7)
  if (!begin(true)) {
    s_app.pick = PICK_FAILED;
    return;
  }
  s_app.pick = PICK_ASKING;
  link_send_pick(s_app.pick_rids);
}

// 30 s after a pick was chosen it is over, waiting or asking: "Needs your phone".
static void pick_deadline(void *data) {
  s_pick_timer = NULL;
  if (s_app.pick != PICK_WAITING && s_app.pick != PICK_ASKING) return;
  if (s_app.pick == PICK_ASKING && s_app.link.active && s_app.link.kind == XCH_PICK) {
    core_link_cancel(&s_app.link);
    link_over();
  }
  s_app.pick = PICK_FAILED;
  s_app.pick_rids[0] = 0;
  app_changed();
}

// A pick belongs to the pairing it was chosen under: another one ends it (review T8 R6).
static void pick_drop(void) {
  if (s_app.pick == PICK_WAITING || s_app.pick == PICK_ASKING) s_app.pick = PICK_FAILED;
  s_app.pick_rids[0] = 0;
}

void app_pick(const char *rids) {
  snprintf(s_app.pick_rids, sizeof s_app.pick_rids, "%s", rids);
  if (s_pick_timer) app_timer_cancel(s_pick_timer);
  s_pick_timer = app_timer_register(30000, pick_deadline, NULL);
  if (s_app.link.active) s_app.pick = PICK_WAITING;  // after the exchange under way
  else start_pick();
  app_changed();
}

void app_pick_cancel(void) {
  // a pick's exchange ends with Back whatever became of the pick: one already dropped too (r3 R12)
  if (s_app.link.active && s_app.link.kind == XCH_PICK) {
    s_app.pick = PICK_IDLE;
    core_link_cancel(&s_app.link);
    link_over();
  }
  s_app.pick = PICK_IDLE;
  app_changed();
}

void app_pick_seen(void) {
  if (s_app.pick != PICK_WAITING && s_app.pick != PICK_ASKING) s_app.pick = PICK_IDLE;
}

bool app_save_session(void) { return session_save(); }

uint32_t app_now(uint16_t *ms) { return now_s(ms); }

void app_on_send_failed(uint32_t batch) {
  if (!s_app.link.active || s_app.link.batch != batch) return;
  core_link_cancel(&s_app.link);
  note("Needs your phone");
  link_over();
  app_changed();
}

// The phone half's status: in an exchange, or on its own (BATCH 0) when it starts or re-pairs.
static void on_status(int link, uint32_t pair) {
  s_app.js = link;
  if (link == LINK_UNPAIRED) pick_drop();  // nowhere to ask (r2 R6)
  if (link == LINK_OK && pair) app_on_pair(pair);
}

void app_on_pair(uint32_t pair) {
  if (pair != s_app.h.pair) {
    // Another pairing: nothing under way may be used for it (Task 6 review R5), even when the re-pair's
    // writes then fail (Task 10b R3). Its rest is the old pairing's: the alarm and the timer go first,
    // before anything is written (Doug 2026-12-24, option A: a re-pair that then fails has silenced the
    // current rest too).
    pick_drop();  // r2 R6
    if (s_app.link.active) {
      core_link_cancel(&s_app.link);
      link_over();
    }
    wakeup_cancel_all();
    if (s_rest_timer) app_timer_cancel(s_rest_timer);
    s_rest_timer = NULL;
  }
  // Another pairing drops what the watch had not sent (Doug 2026-12-24: "Always drop them"; no question).
  uint8_t skipped = s_app.ss.skip_gen;  // not the note's count, which stops at 99 (r2 R7)
  int r = core_pair_heard_at(&STORE, &s_app.h, &s_app.ss, pair, now_s(NULL));
  if (r != PAIR_ADOPTED && s_app.ss.skip_gen != skipped) after_skip();  // it skipped, then refused (10c)
  if (r == PAIR_FAIL) app_changed();  // the next status tries again
  if (r != PAIR_ADOPTED) return;
  // The old account's plan, own workout and events are not this one's: the overlay of a plan of another
  // pairing keeps nothing of it. The new account's plan comes with the next sync.
  s_app.live = core_overlay(s_app.plan, &STORE, &s_app.h, &s_app.ss, own_tmpl, NULL);
  core_session_for(&s_app.ss, core_live_running(s_app.live) ? s_app.plan->workout.id : "");
  s_app.picked = false;
  session_save();
  rest_settle();
  note("Paired. Syncing...");
  app_sync();
}

void app_on_plan(void) {
  CoreLink *l = &s_app.link;
  heap_log("plan assembled");
  switch (core_link_plan_use(l, &s_app.h)) {
    case USE_INSTALL: {
      CorePlan *p = s_app.plan;
      char old[CORE_WID_LEN] = "";
      CoreSummary ended;  // for "Ended on your phone", kept only once the plan is (review R4)
      memset(&ended, 0, sizeof ended);
      if (core_live_running(s_app.live)) {
        snprintf(old, sizeof old, "%s", p->workout.id);
        ended = core_summary(&p->workout, now_s(NULL), &s_app.ss);
      }
      // checked whole, then stored
      if (!core_plan_decode(l->buf, l->len, NULL) ||
          !core_plan_store(&STORE, l->buf, l->len, persist_exists(KEY_PLAN_PTR))) {
        free_buf();
        note("Couldn't save the plan");
        return;  // no plan_ok: the ACK settles nothing
      }
      // The own template is had before anything shown changes. Without it the plan stays stored but
      // not shown, nothing is settled, and it is shown before the next exchange; meanwhile no Start
      // of today's routine is offered, since Start would copy the stored plan's, not the one shown
      // (Task 7 fixes review R5, third round).
      if (!own_read()) {
        own_drop();
        free_buf();
        APP_LOG(APP_LOG_LEVEL_WARNING, "plan stored, not shown: own template not had");
        s_app.unconfirmed = true;
        if (!s_app.picked) p->flags &= (uint8_t)~PLAN_HAS_TEMPLATE;
        note("Couldn't read the watch's storage. Trying again.");
        break;
      }
      core_plan_decode(l->buf, l->len, p);  // checked above
      free_buf();
      if (old[0]) s_app.ended = ended;
      bool confirmed;
      s_app.transition = core_plan_show(&STORE, &s_app.h, &s_app.ss, p, &s_app.live, old, own_tmpl, NULL, &confirmed);
      s_app.unconfirmed = !confirmed;
      // 0: a plan comes only after the stored one is reconciled (begin), so the session's workout is the
      // one in memory, retired by name (`old`) when it ended
      after_replace(old, &ended, s_app.transition, 0);
      if (s_app.picked) s_app.picked = restore_picked();
      own_drop();
      l->plan_ok = true;
      app_rest_follow();
      {
        const CoreWorkout *w = &p->workout;
        char done[64] = "";
        for (int e = 0; e < w->n_entries && strlen(done) < sizeof done - 8; e++) {
          int d = 0;
          for (int k = 0; k < w->entries[e].n_sets; k++) d += (w->entries[e].sets[k].flags & SET_DONE) != 0;
          snprintf(done + strlen(done), sizeof done - strlen(done), " %d/%d", d, w->entries[e].n_sets);
        }
        APP_LOG(APP_LOG_LEVEL_INFO, "live %d '%s' id %s, done:%s; unconfirmed %d", s_app.live, w->name, w->id, done,
                (int)s_app.unconfirmed);
      }
      APP_LOG(APP_LOG_LEVEL_INFO, "plan: flags %d, today '%s' (%d exercises), %d others (+%d)", p->flags,
              (p->flags & PLAN_HAS_TEMPLATE) ? p->template_.name : "", p->template_.n_entries, p->n_others, p->more_others);
      for (int i = 0; i < p->n_others; i++)
        APP_LOG(APP_LOG_LEVEL_INFO, "  other '%s' in '%s'%s", p->others[i].name, p->others[i].folder,
                (p->others[i].flags & RT_PHONE_ONLY) ? " (phone only)" : "");
      break;
    }
    case USE_KEEP:  // the phone has published nothing yet: the plan stays
      free_buf();
      l->plan_ok = true;
      break;
    case USE_DEBUG:
      APP_LOG(APP_LOG_LEVEL_INFO, "debug plan ok bytes %d", (int)l->len);
      free_buf();
      l->plan_ok = true;
      break;
    case USE_TEMPLATE: {
      // an answer for a pick no longer asked (dropped by another pairing or an unpair, given up):
      // nothing of it is used (review T8 r3 R12)
      if (s_app.pick != PICK_ASKING) {
        free_buf();
        APP_LOG(APP_LOG_LEVEL_INFO, "pick answer for a pick no longer asked: not taken");
        break;
      }
      bool took = core_pick_take(&STORE, &s_app.h, &s_app.ss, s_app.plan, l->buf, l->len);
      free_buf();
      if (took) s_app.picked = true;
      // A pick that did not save may have taken the earlier one's storage with it: show what can be
      // started, the earlier pick if it is still there, else the plan's own (review R3). Until that is
      // known (short of memory) no Start is offered (Task 7 fixes review R3).
      else if (s_app.picked && !reconcile()) s_app.plan->flags &= (uint8_t)~PLAN_HAS_TEMPLATE;
      if (s_app.pick == PICK_ASKING) s_app.pick = took ? PICK_READY : PICK_FAILED;
      APP_LOG(APP_LOG_LEVEL_INFO, "pick %s: '%s'", took ? "taken" : "refused", s_app.plan->template_.name);
      note(took ? "Routine ready to start" : "Couldn't take that routine");
      break;
    }
    default:
      free_buf();
      core_link_cancel(l);
      note("That plan could not be used");
      break;
  }
}

void app_on_ack(const char *csv) {
  bool taken = s_app.link.plan_ok;
  int n = core_link_settle(&s_app.link, &s_app.h, csv);
  if (n > 0 && !core_outbox_settle(&STORE, &s_app.h, n)) {
    note("Couldn't save. Try again.");
    return;
  }
  if (!taken) return;  // the plan was not taken: what went wrong stays said (review R4)
  APP_LOG(APP_LOG_LEVEL_INFO, "%d settled", n);
  snprintf(s_app.note, sizeof s_app.note, "Synced, %d sent", n);
  // the skip note was on screen and a sync has completed since: what it said is told; a skip since
  // then still waits to be shown (Task 10c code R7)
  if (s_app.skip_drawn && s_app.ss.skipped_n) {
    uint8_t since = (uint8_t)(s_app.ss.skip_gen - s_app.skip_drawn_gen);  // skips after the draw (r2 R7)
    s_app.ss.skipped_n = since > 99 ? 99 : since;
    if (!session_save()) APP_LOG(APP_LOG_LEVEL_WARNING, "skip note not cleared");
  }
  s_app.skip_drawn = 0;
}

void app_on_message(const CoreMsg *m) {
  if (m->batch == 0) {  // a status nobody asked for: the phone half started, or paired again
    if (m->has & MSG_LINK) on_status((int)m->link, (m->has & MSG_PAIR) ? m->pair : 0);
    app_changed();
    return;
  }
  CoreLink *l = &s_app.link;
  // The first part of this exchange's plan says how many come: only that much is borrowed.
  if ((m->has & MSG_PART) && l->active && m->batch == l->batch && l->linked && !l->buf && l->next == 0 &&
      m->parts >= 1 && m->parts <= CORE_PARTS_MAX) {
    s_buf = malloc((size_t)m->parts * CORE_PART_MAX);
    l->buf = s_buf;
    if (!s_buf) APP_LOG(APP_LOG_LEVEL_ERROR, "no memory for %d plan parts", (int)m->parts);
  }
  int r = core_link_on_message(l, m);
  // A status that ended the exchange (another account, unpaired): it is over before the status is
  // acted on, which may start the next one (review T8 R6). A status carries nothing else to use.
  bool over = false;
  if ((r & LK_STATUS) && !l->active) {
    link_over();
    over = true;
  }
  if (r & LK_STATUS) {
    int link = l->link;  // as received: on_status may start the next exchange (r2 O)
    on_status(link, l->link_pair);
    if (link == LINK_UNPAIRED) note("Pair me first");
    else if (link == LINK_AWAY) note("Needs your phone");
  }
  if (r & LK_PLAN_READY) app_on_plan();
  if (r & LK_ACK) app_on_ack(m->ack);
  if (r & LK_PICK_MISSING) {
    note("That routine changed on your phone");
    if (s_app.pick == PICK_ASKING) s_app.pick = PICK_CHANGED;
  }
  if ((r & LK_FAILED) && !(r & LK_STATUS)) note("Sync failed");
  if (r && !l->active && !over) link_over();
  if (r) app_changed();
}

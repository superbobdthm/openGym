// The watch's own files (store.c, link.c, app.c) on the computer, over the stand-in pebble.h in
// test/pebble: launch, the phone half's messages, plans, picks, power cuts and relaunches, driven
// through the same entry points the watch uses. Run by scripts/test-c.sh.
//
// The three files are included here, so a "relaunch" can clear their statics the way a real close
// and reopen does (only storage survives).
#include <pebble.h>

bool fake_log_on;
size_t fake_malloc_fail_from;
uint64_t fake_malloc_step_ms;
size_t fake_malloc_fail_size;
int fake_malloc_fails;
size_t fake_heap_cap, fake_heap_live, fake_heap_arm_size, fake_heap_arm_free;
uint64_t fake_now_ms, fake_now_step_ms;
int fake_now_reads;
bool fake_connected;

// hr.c stands in (Pebble's health service): starts and stops counted, the current set's readings fed
// by the test (core_hr_add on FAKE_HR_SET), as the sensor would.
static int HR_STOPS, HR_STARTS, HR_BEGINS;
static bool HR_ON, HR_PENDING;
static CoreHr FAKE_HR_SET;
void hr_init(void) { HR_PENDING = true; }
void hr_workout_start(void) { HR_STARTS++; HR_ON = HR_PENDING = true; memset(&FAKE_HR_SET, 0, sizeof FAKE_HR_SET); }
void hr_workout_stop(void) { HR_STOPS++; HR_ON = HR_PENDING = false; memset(&FAKE_HR_SET, 0, sizeof FAKE_HR_SET); }
bool hr_workout_on(void) { return HR_ON; }
bool hr_pending(void) { return HR_PENDING; }
void hr_set_begin(void) { HR_BEGINS++; memset(&FAKE_HR_SET, 0, sizeof FAKE_HR_SET); }
void hr_set_get(CoreHr *out) { *out = FAKE_HR_SET; }
int hr_now(void) { return 0; }
void app_hr_boundary(void);
// a reading as hr.c takes it: the set boundary looked at first, then the reading added (Task 11 r2 R2)
static void hr_reading(int bpm) {
  app_hr_boundary();
  core_hr_add(&FAKE_HR_SET, bpm);
}
#include "../src/c/store.c"
#include "../src/c/link.c"
#include "../src/c/app.c"
#include "../src/c/screen.c"
#include "../src/c/fmt.c"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define TEST(name) static void name(void)
#define RUN(name) do { int before = failures; fresh(); name(); printf("%s %s\n", failures == before ? "ok  " : "FAIL", #name); } while (0)

// --- The stand-in's moving parts

struct AppTimer { uint64_t due; AppTimerCallback cb; void *data; bool live; };
static struct AppTimer TIMERS[64];

AppTimer *app_timer_register(uint32_t ms, AppTimerCallback cb, void *data) {
  for (int i = 0; i < 64; i++)
    if (!TIMERS[i].live) {
      TIMERS[i] = (struct AppTimer){ fake_now_ms + ms, cb, data, true };
      return &TIMERS[i];
    }
  printf("  FAIL out of timers\n");
  failures++;
  return NULL;
}
void app_timer_cancel(AppTimer *t) { if (t) t->live = false; }

// The clock moves on by `ms`, firing every timer that comes due on the way, in order.
static void fake_advance(uint64_t ms) {
  uint64_t end = fake_now_ms + ms;
  for (;;) {
    struct AppTimer *next = NULL;
    for (int i = 0; i < 64; i++)
      if (TIMERS[i].live && TIMERS[i].due <= end && (!next || TIMERS[i].due < next->due)) next = &TIMERS[i];
    if (!next) break;
    if (next->due > fake_now_ms) fake_now_ms = next->due;  // a late timer runs now: the clock never goes back
    next->live = false;
    next->cb(next->data);
  }
  fake_now_ms = end;
}

DictionaryResult fake_dict_put(DictionaryIterator *it, uint32_t key, TupleType type, const void *data, uint16_t len) {
  // a tuple costs 7 bytes of header and its value (pebble.h dict_calc_buffer_size)
  if (it->n >= FAKE_TUPLES || len > FAKE_VALUE_MAX || it->bytes + 7 + len > it->max) return DICT_NOT_ENOUGH_STORAGE;
  Tuple *t = &it->t[it->n];
  t->key = key;
  t->type = type;
  t->length = len;
  t->value = &it->v[it->n];
  memcpy(t->value->data, data, len);
  it->bytes += 7 + len;
  it->n++;
  return DICT_OK;
}

static void dict_copy(DictionaryIterator *to, const DictionaryIterator *from) {
  *to = *from;
  for (int i = 0; i < to->n; i++) to->t[i].value = &to->v[i];
}

static AppMessageInboxReceived IN_CB;
static AppMessageOutboxSent SENT_CB;
static AppMessageOutboxFailed FAILED_CB;
static uint32_t OUT_SIZE, IN_SIZE;
static AppMessageResult OPEN_RESULT;
static DictionaryIterator OUT;
static bool OUT_BEGUN, IN_FLIGHT;
static DictionaryIterator FLYING;  // the message on its way
#define SENT_MAX 256
static DictionaryIterator SENT[SENT_MAX];  // every message handed to the system, in order
static int NSENT;

void app_message_register_inbox_received(AppMessageInboxReceived cb) { IN_CB = cb; }
void app_message_register_inbox_dropped(AppMessageInboxDropped cb) { (void)cb; }
void app_message_register_outbox_sent(AppMessageOutboxSent cb) { SENT_CB = cb; }
void app_message_register_outbox_failed(AppMessageOutboxFailed cb) { FAILED_CB = cb; }
void app_message_deregister_callbacks(void) { IN_CB = NULL; SENT_CB = NULL; FAILED_CB = NULL; }
AppMessageResult app_message_open(const uint32_t in, const uint32_t out) {
  IN_SIZE = in;
  OUT_SIZE = out;
  return OPEN_RESULT;
}
AppMessageResult app_message_outbox_begin(DictionaryIterator **it) {
  if (IN_FLIGHT) return APP_MSG_BUSY;
  memset(&OUT, 0, sizeof OUT);
  OUT.max = OUT_SIZE;
  OUT_BEGUN = true;
  *it = &OUT;
  return APP_MSG_OK;
}
AppMessageResult app_message_outbox_send(void) {
  if (!OUT_BEGUN) return APP_MSG_INVALID_ARGS;
  OUT_BEGUN = false;
  IN_FLIGHT = true;
  dict_copy(&FLYING, &OUT);
  if (NSENT < SENT_MAX) dict_copy(&SENT[NSENT++], &OUT);
  return APP_MSG_OK;
}

// The phone acknowledges the message on its way (outbox_sent), or it fails (outbox_failed).
static bool phone_takes(void) {
  if (!IN_FLIGHT) return false;
  IN_FLIGHT = false;
  DictionaryIterator it;
  dict_copy(&it, &FLYING);
  if (SENT_CB) SENT_CB(&it, NULL);
  return true;
}
static bool phone_refuses(AppMessageResult why) {
  if (!IN_FLIGHT) return false;
  IN_FLIGHT = false;
  DictionaryIterator it;
  dict_copy(&it, &FLYING);
  if (FAILED_CB) FAILED_CB(&it, why, NULL);
  return true;
}
// Every message the watch sends from here is acknowledged, with any retry timers run.
static void phone_takes_all(void) {
  for (int guard = 0; guard < 200; guard++) {
    if (!phone_takes()) {
      fake_advance(1000);
      if (!IN_FLIGHT) return;
    }
  }
}

// --- Wakeups, launch and vibes: the system's alarms outlive a relaunch (fresh() clears them).
#define ALARMS_MAX 8
static struct { bool live; WakeupId id; time_t at; int32_t cookie; } ALARMS[ALARMS_MAX];
static WakeupId NEXT_ALARM_ID;
static WakeupId ALARM_FAIL;     // 0: scheduling works; else what wakeup_schedule answers
static WakeupHandler WAKE_CB;
static AppLaunchReason LAUNCH;
static WakeupId LAUNCH_ID;
static int32_t LAUNCH_COOKIE;
static int SHORT_PULSES, DOUBLE_PULSES;

void wakeup_service_subscribe(WakeupHandler handler) { WAKE_CB = handler; }
WakeupId wakeup_schedule(time_t timestamp, int32_t cookie, bool notify_if_missed) {
  (void)notify_if_missed;
  if (ALARM_FAIL) return ALARM_FAIL;
  if (timestamp < time(NULL)) return E_INVALID_ARGUMENT;
  int slot = -1;
  for (int i = 0; i < ALARMS_MAX; i++) {
    if (ALARMS[i].live && (ALARMS[i].at > timestamp ? ALARMS[i].at - timestamp : timestamp - ALARMS[i].at) < 60)
      return E_RANGE;
    if (!ALARMS[i].live && slot < 0) slot = i;
  }
  if (slot < 0) return E_OUT_OF_RESOURCES;
  ALARMS[slot].live = true;
  ALARMS[slot].id = ++NEXT_ALARM_ID;
  ALARMS[slot].at = timestamp;
  ALARMS[slot].cookie = cookie;
  return ALARMS[slot].id;
}
void wakeup_cancel(WakeupId id) {
  for (int i = 0; i < ALARMS_MAX; i++)
    if (ALARMS[i].live && ALARMS[i].id == id) ALARMS[i].live = false;
}
void wakeup_cancel_all(void) {
  for (int i = 0; i < ALARMS_MAX; i++) ALARMS[i].live = false;
}
bool wakeup_get_launch_event(WakeupId *id, int32_t *cookie) {
  if (LAUNCH != APP_LAUNCH_WAKEUP) return false;
  *id = LAUNCH_ID;
  *cookie = LAUNCH_COOKIE;
  return true;
}
bool wakeup_query(WakeupId id, time_t *ts) {
  for (int i = 0; i < ALARMS_MAX; i++)
    if (ALARMS[i].live && ALARMS[i].id == id) {
      if (ts) *ts = ALARMS[i].at;
      return true;
    }
  return false;
}
AppLaunchReason launch_reason(void) { return LAUNCH; }
void vibes_short_pulse(void) { SHORT_PULSES++; }
void vibes_double_pulse(void) { DOUBLE_PULSES++; }
static int alarms_live(void) {
  int n = 0;
  for (int i = 0; i < ALARMS_MAX; i++) n += ALARMS[i].live;
  return n;
}
// The one live alarm (count checked by the caller), or NULL.
static int alarm_one(time_t *at, int32_t *cookie) {
  for (int i = 0; i < ALARMS_MAX; i++)
    if (ALARMS[i].live) {
      if (at) *at = ALARMS[i].at;
      if (cookie) *cookie = ALARMS[i].cookie;
      return (int)ALARMS[i].id;
    }
  return 0;
}

static int REFRESHES;  // screens redrawn: each pick outcome must reach the screen
static bool FIN_DUE_SEEN;  // a redraw with Finish due while its workout still runs (T10 r2 R1)
static bool WOKE_AT_REFRESH, BUZZ_REFRESH_SEEN;  // the woke flag at the first redraw after the end's buzz
static bool fin_due_over_its_workout(void);
void ui_refresh(void) {
  REFRESHES++;
  if (fin_due_over_its_workout()) FIN_DUE_SEEN = true;
  if (DOUBLE_PULSES > 0 && !BUZZ_REFRESH_SEEN) {
    BUZZ_REFRESH_SEEN = true;
    WOKE_AT_REFRESH = s_woke;
  }
}

static bool fin_due_over_its_workout(void) {
  App *a = app_get();
  return a->plan && s_fin_due && core_live_running(a->live) && s_fin.wid == core_fnv(a->plan->workout.id);
}

// --- Reading what was sent

static bool num_of(const DictionaryIterator *it, uint32_t key, int32_t *out) {
  Tuple *t = dict_find(it, key);
  if (!t || (t->type != TUPLE_UINT && t->type != TUPLE_INT)) return false;
  *out = t->length == 1 ? t->value->uint8 : t->length == 2 ? t->value->uint16 : t->value->int32;
  return true;
}
// The batch number of the last SYNC (or PICK) sent; 0 if none.
static uint32_t last_exchange(void) {
  for (int i = NSENT - 1; i >= 0; i--) {
    int32_t b;
    if (num_of(&SENT[i], MESSAGE_KEY_SYNC, &b)) return (uint32_t)b;
    if (dict_find(&SENT[i], MESSAGE_KEY_PICK) && num_of(&SENT[i], MESSAGE_KEY_BATCH, &b)) return (uint32_t)b;
  }
  return 0;
}
// The ids of the events sent with exchange `batch`, joined by ','; how many.
static int ids_sent(uint32_t batch, char *csv, size_t max) {
  int n = 0;
  csv[0] = 0;
  for (int i = 0; i < NSENT; i++) {
    int32_t b;
    Tuple *id = dict_find(&SENT[i], MESSAGE_KEY_ID);
    if (!id || !num_of(&SENT[i], MESSAGE_KEY_BATCH, &b) || (uint32_t)b != batch) continue;
    // a frame sent again is the same event
    if (strstr(csv, id->value->cstring)) continue;
    snprintf(csv + strlen(csv), max - strlen(csv), "%s%s", n ? "," : "", id->value->cstring);
    n++;
  }
  return n;
}

// --- The phone half's messages

static DictionaryIterator IN;
static void in_begin(uint32_t batch) {
  memset(&IN, 0, sizeof IN);
  IN.max = IN_SIZE;
  fake_dict_put(&IN, MESSAGE_KEY_BATCH, TUPLE_INT, &(int32_t){ (int32_t)batch }, 4);
}
static void in_int(uint32_t key, int32_t v) { fake_dict_put(&IN, key, TUPLE_INT, &v, 4); }
static void in_deliver(void) {
  DictionaryIterator it;
  dict_copy(&it, &IN);
  if (IN_CB) IN_CB(&it, NULL);
}
static void js_status(uint32_t batch, int link, uint32_t pair) {
  in_begin(batch);
  in_int(MESSAGE_KEY_LINK, link);
  in_int(MESSAGE_KEY_PAIR, (int32_t)pair);
  in_deliver();
}
static void js_plan(uint32_t batch, const uint8_t *bytes, size_t n) {
  int parts = (int)((n + CORE_PART_MAX - 1) / CORE_PART_MAX);
  for (int i = 0; i < parts; i++) {
    size_t len = n - (size_t)i * CORE_PART_MAX < CORE_PART_MAX ? n - (size_t)i * CORE_PART_MAX : CORE_PART_MAX;
    in_begin(batch);
    in_int(MESSAGE_KEY_PART, i);
    in_int(MESSAGE_KEY_PARTS, parts);
    fake_dict_put(&IN, MESSAGE_KEY_PLAN, TUPLE_BYTE_ARRAY, bytes + (size_t)i * CORE_PART_MAX, (uint16_t)len);
    in_deliver();
  }
}
static void js_ack(uint32_t batch, const char *csv) {
  in_begin(batch);
  fake_dict_put(&IN, MESSAGE_KEY_ACK, TUPLE_CSTRING, csv, (uint16_t)(strlen(csv) + 1));
  in_deliver();
}

// --- Plans

static uint8_t BYTES[CORE_PLAN_MAX + 16];
static size_t fixture(const char *name, uint8_t *buf) {
  char path[128];
  snprintf(path, sizeof path, "test/fixtures/%s.bin", name);
  FILE *f = fopen(path, "rb");
  if (!f) { failures++; printf("  FAIL missing %s\n", path); return 0; }
  size_t n = fread(buf, 1, CORE_PLAN_MAX + 16, f);
  fclose(f);
  return n;
}
// The fixtures are pairing 7: the same plan for another pairing, its checksum made again.
static void rekey(uint8_t *b, size_t n, uint32_t pair) {
  for (int i = 0; i < 4; i++) b[2 + i] = (uint8_t)(pair >> (8 * i));
  uint32_t h = 0x811c9dc5;
  for (size_t i = 0; i < n - 4; i++) h = (h ^ b[i]) * 16777619u;
  for (int i = 0; i < 4; i++) b[n - 4 + i] = (uint8_t)(h >> (8 * i));
}
// The name of `plan`'s template (two kept at a time, so two can be compared).
static const char *template_name(const char *plan) {
  static CoreWorkout T;
  static uint8_t B[CORE_PLAN_MAX + 16];
  static char names[2][sizeof T.name];
  static int turn;
  char *out = names[turn ^= 1];
  size_t n = fixture(plan, B);
  snprintf(out, sizeof names[0], "%s", n && core_plan_decode_template(B, n, &T) ? T.name : "?");
  return out;
}

// The phone half answers the last sync: OK for `pair`, the plan `plan` (re-keyed to `pair`) in parts,
// then the first `accept` events sent (-1: all). Returns how many events came with the sync.
static int js_sync(const char *plan, uint32_t pair, int accept) {
  phone_takes_all();
  uint32_t b = last_exchange();
  char csv[CORE_BATCH_MAX * CORE_ID_LEN + 1];
  int n = ids_sent(b, csv, sizeof csv);
  js_status(b, LINK_OK, pair);
  size_t len = fixture(plan, BYTES);
  rekey(BYTES, len, pair);
  js_plan(b, BYTES, len);
  if (accept >= 0) {
    char *p = csv;
    for (int k = 0; k < accept && *p; k++) { p = strchr(p, ','); if (!p) break; p++; }
    if (accept == 0) csv[0] = 0;
    else if (p && *p) p[-1] = 0;
  }
  js_ack(b, csv);
  return n;
}
// Every fixture's routine is "Pebble test" (routine id r-pt). A picked routine is told apart by
// renaming it in place: same lengths, the checksum made again by rekey.
#define PICK_NAME "Picked rout"
#define PICK_RIDS "r-pk"
static void rename_routine(uint8_t *b, size_t n) {
  for (size_t i = 0; i + 11 <= n; i++)
    if (memcmp(b + i, "Pebble test", 11) == 0) memcpy(b + i, PICK_NAME, 11);
  for (size_t i = 0; i + 4 <= n; i++)
    if (memcmp(b + i, "r-pt", 4) == 0) memcpy(b + i, PICK_RIDS, 4);
}
// The phone half answers the last PICK with `plan`'s template, as the routine PICK_NAME.
static void js_pick(const char *plan, uint32_t pair) {
  phone_takes_all();
  uint32_t b = last_exchange();
  js_status(b, LINK_OK, pair);
  size_t len = fixture(plan, BYTES);
  rename_routine(BYTES, len);
  rekey(BYTES, len, pair);
  js_plan(b, BYTES, len);
}

// --- Launch and relaunch

static void boot(void) {
  CHECK(app_init() == APP_OK);
  link_init();
}
// The app closed and opened again: only storage is kept.
static void relaunch(void) {
  link_deinit();
  app_deinit();
  memset(&s_app, 0, sizeof s_app);
  s_buf = NULL;
  s_every = s_expiry = s_next = s_pick_timer = NULL;
  s_rest_timer = NULL;
  s_warned = s_rest_unsaved = s_no_alarm = false;
  s_warned_gen = 0;
  s_warn_set = s_wake_held = s_woke = s_launch_due = false;
  s_warn_set_gen = 0;
  s_wake_cookie = 0;
  s_woke_wid = s_launch_at = 0;
  WOKE_AT_REFRESH = BUZZ_REFRESH_SEEN = false;
  memset(&s_out, 0, sizeof s_out);
  s_retry = NULL;
  memset(TIMERS, 0, sizeof TIMERS);
  IN_FLIGHT = OUT_BEGUN = false;
  boot();
}
// A new watch: nothing stored.
static void fresh(void) {
  // what the last test left borrowed is given back first, so the heap count starts at nothing
  free_buf();
  free(s_app.plan);
  own_drop();
  CHECK(fake_heap_live == 0);  // no test leaves anything borrowed (a leak shows here)
  fake_reset();
  fake_malloc_fail_from = 0;
  fake_malloc_fail_size = 0;
  fake_malloc_fails = 0;
  fake_heap_cap = fake_heap_arm_size = fake_heap_arm_free = 0;  // live bytes keep counting: the cap is relative
  HR_ON = HR_PENDING = false;
  HR_STARTS = HR_STOPS = HR_BEGINS = 0;
  memset(&FAKE_HR_SET, 0, sizeof FAKE_HR_SET);
  fake_now_ms = 1800000000000ull;
  memset(ALARMS, 0, sizeof ALARMS);
  NEXT_ALARM_ID = 0;
  ALARM_FAIL = 0;
  WAKE_CB = NULL;
  LAUNCH = APP_LAUNCH_USER;
  SHORT_PULSES = DOUBLE_PULSES = 0;
  fake_connected = true;
  OPEN_RESULT = APP_MSG_OK;
  NSENT = 0;
  memset(&s_app, 0, sizeof s_app);
  s_buf = NULL;
  s_every = s_expiry = s_next = s_pick_timer = NULL;
  s_rest_timer = NULL;
  s_warned = s_rest_unsaved = s_no_alarm = false;
  s_warned_gen = 0;
  s_warn_set = s_wake_held = s_woke = s_launch_due = false;
  s_warn_set_gen = 0;
  s_wake_cookie = 0;
  s_woke_wid = s_launch_at = 0;
  WOKE_AT_REFRESH = BUZZ_REFRESH_SEEN = false;
  memset(&s_out, 0, sizeof s_out);
  s_retry = NULL;
  memset(TIMERS, 0, sizeof TIMERS);
  IN_FLIGHT = OUT_BEGUN = false;
  screen_reset();
  boot();
}
// Paired with `pair` and synced once with `plan`.
static void paired(uint32_t pair, const char *plan) {
  js_status(0, LINK_OK, pair);
  js_sync(plan, pair, -1);
}

// --- Calibration: what passed on the owner's watch (Task 7 hardware gate) passes here.

TEST(gate_pair_then_plan) {
  CHECK(app_needs_pairing());
  js_status(0, LINK_OK, 7);  // the phone half starts, paired
  CHECK(app_get()->h.pair == 7);
  CHECK(IN_FLIGHT);  // the first sync went out at once
  CHECK(!app_has_plan());  // control: nothing yet
  js_sync("plan-asleep", 7, -1);
  CHECK(app_has_plan() && !app_needs_pairing());
  CHECK(!app_get()->link.active);
  CHECK(strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
  CHECK(strcmp(app_get()->note, "Synced, 0 sent") == 0);
}

TEST(gate_relaunch_shows_plan_before_sync) {
  paired(7, "plan-asleep");
  relaunch();
  CHECK(app_has_plan());
  CHECK(strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
}

TEST(gate_offline_start_and_sets_delivered) {
  paired(7, "plan-asleep");
  fake_connected = false;  // the phone away: nothing goes out
  CHECK(app_start());
  CHECK(app_get()->live == LIVE_OWN);
  CHECK(app_get()->unsent_other == 1);
  relaunch();
  CHECK(app_get()->live == LIVE_OWN);  // the own workout is rebuilt from storage
  fake_connected = true;
  app_sync();
  CHECK(js_sync("plan-asleep", 7, -1) == 1);  // the Start goes, the server takes it
  CHECK(app_get()->unsent_other == 0);
  CHECK(app_get()->live == LIVE_OWN);  // the phone has not started it yet: the watch keeps its own
}

TEST(gate_sync_every_15_seconds) {
  paired(7, "plan-asleep");
  int before = NSENT;
  fake_advance(15000);
  CHECK(NSENT == before + 1 && IN_FLIGHT);  // one SYNC, nothing waiting to go
}

// --- Review T7 R1: a routine picked for one account is never shown or started under another.

static bool own_pick_stored(void) {
  static uint8_t B[CORE_PLAN_MAX];
  return core_own_load(&STORE, "", B, sizeof B) > 0;
}

// A pick waiting for Start, on account 7.
static void picked_on_7(void) {
  paired(7, "plan-asleep");
  CHECK(strcmp(template_name("plan-asleep"), PICK_NAME) != 0);  // the test means something
  app_pick(PICK_RIDS);
  js_pick("plan-asleep", 7);
  CHECK(app_get()->picked && own_pick_stored());
  CHECK(strcmp(app_get()->plan->template_.name, PICK_NAME) == 0);
}

TEST(pick_dropped_when_repaired) {
  picked_on_7();
  js_status(0, LINK_OK, 9);  // paired again, to another account, with nothing waiting
  CHECK(app_get()->h.pair == 9);
  CHECK(!own_pick_stored());
  js_sync("plan-asleep", 9, -1);
  relaunch();
  CHECK(!app_get()->picked);
  CHECK(strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
}

// Task 10b (Doug 2026-12-24: "Always drop them"): a re-pair drops what the watch had not sent; no
// question. A workout started and discarded with the phone away (two events), a pick on top.
TEST(pick_dropped_when_repair_drops_unsent) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  CoreEvent ev;
  core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
  CHECK(app_record(&ev) == OB_OK);
  fake_connected = true;
  app_pick(PICK_RIDS);
  js_pick("plan-asleep", 7);
  CHECK(app_get()->picked && app_get()->unsent_other == 2);
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 9 && app_get()->unsent_other == 0 && app_get()->unsent_sets == 0);
  CHECK(!app_get()->picked && !own_pick_stored());
  CHECK(strcmp(app_get()->note, "Paired. Syncing...") == 0);
  js_sync("plan-asleep", 9, -1);
  relaunch();
  CHECK(!app_get()->picked);
  CHECK(strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
}

// A set logged offline under 7 on the watch's own workout, then the phone re-paired to 9: nothing of 7
// goes out under 9, the old workout is not shown, its rest and alarm are gone.
TEST(repair_with_sets_waiting_drops_them) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(app_get()->unsent_sets == 1 && app_get()->live == LIVE_OWN);
  fake_connected = true;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 9 && app_get()->unsent_sets == 0 && app_get()->unsent_other == 0);
  CHECK(!core_live_running(app_get()->live) && !core_rest_running(&app_get()->ss) && alarms_live() == 0);
  CHECK(js_sync("plan-asleep", 9, -1) == 0);  // the sync under 9 carries no events of 7
  CHECK(!core_live_running(app_get()->live));
}

// A cut anywhere in adopting the new pairing: never the old pick under the new one. (The pick may stay
// stored: it carries account 7, so it is not 9's; Task 7 fixes review, split 1.)
TEST(pick_dropped_before_repair_saved) {
  for (int k = 1; k <= 4; k++) {
    fresh();
    picked_on_7();
    fake_writes = 0;
    fake_cut_at = k;  // the k-th write from here dies, and all after it
    js_status(0, LINK_OK, 9);
    fake_cut_at = 0;
    relaunch();
    char wid[CORE_WID_LEN];
    if (app_get()->h.pair == 9) CHECK(!app_get()->picked && !core_own_pick(&STORE, &app_get()->h, wid));
    else CHECK(app_get()->picked);
  }
}

// The new pairing's header can't be saved: the watch stays on account 7, and so does its pick
// (Task 7 fixes review R1).
static void start_is(const char *name, const char *rids);
TEST(failed_repair_keeps_the_pick) {
  picked_on_7();
  fake_fail_key = KEY_OUTBOX;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 7);
  CHECK(app_get()->picked && own_pick_stored());
  relaunch();
  CHECK(app_get()->picked && strcmp(app_get()->plan->template_.name, PICK_NAME) == 0);
  fake_connected = false;
  start_is(PICK_NAME, PICK_RIDS);
}

// The pick can't be removed, or its pointer can't be read, when account 9 is adopted: the old pick
// is never shown under 9, now or after a relaunch.
TEST(old_pick_never_shown_under_new_pairing) {
  for (int how = 0; how < 2; how++) {
    fresh();
    picked_on_7();
    if (how == 0) fake_fail_key = KEY_OWN_PTR;
    else fake_read_fail_key = KEY_OWN_PTR;
    js_status(0, LINK_OK, 9);
    fake_fail_key = fake_read_fail_key = -1;
    CHECK(app_get()->h.pair == 9);
    CHECK(!app_get()->picked);
    js_sync("plan-asleep", 9, -1);
    CHECK(!app_get()->picked && strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
    relaunch();
    CHECK(!app_get()->picked && strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
  }
}

// A pick for another account than the watch's (the phone re-paired mid-pick) is not taken.
TEST(pick_for_another_pairing_not_taken) {
  paired(7, "plan-asleep");
  app_pick(PICK_RIDS);
  js_pick("plan-asleep", 9);
  CHECK(!app_get()->picked && !own_pick_stored());
}

// --- Review T7 R2, R3: the routine shown, the routine Start sends and the template the watch rebuilds
// the workout from are always the same one.

static CoreEvent last_event(void) {
  CoreEvent ev;
  memset(&ev, 0, sizeof ev);
  CHECK(core_outbox_read(&STORE, &app_get()->h, app_get()->h.end - 1, &ev));
  return ev;
}
// Start, and the workout it began is the one shown, in the event and on the watch, also after a relaunch.
static void start_is(const char *name, const char *rids) {
  CHECK(strcmp(app_get()->plan->template_.name, name) == 0);  // shown
  CHECK(app_start());
  CoreEvent ev = last_event();
  CHECK(ev.type == EV_START && strcmp(ev.rids, rids) == 0);  // sent
  CHECK(app_get()->live == LIVE_OWN && strcmp(app_get()->plan->workout.name, name) == 0);
  relaunch();
  CHECK(app_get()->live == LIVE_OWN && strcmp(app_get()->plan->workout.name, name) == 0);  // rebuilt
}

TEST(pick_kept_through_failed_confirm_and_reload) {
  paired(7, "plan-asleep");
  fake_connected = false;  // a Start and its Discard, logged with the phone away
  CHECK(app_start());
  CoreEvent ev;
  core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
  CHECK(app_record(&ev) == OB_OK);
  fake_connected = true;
  app_sync();
  CHECK(js_sync("plan-asleep", 7, -1) == 2);  // the server took both
  app_pick(PICK_RIDS);
  js_pick("plan-asleep", 7);
  CHECK(app_get()->picked);
  app_sync();
  fake_fail_key = KEY_EVENTS + app_get()->h.first % CORE_OUTBOX_MAX;  // confirming the Start can't write
  js_sync("plan-asleep", 7, -1);
  CHECK(app_get()->unconfirmed);  // the case this test is about
  fake_connected = true;
  app_sync();  // reloads the stored plan first, then waits for an answer that never comes
  CHECK(!app_get()->unconfirmed && app_get()->link.active);
  start_is(PICK_NAME, PICK_RIDS);
}

// The same, but Start is pressed with nothing on its way: the Start's own sync reloads the stored plan
// in the middle of recording it. The workout shown is still the pick's (Task 7 fixes review R2).
TEST(start_reload_in_the_middle_keeps_the_pick) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  CoreEvent ev;
  core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
  CHECK(app_record(&ev) == OB_OK);
  fake_connected = true;
  app_sync();
  CHECK(js_sync("plan-asleep", 7, -1) == 2);
  app_pick(PICK_RIDS);
  js_pick("plan-asleep", 7);
  app_sync();
  fake_fail_key = KEY_EVENTS + app_get()->h.first % CORE_OUTBOX_MAX;
  js_sync("plan-asleep", 7, -1);
  CHECK(app_get()->unconfirmed && !app_get()->link.active);
  CHECK(app_start());  // its sync reconciles first
  CHECK(app_get()->live == LIVE_OWN);
  CHECK(strcmp(app_get()->plan->workout.name, PICK_NAME) == 0);
  relaunch();
  CHECK(strcmp(app_get()->plan->workout.name, PICK_NAME) == 0);
}

TEST(pick_on_rest_day_can_start) {
  paired(7, "plan-restday");
  CHECK(!(app_get()->plan->flags & PLAN_HAS_TEMPLATE));  // nothing for today
  app_pick(PICK_RIDS);
  js_pick("plan-asleep", 7);
  CHECK(app_get()->picked);
  start_is(PICK_NAME, PICK_RIDS);
}

// The Start's own writes fail after the pick was claimed for it: the pick is still there.
TEST(pick_survives_failed_start) {
  for (int k = 2; k <= 3; k++) {  // write 1 claims the pick; 2 is the event, 3 the outbox header
    fresh();
    picked_on_7();
    fake_connected = false;
    fake_writes = 0;
    fake_fail_once = k;
    CHECK(!app_start());
    fake_fail_once = 0;
    CHECK(app_get()->picked && strcmp(app_get()->plan->template_.name, PICK_NAME) == 0);
    start_is(PICK_NAME, PICK_RIDS);  // tried again, it starts the pick
  }
}

TEST(pick_survives_cut_during_start) {
  for (int k = 2; k <= 3; k++) {
    fresh();
    picked_on_7();
    fake_connected = false;
    fake_writes = 0;
    fake_cut_at = k;  // the watch dies at the k-th write
    app_start();
    fake_cut_at = 0;
    relaunch();
    if (app_get()->live == LIVE_OWN) continue;  // the Start got in after all
    CHECK(app_get()->picked && strcmp(app_get()->plan->template_.name, PICK_NAME) == 0);
    start_is(PICK_NAME, PICK_RIDS);
  }
}

// The same cut, and at the next launch the write that makes the claim a pick again fails: the pick
// is still shown, and Start still starts it (Task 7 fixes review R3).
TEST(pick_survives_failed_unclaim) {
  for (int k = 2; k <= 3; k++) {
    fresh();
    picked_on_7();
    fake_connected = false;
    fake_writes = 0;
    fake_cut_at = k;
    app_start();
    fake_cut_at = 0;
    fake_fail_key = KEY_OWN_PTR;
    relaunch();
    fake_fail_key = -1;
    if (app_get()->live == LIVE_OWN) continue;
    CHECK(app_get()->picked && strcmp(app_get()->plan->template_.name, PICK_NAME) == 0);
    start_is(PICK_NAME, PICK_RIDS);
  }
}

// The Start of a pick fails after its claim; a sync brings a phone workout and making the claim a pick
// again can't be written; then a set is logged on the phone's workout. The pick is still there for
// when that workout is over (Task 7 fixes review, third round).
TEST(pick_claim_survives_a_phone_workout) {
  for (int fail_read = 0; fail_read < 2; fail_read++) {
  fresh();
  picked_on_7();
  fake_connected = false;
  fake_fail_key = KEY_OUTBOX;  // the Start's header: the claim is written, the Start never gets in
  CHECK(!app_start());
  fake_connected = true;
  app_sync();
  fake_fail_key = KEY_OWN_PTR;  // making it a pick again fails
  js_sync("plan-active", 7, -1);
  fake_fail_key = -1;
  relaunch();
  CHECK(app_get()->live == LIVE_PHONE);
  CoreWorkout *w = &app_get()->plan->workout;
  CoreEvent ev;
  core_make_set_event(&ev, w, 0, 0, SIDE_NONE, 1000, 5, 0, 3, 1800000050, 0, 0, 0);
  if (fail_read) fake_read_fail_key = KEY_OWN_PTR;  // the pointer can't be read as the set is logged
  bool logged = app_record(&ev) == OB_OK;
  fake_read_fail_key = -1;
  if (!fail_read) CHECK(logged);
  if (!logged) CHECK(app_record(&ev) == OB_OK);  // refused once, then logged
  char wid[CORE_WID_LEN];
  CHECK(core_own_pick(&STORE, &app_get()->h, wid));
  }
}

// The same cut during a Start from today's routine (not a pick): it never comes back as a pick, or a
// later day's plan would be shown under yesterday's routine.
TEST(cut_today_start_not_taken_for_a_pick) {
  for (int k = 1; k <= 12; k++) {
    fresh();
    paired(7, "plan-asleep");
    fake_connected = false;
    fake_writes = 0;
    fake_cut_at = k;
    app_start();
    fake_cut_at = 0;
    relaunch();
    CHECK(!app_get()->picked);
  }
}

// A second pick fails to save: what is shown can still be started, and is what a relaunch shows.
TEST(failed_second_pick_leaves_a_startable_routine) {
  for (int k = 1; k <= 3; k++) {
    fresh();
    picked_on_7();
    app_pick(PICK_RIDS);
    phone_takes_all();
    fake_writes = 0;
    fake_fail_once = k;  // a write of the second pick's template fails
    js_pick("plan-asleep", 7);
    fake_fail_once = 0;
    char shown[sizeof app_get()->plan->template_.name];
    snprintf(shown, sizeof shown, "%s", app_get()->plan->template_.name);
    fake_connected = false;
    CHECK(app_start());
    CoreEvent ev = last_event();
    CHECK(strcmp(app_get()->plan->workout.name, shown) == 0);
    CHECK(strcmp(ev.rids, strcmp(shown, PICK_NAME) == 0 ? PICK_RIDS : "r-pt") == 0);
  }
}

// A second pick fails to save and the watch is short of memory to look again: Start is not offered
// until it knows what can be started (Task 7 fixes review R3).
static void fail_reconcile_buffer(int fails);  // Task 10a section

TEST(failed_pick_short_of_memory_offers_no_start) {
  for (int k = 1; k <= 3; k++) {
    fresh();
    picked_on_7();
    app_pick(PICK_RIDS);
    phone_takes_all();
    fake_writes = 0;
    fake_fail_once = k;
    fail_reconcile_buffer(-1);  // the reconcile after a failed write gets no buffer (was: every 40 KB ask)
    js_pick("plan-asleep", 7);
    fake_fail_once = 0;
    fake_connected = false;
    char shown[sizeof app_get()->plan->template_.name];
    snprintf(shown, sizeof shown, "%s", app_get()->plan->template_.name);
    bool started = app_start();
    fake_malloc_fails = 0;
    if (started) {  // then it is the workout a relaunch rebuilds
      relaunch();
      CHECK(app_get()->live == LIVE_OWN && strcmp(app_get()->plan->workout.name, shown) == 0);
    } else {
      CHECK(!(app_get()->plan->flags & PLAN_HAS_TEMPLATE));  // a Start that can't work isn't offered
      fake_connected = true;
      app_sync();  // memory back: what can be started is known again
      CHECK(app_get()->plan->flags & PLAN_HAS_TEMPLATE);
    }
  }
}

// --- Review T7 R4: a failed write leaves what the watch shows as it was, and says so.

TEST(failed_plan_save_keeps_summary_and_says_so) {
  paired(7, "plan-active");
  CHECK(app_get()->live == LIVE_PHONE);
  CoreSummary before = app_get()->ended;
  app_sync();
  fake_fail_key = KEY_PLAN_PTR;  // the next plan can't be stored
  js_sync("plan-asleep", 7, -1);
  CHECK(memcmp(&app_get()->ended, &before, sizeof before) == 0);
  CHECK(strcmp(app_get()->note, "Couldn't save the plan") == 0);  // not "Synced": the ACK settled nothing
  CHECK(app_get()->live == LIVE_PHONE);
}

// The session save at the end of a plan's showing fails: a relaunch shows the same thing as without
// the failure (the session's choices are worked out again from the stored plan).
TEST(failed_last_session_save_same_after_relaunch) {
  for (int failing = 0; failing <= 1; failing++) {
    fresh();
    paired(7, "plan-asleep");
    app_sync();
    if (failing) fake_fail_key = KEY_SESSION;
    js_sync("plan-active", 7, -1);
    relaunch();
    CHECK(app_get()->live == LIVE_PHONE);
    CHECK(app_get()->ss.wid_hash == core_fnv(app_get()->plan->workout.id));
  }
}

// A re-pair with two events waiting, cut at every write: after a relaunch either the new pairing with
// nothing of the old, or the old one with both events still there; the next status then adopts.
TEST(repair_with_unsent_cut_at_every_write) {
  for (int k = 1; k <= 4; k++) {
    fresh();
    paired(7, "plan-asleep");
    fake_connected = false;
    CHECK(app_start());
    CoreEvent ev;
    core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
    CHECK(app_record(&ev) == OB_OK);
    fake_connected = true;
    fake_writes = 0;
    fake_cut_at = k;
    js_status(0, LINK_OK, 9);
    fake_cut_at = 0;
    fake_connected = false;
    relaunch();
    if (app_get()->h.pair == 9) {
      CHECK(app_get()->unsent_other == 0);
    } else {
      CHECK(app_get()->h.pair == 7 && app_get()->unsent_other == 2);
      fake_connected = true;
      js_status(0, LINK_OK, 9);
      CHECK(app_get()->h.pair == 9 && app_get()->unsent_other == 0);
    }
  }
}

// --- Task 10a: the watch's heap is fixed, so a shortage never passes. Nothing asks for 40 KB when
// less is stored (2026-12-24: 40,964 free at launch, 37,532 with windows up, and the watch stuck).

// Every borrowing of exactly CORE_PLAN_MAX fails (all three knobs: fail_size alone does nothing).
// The CorePlan (38,000) is never hit by it.
static void fail_40k(void) {
  fake_malloc_fail_from = CORE_PLAN_MAX;
  fake_malloc_fail_size = CORE_PLAN_MAX;
  fake_malloc_fails = -1;
}
// The launch's (or a later) reconcile gets no buffer for the stored plan, `fails` times: the sized
// request, at the stored plan's exact length (it was every borrowing of CORE_PLAN_MAX before 10a).
static void fail_reconcile_buffer(int fails) {
  uint32_t len = 0;
  CHECK(core_plan_len(&STORE, true, &len) == 1);
  fake_malloc_fail_from = len;
  fake_malloc_fail_size = len;
  fake_malloc_fails = fails;
}
static void fail_40k_off(void) {
  fake_malloc_fail_from = fake_malloc_fail_size = 0;
  fake_malloc_fails = 0;
}
// A plan stored and a watch Start's own template beside it: the owner's watch on 2026-12-24.
static void own_workout_stored(void) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  fake_connected = true;
  app_sync();
  js_sync("plan-asleep", 7, -1);
  char wid[CORE_WID_LEN];
  uint32_t len = 0;
  CHECK(core_own_info(&STORE, wid, &len) == 1 && len > 0 && len < 4000);  // a few KB, as on the watch
}

// The owner's watch: the launch's reconcile did not complete, and every sync after it found 37,532
// bytes free and asked for 40,000 for the stored plan, so no exchange ever started.
TEST(budget_reconcile_and_sync_fit_a_small_plan) {
  own_workout_stored();
  fake_heap_arm(sizeof(CorePlan), 40964);  // the watch at launch
  fake_read_fail_key = KEY_PLAN_PTR;  // the launch's reconcile does not complete (one busy read)
  relaunch();
  CHECK(app_get()->unconfirmed);  // control
  size_t base = fake_heap_live;  // the CorePlan
  fake_heap_budget(37532);  // the watch with its windows up
  int before = NSENT;
  app_sync();  // reconciles first, then the exchange
  CHECK(!app_get()->unconfirmed && NSENT == before + 1);
  CHECK(fake_heap_live == base);  // the reconcile gave back what it borrowed
  js_sync("plan-asleep", 7, -1);
  CHECK(!app_get()->unconfirmed && app_has_plan() && app_get()->live == LIVE_OWN);
  CHECK(!app_get()->link.active && strncmp(app_get()->note, "Synced", 6) == 0);  // taken, not failed
  CHECK(fake_heap_live == base);  // and so did the plan's assembly and install
  fake_heap_cap = 0;
}

TEST(reconcile_asks_only_the_stored_length) {
  own_workout_stored();
  fail_40k();
  relaunch();
  CHECK(!app_get()->unconfirmed);
  int before = NSENT;
  app_sync();
  CHECK(NSENT == before + 1);
  fail_40k_off();
}

// The rule stays (Codex brief round 1, R1): while the stored plan cannot be reconciled for want of
// memory, no exchange starts and the stored plan is kept, so its evidence is used first once there is
// memory (the evidence rules themselves: sim_test failed_confirm_retried_before_next_exchange,
// failed_adoption_save_retried_before_next_exchange, discarded_start_stays_ended).
TEST(memory_shortage_still_blocks_the_exchange_until_reconciled) {
  own_workout_stored();
  uint32_t ptr[2], after[2];
  CHECK(fake_read(KEY_PLAN_PTR, ptr, sizeof ptr) == (int)sizeof ptr);
  fail_reconcile_buffer(-1);
  relaunch();
  CHECK(app_get()->unconfirmed);
  int before = NSENT;
  for (int k = 0; k < 3; k++) fake_advance(15000);  // the 15 s syncs: each reconciles first, and can't
  CHECK(NSENT == before && app_get()->unconfirmed);
  CHECK(fake_read(KEY_PLAN_PTR, after, sizeof after) == (int)sizeof after && memcmp(ptr, after, sizeof ptr) == 0);
  fail_40k_off();
  fake_advance(15000);
  CHECK(NSENT == before + 1 && !app_get()->unconfirmed);
}

// A pointer that exists but does not read defers at once (brief point 1, Codex code R1): a second read
// that works and finds a malformed pointer must not clear the plan in the same reconcile.
TEST(unreadable_plan_pointer_defers_at_once) {
  own_workout_stored();
  uint32_t bad[2] = { 5, 100 };  // malformed: no such slot
  CHECK(fake_write(KEY_PLAN_PTR, bad, sizeof bad));
  fake_read_fail_key = KEY_PLAN_PTR;  // the first read fails, the next ones work
  relaunch();
  CHECK(app_get()->unconfirmed);  // deferred, as before 10a: nothing read, nothing cleared
  int before = NSENT;
  app_sync();  // the pointer reads now: malformed is no plan, and the own workout is rebuilt
  CHECK(!app_get()->unconfirmed && NSENT == before + 1 && app_get()->live == LIVE_OWN);
}

// An own-template pointer that exists but does not read defers the reconcile (it is not "no own
// template"); the next sync reconciles and goes out.
TEST(unreadable_own_pointer_defers_then_reconciles) {
  own_workout_stored();
  fake_read_fail_key = KEY_OWN_PTR;
  relaunch();
  CHECK(app_get()->unconfirmed);
  int before = NSENT;
  app_sync();
  CHECK(!app_get()->unconfirmed && NSENT == before + 1 && app_get()->live == LIVE_OWN);
}

// A plan arriving while the stored pointer exists but does not read is not stored over a slot that may
// be in use (Codex brief R3): the sync says so and the ACK settles nothing.
TEST(plan_not_stored_over_an_unreadable_pointer) {
  paired(7, "plan-asleep");
  uint32_t ptr[2], after[2];
  CHECK(fake_read(KEY_PLAN_PTR, ptr, sizeof ptr) == (int)sizeof ptr);
  app_sync();
  phone_takes_all();
  uint32_t b = last_exchange();
  js_status(b, LINK_OK, 7);
  size_t len = fixture("plan-active", BYTES);
  rekey(BYTES, len, 7);
  int writes = fake_writes;
  fake_read_fail_key = KEY_PLAN_PTR;  // the store's read of the pointer fails
  js_plan(b, BYTES, len);
  CHECK(strcmp(app_get()->note, "Couldn't save the plan") == 0);
  CHECK(fake_read(KEY_PLAN_PTR, after, sizeof after) == (int)sizeof after && memcmp(ptr, after, sizeof ptr) == 0);
  CHECK(fake_writes == writes);
}

// A plan that keeps what is stored (no snapshot yet) and the debug plan (checked, logged, never
// installed) take no memory beyond their assembly, within the watch's budget (brief N2).
TEST(keep_and_debug_plans_fit_the_budget) {
  own_workout_stored();
  fake_heap_arm(sizeof(CorePlan), 40964);
  relaunch();
  size_t base = fake_heap_live;
  fake_heap_budget(37532);
  app_sync();
  js_sync("plan-null", 7, -1);  // USE_KEEP
  CHECK(!app_get()->unconfirmed && app_has_plan() && app_get()->live == LIVE_OWN && fake_heap_live == base);
  CHECK(!app_get()->link.active && strncmp(app_get()->note, "Synced", 6) == 0);  // taken, not failed
  app_sync();
  phone_takes_all();
  uint32_t b = last_exchange();
  js_status(b, LINK_OK, 7);
  size_t len = fixture("plan-active", BYTES);
  BYTES[1] |= PLAN_DEBUG;  // USE_DEBUG
  rekey(BYTES, len, 7);
  js_plan(b, BYTES, len);
  js_ack(b, "");
  CHECK(!app_get()->unconfirmed && app_get()->live == LIVE_OWN && fake_heap_live == base);  // not installed
  CHECK(!app_get()->link.active && strncmp(app_get()->note, "Synced", 6) == 0);  // taken, not failed
  fake_heap_cap = 0;
}

// Passes before the change too: restore_picked runs while the own template is in memory (s_own on),
// so it never borrows; kept so the pick stays put when the sized path replaces the lent buffer.
TEST(pick_kept_after_a_sync_short_of_40k) {
  picked_on_7();
  fail_40k();
  app_sync();
  js_sync("plan-asleep", 7, -1);
  CHECK(app_get()->picked && strcmp(app_get()->plan->template_.name, PICK_NAME) == 0);
  fail_40k_off();
}

// --- Task 11: heart rate per set (Doug 2026-12-24: 5 s sampling, live BPM shown).

static uint32_t sel_on(int ei);  // below
static CoreEvent hr_last(void) {
  CoreEvent e;
  memset(&e, 0, sizeof e);
  CHECK(core_outbox_read(&STORE, &app_get()->h, app_get()->h.end - 1, &e));
  return e;
}

TEST(set_event_carries_heart_rate) {
  paired(7, "plan-active");
  CHECK(HR_ON);  // a workout is live: sampling runs
  core_hr_add(&FAKE_HR_SET, 120);
  core_hr_add(&FAKE_HR_SET, 131);
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CoreEvent e = hr_last();
  CHECK(e.type == EV_SET_DONE && e.hr_avg == 126 && e.hr_max == 131);
  CHECK(app_get()->ss.hr_n == 2 && app_get()->ss.hr_sum == 251 && app_get()->ss.hr_max == 131);
  CoreSession d;
  CHECK(core_session_load(&STORE, &d) && d.hr_n == 2);  // saved with the set
  CHECK(FAKE_HR_SET.n == 0);  // the next set starts over
}

TEST(refused_set_keeps_its_readings) {
  paired(7, "plan-active");
  core_hr_add(&FAKE_HR_SET, 140);
  fake_connected = false;
  sel_on(1);
  screen_set();
  fake_fail_once = fake_writes + 1;  // the event's write fails
  CHECK(screen_set_select() != OB_OK);
  CHECK(app_get()->ss.hr_n == 0 && FAKE_HR_SET.n == 1);  // nothing taken
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // the retry carries them
  CHECK(hr_last().hr_avg == 140 && app_get()->ss.hr_n == 1);
}

TEST(relaunch_keeps_workout_heart_rate) {
  paired(7, "plan-active");
  fake_connected = false;
  core_hr_add(&FAKE_HR_SET, 100);
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  core_hr_add(&FAKE_HR_SET, 160);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  relaunch();
  CoreSummary m = core_summary(&app_get()->plan->workout, 0, &app_get()->ss);
  CHECK(m.hr_avg == 130 && m.hr_max == 160);
  CHECK(HR_ON && FAKE_HR_SET.n == 0);  // sampling again, a new set's readings
}

TEST(sampling_follows_the_live_workout) {
  CHECK(!HR_ON);
  paired(7, "plan-asleep");
  CHECK(!HR_ON && HR_STARTS == 0);  // no workout
  fake_connected = false;
  CHECK(app_start());
  CHECK(HR_ON);  // the watch's own workout
  CoreEvent ev;
  core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
  CHECK(app_record(&ev) == OB_OK);
  CHECK(!HR_ON);  // discarded
  fresh();
  paired(7, "plan-active");
  CHECK(HR_ON);  // the phone's workout
  int stops = HR_STOPS;
  relaunch();  // exit stops it, the launch starts it again
  CHECK(HR_STOPS == stops + 1 && HR_ON);
  app_sync();
  js_sync("plan-asleep", 7, -1);  // ended on the phone
  CHECK(!HR_ON);
}

// --- Task 10c: a record that can never be sent is skipped; the owner is told once.

static uint32_t sel_on(int ei);  // below
static void make_front_invalid(void) {  // the record at `sent`, as a write bug could leave it
  CoreEvent e;
  uint32_t key = KEY_EVENTS + app_get()->h.sent % CORE_OUTBOX_MAX;
  CHECK(fake_read(key, &e, sizeof e) == (int)sizeof e);
  if (e.type == EV_START) e.rids[0] = 0; else e.ei = 30;
  CHECK(fake_write(key, &e, sizeof e));
}

TEST(skip_note_shown_and_cleared) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  make_front_invalid();
  fake_connected = true;
  app_sync();  // the sync start skips it
  CHECK(app_get()->ss.skipped_n == 1 && app_get()->unsent_sets == 0);
  relaunch();  // kept until told
  CHECK(app_get()->ss.skipped_n == 1);
  char line[48];
  fmt_waiting(line, sizeof line);
  CHECK(strcmp(line, "1 item couldn't be read, skipped") == 0 && strlen(line) < 40);
  app_sync();
  js_sync("plan-active", 7, -1);  // a sync completed after it was drawn: told
  CHECK(app_get()->ss.skipped_n == 0);
  fmt_waiting(line, sizeof line);
  CHECK(strcmp(line, "1 item couldn't be read, skipped") != 0);
}

// A skipped Start: the watch's own workout it began is no longer there (the live workout is worked
// out again), whatever the sync then brings.
TEST(skip_reworks_live_workout) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  CHECK(app_get()->live == LIVE_OWN);
  make_front_invalid();
  fake_connected = true;
  app_sync();
  CHECK(app_get()->ss.skipped_n == 1 && !core_live_running(app_get()->live));
  CHECK(screen_summary() == NULL);  // not "Ended on your phone" (code R5)
}

// The reconcile after a skip cannot be done: no exchange this time (code R6).
TEST(skip_with_failed_reconcile_holds_the_exchange) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  make_front_invalid();
  fake_connected = true;
  fail_reconcile_buffer(1);
  int before = NSENT;
  app_sync();
  CHECK(app_get()->ss.skipped_n == 1 && app_get()->unconfirmed && NSENT == before);
  fail_40k_off();
  app_sync();
  CHECK(!app_get()->unconfirmed && NSENT == before + 1);
}

// 10c code r2 R5: the reconcile after a skipped Start fails; its retry still shows no summary.
TEST(skip_reconcile_retried_shows_no_summary) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  CHECK(app_get()->live == LIVE_OWN);
  make_front_invalid();
  fake_connected = true;
  fail_reconcile_buffer(1);
  app_sync();  // skipped; its reconcile gets no buffer
  CHECK(app_get()->ss.skipped_n == 1 && app_get()->unconfirmed);
  fail_40k_off();
  app_sync();  // the retry
  CHECK(!app_get()->unconfirmed && !core_live_running(app_get()->live));
  CHECK(screen_summary() == NULL);  // not "Ended on your phone"
}

// 10c code r2 R7: the note's count is full (99); a skip after the note was drawn still waits.
TEST(skip_after_a_full_note_waits_its_turn) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  app_get()->ss.skipped_n = 99;  // many told nowhere yet
  CHECK(app_save_session());
  char line[48];
  fmt_waiting(line, sizeof line);  // drawn: 99
  make_front_invalid();
  fake_connected = true;
  app_sync();  // one more skipped after the draw
  js_sync("plan-active", 7, -1);  // a sync completes
  CHECK(app_get()->ss.skipped_n >= 1);  // the new one is still to tell
}

// A tombstone left at the front by a failed header write: no exchange until it is drained (code R4).
TEST(front_tombstone_holds_the_exchange) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  make_front_invalid();
  fake_connected = true;
  fake_fail_key = KEY_OUTBOX;  // the header after the tombstone fails
  int before = NSENT;
  app_sync();
  CHECK(app_get()->ss.skipped_n == 1 && NSENT == before && app_get()->h.sent == app_get()->h.end - 1);
  app_sync();  // drained now
  CHECK(NSENT == before + 1 && app_get()->h.sent == app_get()->h.end);
}

// A skip after the note was drawn is not cleared with it (code R7): two bad records; the first skip's
// exchange gets no answer, the note shows 1, then the second skip, then a sync completes.
TEST(skip_after_the_note_waits_its_turn) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  uint32_t a = app_get()->h.sent;
  for (uint32_t pos = a; pos < a + 2; pos++) {
    CoreEvent e;
    uint32_t key = KEY_EVENTS + pos % CORE_OUTBOX_MAX;
    CHECK(fake_read(key, &e, sizeof e) == (int)sizeof e);
    e.ei = 30;
    CHECK(fake_write(key, &e, sizeof e));
  }
  fake_connected = true;
  app_sync();  // the first skip; its exchange goes unanswered
  CHECK(app_get()->ss.skipped_n == 1);
  char line[48];
  fmt_waiting(line, sizeof line);  // the note shows 1
  fake_advance((CORE_LINK_SECONDS + 1) * 1000);  // the exchange gives up; the next sync start skips again
  app_sync();  // (or this one, if the 15 s sync has not come yet)
  CHECK(app_get()->ss.skipped_n == 2);
  js_sync("plan-active", 7, -1);
  CHECK(app_get()->ss.skipped_n == 1);  // the one shown is told; the other still waits
}

// The watched slot reads well: the watch ends at once, in storage, not only at the next sync (code R2).
TEST(watch_end_saved_soon) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  uint32_t key = KEY_EVENTS + app_get()->h.sent % CORE_OUTBOX_MAX;
  CoreEvent keep;
  CHECK(fake_read(key, &keep, sizeof keep) == (int)sizeof keep);
  FAKE[key].used = false;  // it does not read
  fake_connected = true;
  app_sync();
  CHECK(app_get()->ss.blk_since);
  CHECK(fake_write(key, &keep, sizeof keep));  // it reads again
  fake_connected = false;
  app_changed();  // the counts read it: the watch ends, saved
  CoreSession d;
  CHECK(core_session_load(&STORE, &d) && !d.blk_since && !app_get()->ss.blk_since);
}

TEST(launch_counted) {
  paired(7, "plan-asleep");
  uint32_t n = app_get()->ss.launches;
  relaunch();
  relaunch();
  CHECK(app_get()->ss.launches == n + 2);
  CoreSession d;
  CHECK(core_session_load(&STORE, &d) && d.launches == n + 2);
}

// --- Review T7 R5: short of memory is not taken for "no such workout".

TEST(launch_short_of_memory_reconciles_before_next_exchange) {
  paired(7, "plan-asleep");
  fail_reconcile_buffer(1);  // the launch's reconcile gets no buffer
  relaunch();
  CHECK(app_get()->unconfirmed);
  int before = NSENT;
  app_sync();  // done first now, with memory back
  CHECK(!app_get()->unconfirmed && NSENT == before + 1);
}

TEST(own_workout_kept_when_plan_comes_short_of_memory) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  fake_connected = true;
  app_sync();
  char wid[CORE_WID_LEN];
  uint32_t len = 0;
  CHECK(core_own_info(&STORE, wid, &len) == 1);
  fake_malloc_fail_from = 1;
  fake_malloc_fail_size = len;  // no memory for the own template's bytes while the plan is taken
  fake_malloc_fails = -1;
  CoreSession ss = app_get()->ss;
  js_sync("plan-asleep", 7, -1);  // the phone took the Start but runs nothing yet
  fake_malloc_fails = 0;
  fake_malloc_fail_size = 0;
  CHECK(app_get()->live == LIVE_OWN);  // still shown, at once (Task 7 fixes review R5)
  CHECK(memcmp(&app_get()->ss.wid_hash, &ss.wid_hash, sizeof ss.wid_hash) == 0);
  CHECK(app_get()->ss.sel_row == ss.sel_row && app_get()->ss.n_skips == ss.n_skips);
  CHECK(app_get()->transition == 0);  // not "ended on your phone"
  CHECK(app_get()->unsent_other == 1);  // nothing settled while the watch could not show it right
  CHECK(app_get()->unconfirmed);
  app_sync();  // rebuilt first, with memory back
  CHECK(app_get()->live == LIVE_OWN);
  relaunch();
  CHECK(app_get()->live == LIVE_OWN);
}

// The own template's bytes, or its pointer, can't be read at some read while a plan is shown: the
// workout is not taken for gone (Task 7 fixes review R5, also a later read than the first).
TEST(own_workout_kept_when_its_template_read_fails) {
  for (int key = 0; key < 2; key++)
  for (int skip = 0; skip < 4; skip++) {
  fresh();
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  CoreWorkout *w = &app_get()->plan->workout;
  CoreEvent ev;
  core_make_set_event(&ev, w, 0, 0, SIDE_NONE, 1000, 5, 0, 3, 1800000050, 0, 0, 0);
  CHECK(app_record(&ev) == OB_OK);
  CHECK(w->entries[0].sets[0].flags & SET_DONE);
  fake_connected = true;
  app_sync();
  fake_read_fail_key = key ? KEY_OWN_PTR : KEY_OWN;
  fake_read_fail_skip = skip;
  js_sync("plan-asleep", 7, -1);
  fake_read_fail_key = -1;
  fake_read_fail_skip = 0;
  CHECK(app_get()->live == LIVE_OWN && app_get()->transition == 0);
  CHECK(app_get()->plan->workout.entries[0].sets[0].flags & SET_DONE);
  app_sync();
  CHECK(app_get()->live == LIVE_OWN);
  }
}

// A plan stored but not yet shown (the Start's template unreadable): Start never records the routine
// shown with another routine's template (Task 7 fixes review, third round).
TEST(start_while_plan_not_shown_keeps_shown_routine) {
  paired(7, "plan-asleep");
  fake_connected = false;  // an earlier workout leaves its template in the own slot
  CHECK(app_start());
  CoreEvent ev;
  core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
  CHECK(app_record(&ev) == OB_OK);
  fake_connected = true;
  app_sync();
  js_sync("plan-asleep", 7, -1);
  app_sync();
  fake_read_fail_key = KEY_OWN;
  js_sync("plan-restday", 7, -1);  // stored; the watch still shows the asleep plan's routine
  fake_read_fail_key = -1;
  char shown[sizeof app_get()->plan->template_.name];
  snprintf(shown, sizeof shown, "%s", app_get()->plan->template_.name);
  fake_connected = false;
  if (app_start()) {
    relaunch();
    CHECK(app_get()->live == LIVE_OWN && strcmp(app_get()->plan->workout.name, shown) == 0);
  }
}

TEST(start_short_of_memory_still_starts) {
  paired(7, "plan-asleep");
  fake_connected = false;
  fake_malloc_fail_from = CORE_PLAN_MAX;
  fake_malloc_fails = -1;
  bool started = app_start();
  fake_malloc_fails = 0;
  // either nothing happened, or the workout runs: never a Start sent for a workout not shown
  if (started) CHECK(app_get()->live == LIVE_OWN && strcmp(app_get()->plan->workout.name, template_name("plan-asleep")) == 0);
  else CHECK(app_get()->unsent_other == 0);
}

// --- Review T7 R6: the system's "sent" or "failed" for a message is only taken for the message that
// went out, never for the next exchange's.

static int sent_with_sync(uint32_t batch) {
  int n = 0;
  for (int i = 0; i < NSENT; i++) {
    int32_t b;
    if (num_of(&SENT[i], MESSAGE_KEY_SYNC, &b) && (uint32_t)b == batch) n++;
  }
  return n;
}

// Sync A's SYNC is on its way when the watch gives up on A (30 s) and begins B, whose SYNC finds the
// outbox busy. A's late "sent" must not count as B's.
static uint32_t a_given_up_b_busy(void) {
  paired(7, "plan-asleep");
  app_sync();
  uint32_t a = last_exchange();
  CHECK(IN_FLIGHT && a);
  fake_advance(30800);  // A expires at 30.5 s; B begins 0.2 s later and is told BUSY
  CHECK(app_get()->link.active && app_get()->link.batch != a);
  CHECK(sent_with_sync(app_get()->link.batch) == 0);  // B has sent nothing yet
  return a;
}

TEST(late_sent_of_old_sync_not_taken_for_next) {
  a_given_up_b_busy();
  uint32_t b = app_get()->link.batch;
  CHECK(phone_takes());  // A's "sent" arrives late
  fake_advance(1000);    // B's retry
  CHECK(sent_with_sync(b) == 1 && IN_FLIGHT);
}

TEST(late_failure_of_old_sync_not_counted_for_next) {
  a_given_up_b_busy();
  uint32_t b = app_get()->link.batch;
  CHECK(phone_refuses(APP_MSG_SEND_TIMEOUT));  // A's "failed" arrives late
  fake_advance(1000);
  CHECK(sent_with_sync(b) == 1);
  // B has three tries (RETRIES 2): the BUSY was one, this refusal the second, so one more goes out
  CHECK(phone_refuses(APP_MSG_SEND_TIMEOUT));
  fake_advance(1000);
  CHECK(sent_with_sync(b) == 2);
  CHECK(app_get()->link.active && app_get()->link.batch == b);
}

// --- Review T7 R7: storage is used only once its layout check fully succeeded.

// Close, then open with storage as it is; what app_init said.
static int reopen(void) {
  link_deinit();
  app_deinit();
  memset(&s_app, 0, sizeof s_app);
  s_buf = NULL;
  s_every = s_expiry = s_next = s_pick_timer = NULL;
  s_rest_timer = NULL;
  s_warned = s_rest_unsaved = s_no_alarm = false;
  s_warned_gen = 0;
  s_warn_set = s_wake_held = s_woke = s_launch_due = false;
  s_warn_set_gen = 0;
  s_wake_cookie = 0;
  s_woke_wid = s_launch_at = 0;
  WOKE_AT_REFRESH = BUZZ_REFRESH_SEEN = false;
  memset(&s_out, 0, sizeof s_out);
  s_retry = NULL;
  memset(TIMERS, 0, sizeof TIMERS);
  IN_FLIGHT = OUT_BEGUN = false;
  int r = app_init();
  if (r == APP_OK) link_init();
  return r;
}

TEST(version_write_failure_stops_launch) {
  fake_reset();
  fake_fail_key = KEY_VERSION;
  CHECK(reopen() == APP_NO_STORAGE);
  CHECK(!HR_PENDING);  // a launch that stops here still gives back the last run's sample period (T11 r2 R4)
  CHECK(reopen() == APP_OK);  // the next open works
  CHECK(persist_read_int(KEY_VERSION) == STORE_VERSION);
}

// T11 r2 R4: no memory for the plan at launch: the period is given back before the error screen.
TEST(launch_without_memory_gives_the_period_back) {
  paired(7, "plan-asleep");
  fake_malloc_fail_from = sizeof(CorePlan);
  fake_malloc_fail_size = sizeof(CorePlan);
  fake_malloc_fails = 1;
  CHECK(reopen() == APP_NO_MEMORY);
  CHECK(!HR_PENDING);
  fake_malloc_fail_from = 0;
  fake_malloc_fail_size = 0;
  CHECK(reopen() == APP_OK);
}

TEST(old_layout_not_blessed_until_cleared) {
  paired(7, "plan-asleep");
  int32_t old = STORE_VERSION + 1;  // data of another layout
  CHECK(persist_write_int(KEY_VERSION, old) == 4);
  CHECK(persist_exists(KEY_OUTBOX));
  fake_fail_key = KEY_OUTBOX;  // its outbox header will not go
  CHECK(reopen() == APP_NO_STORAGE);
  CHECK(persist_read_int(KEY_VERSION) == old);  // still marked as the old layout
  CHECK(reopen() == APP_OK);  // cleared this time
  CHECK(persist_read_int(KEY_VERSION) == STORE_VERSION);
  CHECK(app_get()->h.pair == 0 && app_needs_pairing());  // nothing of the old layout was read
}


// --- Task 8: the screens' decisions (screen.c) and the pick's state

static uint32_t sel_on(int ei) {  // select entry ei's set to do, as the screen keeps it
  const CoreWorkout *w = &app_get()->plan->workout;
  int si = core_set_index(w, &app_get()->ss, ei, -1);
  app_get()->ss.sel_row = core_row_key(w, ei, si);
  return app_get()->ss.sel_row;
}

TEST(start_kinds) {
  paired(7, "plan-asleep");
  CHECK(screen_start_kind() == START_ROUTINE);
  fresh();
  paired(7, "plan-active");
  CHECK(screen_start_kind() == START_CONTINUE);
  fresh();
  paired(7, "plan-restday");
  CHECK(screen_start_kind() == START_NONE);
  CHECK(screen_others_count() == 3);  // the other routines are still offered
  fresh();
  paired(7, "plan-asleep");
  js_status(0, LINK_OK, 9);  // a new pairing, its plan not here yet
  CHECK(screen_start_kind() == START_SYNCING);
  // review T8 R9: a template JS marks phone-only has no ids (one had a comma): "on your phone"
  fresh();
  paired(7, "plan-asleep");
  app_get()->plan->template_.rids[0] = 0;
  app_get()->plan->template_.flags |= WK_PHONE_ONLY;
  CHECK(screen_start_kind() == START_ON_PHONE);
  CHECK(!screen_start_select() && app_get()->live != LIVE_OWN);
}

// review T8 R10: a side's own numbers as JS resolved them, a zero kept (not the row's in its place)
TEST(set_side_values_kept_as_sent) {
  paired(7, "plan-active");
  CoreSet *s = &app_get()->plan->workout.entries[1].sets[0];  // the lunge: L done, R up
  s->wr = 0;
  s->rr = 0;
  sel_on(1);
  const SetView *v = screen_set();
  CHECK(v->side == SIDE_R && v->w == 0 && v->r == 0);
}

TEST(start_select_starts_today) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(screen_start_select());
  CHECK(app_get()->live == LIVE_OWN && strcmp(app_get()->plan->workout.name, template_name("plan-asleep")) == 0);
  CHECK(screen_start_kind() == START_CONTINUE);
  CHECK(screen_start_select());  // Continue: to the set, nothing new started
  CHECK(app_get()->unsent_other == 1);
}

// review T8 R2: Start acts on the rows as drawn: a list changed since gives another signature
TEST(start_signature_follows_the_list) {
  paired(7, "plan-asleep");
  uint32_t drawn = screen_start_sig();
  CHECK(drawn == screen_start_sig());
  CoreRoutine t = app_get()->plan->others[0];  // the phone reorders two routines
  app_get()->plan->others[0] = app_get()->plan->others[1];
  app_get()->plan->others[1] = t;
  CHECK(screen_start_sig() != drawn);
  drawn = screen_start_sig();
  snprintf(app_get()->plan->template_.rids, sizeof app_get()->plan->template_.rids, "r-other");
  CHECK(screen_start_sig() != drawn);  // today's routine changed
}

TEST(others_grouped_by_folder) {
  paired(7, "plan-asleep");
  CorePlan *p = app_get()->plan;
  snprintf(p->others[0].folder, sizeof p->others[0].folder, "B");
  snprintf(p->others[1].folder, sizeof p->others[1].folder, "A");
  snprintf(p->others[2].folder, sizeof p->others[2].folder, "B");
  CHECK(screen_others_count() == 3);
  CHECK(screen_other_at(0) == 0 && screen_other_at(1) == 2 && screen_other_at(2) == 1);
}

TEST(pick_waits_for_running_sync) {
  paired(7, "plan-asleep");
  app_sync();  // a sync on its way, unanswered
  CHECK(app_get()->link.active);
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_WAITING);  // not "Busy"
  js_sync("plan-asleep", 7, -1);
  fake_advance(500);  // the pick goes once the sync is over
  CHECK(app_get()->pick == PICK_ASKING && app_get()->link.active);
  js_pick("plan-asleep", 7);
  CHECK(app_get()->pick == PICK_READY && app_get()->picked);
  CHECK(strcmp(app_get()->plan->template_.name, PICK_NAME) == 0);
}

// review T8 R6: a pairing change ends a pick, asked or waiting: its ids are not sent under the new one
TEST(pick_dropped_on_pairing_change) {
  paired(7, "plan-asleep");
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_ASKING);
  js_status(app_get()->link.batch, LINK_OK, 9);  // the phone answers for another account
  CHECK(app_get()->pick == PICK_FAILED && !app_get()->pick_rids[0]);
  fake_advance(500);
  CHECK(!app_get()->link.active || app_get()->link.kind == XCH_SYNC);
  fresh();
  paired(7, "plan-asleep");
  app_sync();
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_WAITING);
  js_status(0, LINK_OK, 9);  // re-paired on the phone meanwhile
  CHECK(app_get()->pick == PICK_FAILED && !app_get()->pick_rids[0]);
  fake_advance(500);
  CHECK(!app_get()->link.active || app_get()->link.kind == XCH_SYNC);
}

// review T8 R7: a queued pick goes before the periodic sync; its failure reaches the screen; it gives
// up 30 s after it was chosen (the plan: "Asking your phone..." for up to 30 s)
TEST(queued_pick_goes_first_and_ends) {
  paired(7, "plan-asleep");
  app_sync();
  app_pick(PICK_RIDS);
  js_sync("plan-asleep", 7, -1);  // the sync ends: the pick is due in 200 ms
  app_sync();                     // the 15 s tick comes first
  CHECK(app_get()->pick == PICK_ASKING && app_get()->link.kind == XCH_PICK);
  fresh();
  paired(7, "plan-asleep");
  app_sync();
  app_pick(PICK_RIDS);
  js_sync("plan-asleep", 7, -1);
  fake_connected = false;  // gone in the handoff
  int seen = REFRESHES;
  fake_advance(500);
  CHECK(app_get()->pick == PICK_FAILED && REFRESHES > seen);
  fresh();
  paired(7, "plan-asleep");
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_ASKING);
  fake_advance(29000);
  CHECK(app_get()->pick == PICK_ASKING);
  fake_advance(1500);
  CHECK(app_get()->pick == PICK_FAILED);
  fresh();
  paired(7, "plan-asleep");
  app_sync();  // a sync the phone never answers
  app_pick(PICK_RIDS);
  fake_advance(30100);  // the pick's 30 s are up while it still waits
  CHECK(app_get()->pick == PICK_FAILED);
}

TEST(pick_cancelled_answer_changes_nothing) {
  paired(7, "plan-asleep");
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_ASKING);
  app_pick_cancel();
  CHECK(app_get()->pick == PICK_IDLE && !app_get()->link.active);
  js_pick("plan-asleep", 7);  // too late
  CHECK(!app_get()->picked && strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
  app_sync();
  app_pick(PICK_RIDS);
  app_pick_cancel();  // waiting behind the sync: just forgotten
  CHECK(app_get()->pick == PICK_IDLE);
  js_sync("plan-asleep", 7, -1);
  fake_advance(500);
  CHECK(!app_get()->link.active);
}

TEST(pick_changed_or_failed_said) {
  paired(7, "plan-asleep");
  app_pick(PICK_RIDS);
  uint32_t b = last_exchange();
  phone_takes_all();
  js_status(b, LINK_OK, 7);
  in_begin(b);
  in_int(MESSAGE_KEY_PICKED, 0);
  in_deliver();
  CHECK(app_get()->pick == PICK_CHANGED);
  fake_connected = false;
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_FAILED);
}

TEST(set_shows_the_open_row) {
  paired(7, "plan-active");
  CHECK(screen_set()->ei == app_get()->plan->workout.cur);  // nothing selected: the phone's exercise
  sel_on(0);
  const SetView *v = screen_set();
  CHECK(v->kind == SET_ROW && v->ei == 0 && v->si == 1);  // the bench press's first set is done
  CHECK(v->set_no == 2 && v->set_of == 2 && v->focus == BOX_W && v->has == (BOX_W | BOX_R));
  const CoreSet *row = &app_get()->plan->workout.entries[0].sets[1];
  CHECK(v->w == row->w && v->r == row->r);
}

TEST(set_turn_then_log_moves_on) {
  paired(7, "plan-active");
  sel_on(0);
  const SetView *v = screen_set();
  int32_t w0 = v->w;
  screen_set_turn(1);
  screen_set_turn(1);
  CHECK(screen_set()->w == core_step_weight(w0, app_get()->plan->workout.entries[0].step, UNIT_KG, 2));
  screen_set_switch();
  CHECK(screen_set()->focus == BOX_R);
  int r0 = screen_set()->r;
  screen_set_turn(-1);
  int32_t w = screen_set()->w;
  CHECK(screen_set_select() == OB_OK);
  const CoreSet *row = &app_get()->plan->workout.entries[0].sets[1];
  CHECK((row->flags & SET_DONE) && row->w == w && row->r == r0 - 1);
  app_get()->plan->workout.entries[1].sets[0].flags &= (uint8_t)~SET_L_DONE;  // the fixture's L is done
  v = screen_set();
  CHECK(v->ei == 1 && v->side == SIDE_L && v->focus == BOX_W);  // the lunge, left first
  CHECK(screen_set_select() == OB_OK);
  CHECK(screen_set()->ei == 1 && screen_set()->side == SIDE_R);  // then right, no other exercise between
  CHECK(screen_set_select() == OB_OK);
  CHECK(screen_set()->ei == 2);
}

TEST(set_superset_partner_and_lb) {
  paired(7, "plan-active");
  const CoreWorkout *w = &app_get()->plan->workout;
  sel_on(3);
  CHECK(screen_set()->ei == 3 && screen_set()->partner == 4);
  sel_on(2);  // the lb exercise moves on its own grid
  int32_t w0 = screen_set()->w;
  screen_set_turn(1);
  CHECK(screen_set()->w == core_step_weight(w0, w->entries[2].step, UNIT_LB, 1));
}

TEST(set_hold_logs_seconds) {
  paired(7, "plan-active");
  sel_on(5);
  const SetView *v = screen_set();
  CHECK(v->kind == SET_ROW && v->has == BOX_S && v->focus == BOX_S);
  CHECK(screen_hold_begin());
  CHECK(screen_hold_stop(42) == OB_OK);
  const CoreSet *row = &app_get()->plan->workout.entries[5].sets[0];
  CHECK((row->flags & SET_DONE) && row->sec == 42);
}

TEST(set_cardio_passed_over) {
  paired(7, "plan-active");
  sel_on(6);
  CHECK(screen_set()->kind == SET_PHONE);
  CHECK(screen_set_select() == OB_OK);
  CHECK(core_is_passed(&app_get()->ss, &app_get()->plan->workout, 6));
  CHECK(screen_set()->ei != 6);
}

TEST(set_skip_moves_on) {
  paired(7, "plan-active");
  sel_on(0);
  CHECK(screen_set()->ei == 0);
  CHECK(screen_set_skip() == OB_OK);
  CHECK(screen_set()->ei == 1);  // Skip set advances with si = -1 (Task 1 note)
  CHECK(app_get()->unsent_sets == 0);  // nothing logged
  sel_on(1);  // the lunge, its right side up: Skip set passes the whole row, not to its other side
  CHECK(screen_set()->side == SIDE_R);
  CHECK(screen_set_skip() == OB_OK);
  CHECK(screen_set()->ei == 2 && app_get()->unsent_sets == 0);
}

TEST(set_edit_kept_through_a_sync) {
  paired(7, "plan-active");
  screen_set();
  screen_set_turn(3);
  int32_t w = screen_set()->w;
  app_sync();
  js_sync("plan-active", 7, -1);  // the workout rebuilt in place
  CHECK(screen_set()->w == w);
}

// A sync replaces the workout between drawing a set and Select: nothing is logged against the wrong
// workout or row.
TEST(set_select_after_workout_swapped) {
  paired(7, "plan-active");
  screen_set();
  app_sync();
  js_sync("plan-other", 7, -1);  // the phone now runs another workout
  int before = app_get()->unsent_sets;
  CHECK(screen_set_select() == SCREEN_GONE);
  CHECK(app_get()->unsent_sets == before);
}

TEST(set_select_after_row_done_on_phone) {
  paired(7, "plan-active");
  sel_on(0);
  const SetView *v = screen_set();
  CHECK(v->ei == 0 && v->si == 1);
  // the phone ticks that row meanwhile
  app_get()->plan->workout.entries[0].sets[1].flags |= SET_DONE;
  int before = app_get()->unsent_sets;
  CHECK(screen_set_select() == SCREEN_MOVED);
  CHECK(app_get()->unsent_sets == before);
  CHECK(screen_set()->ei == 1);
}

TEST(hold_stop_after_workout_swapped) {
  paired(7, "plan-active");
  sel_on(5);
  screen_set();
  CHECK(screen_hold_begin());
  app_sync();
  js_sync("plan-other", 7, -1);
  CHECK(screen_hold_stop(30) == SCREEN_GONE);
}

// Every button acts on the view as drawn (screen_set_last), never on one made at the press: Up,
// long Select and Hold after the phone moved the row change nothing (Task 8 advisor, ui_set.c).
TEST(buttons_act_on_the_drawn_view) {
  paired(7, "plan-active");
  sel_on(0);
  screen_set();  // drawn: bench, set 2
  int w0 = app_get()->plan->workout.entries[0].sets[1].w;
  app_get()->plan->workout.entries[0].sets[1].flags |= SET_DONE;  // the phone ticks it meanwhile
  CHECK(screen_set_last()->ei == 0);  // a handler reads what was drawn
  CHECK(screen_set_turn(1) == SCREEN_MOVED);
  CHECK(screen_set_switch() == SCREEN_MOVED);
  const SetView *v = screen_set();  // the redraw: the lunge, untouched by the presses
  CHECK(v->ei == 1 && v->focus == BOX_W && v->w == app_get()->plan->workout.entries[1].sets[0].w);
  CHECK(app_get()->plan->workout.entries[0].sets[1].w == w0);
  CHECK(screen_set_turn(1) == 0 && screen_set_switch() == 0);  // drawn and current agree
  sel_on(5);
  screen_set();  // drawn: the plank
  app_get()->plan->workout.entries[5].sets[0].flags |= SET_DONE;
  CHECK(!screen_hold_begin());  // no hold for a set the phone logged
}

// review T8 R1: a sync puts the drawn set at another index and another set where it was: Select
// logs the set drawn, at its place now, with the numbers drawn.
TEST(set_reordered_logs_the_drawn_set) {
  paired(7, "plan-active");
  CoreEntry *e = &app_get()->plan->workout.entries[0];
  e->sets[0].flags &= (uint8_t)~SET_DONE;  // both bench rows open
  sel_on(0);
  app_get()->ss.sel_row = core_row_key(&app_get()->plan->workout, 0, 1);
  const SetView *v = screen_set();
  CHECK(v->si == 1);
  char drawn[CORE_SID_LEN];
  snprintf(drawn, sizeof drawn, "%s", e->sets[1].sid);
  int32_t w = v->w;
  CoreSet t = e->sets[0];  // the phone reorders the two
  e->sets[0] = e->sets[1];
  e->sets[1] = t;
  fake_connected = false;
  CHECK(screen_set_select() == OB_OK);
  CoreEvent ev = last_event();
  CHECK(strcmp(ev.sid, drawn) == 0 && ev.si == 0 && ev.w == w);
}

// review T8 R1: the same row now wants other boxes or another unit: not what was drawn
TEST(set_unit_changed_refused) {
  paired(7, "plan-active");
  sel_on(2);  // Cable Row, lb
  screen_set();
  app_get()->plan->workout.entries[2].unit = UNIT_KG;
  int before = app_get()->unsent_sets;
  CHECK(screen_set_select() == SCREEN_MOVED && app_get()->unsent_sets == before);
}

// review T8 R2: Set belongs to the workout it was opened for; another one means Start again
TEST(set_bound_to_its_workout) {
  paired(7, "plan-active");
  screen_set_open();
  CHECK(screen_set_bound() && screen_set()->kind == SET_ROW);
  app_sync();
  js_sync("plan-other", 7, -1);  // "Other day" now runs
  CHECK(!screen_set_bound());
  CHECK(screen_set()->kind == SET_NONE);
  CHECK(screen_set_select() == SCREEN_GONE);
}

// review T8 R3: a skip or a pass is kept only with its save; else nothing changed and it says so
TEST(skip_and_pass_need_their_save) {
  paired(7, "plan-active");
  sel_on(0);
  screen_set();
  CoreSession was = app_get()->ss;
  fake_fail_key = KEY_SESSION;
  CHECK(screen_set_skip() == OB_FAIL);
  CHECK(memcmp(&was, &app_get()->ss, sizeof was) == 0);
  sel_on(6);  // the treadmill: Select passes it
  CHECK(screen_set()->kind == SET_PHONE);
  was = app_get()->ss;
  fake_fail_key = KEY_SESSION;
  CHECK(screen_set_select() == OB_FAIL);
  CHECK(memcmp(&was, &app_get()->ss, sizeof was) == 0);
  CHECK(screen_set_select() == OB_OK && !core_is_passed(&was, &app_get()->plan->workout, 6) &&
        core_is_passed(&app_get()->ss, &app_get()->plan->workout, 6));
}

// review T8 r2 R1: an edit belongs to the set as it was: another unit or other boxes start afresh
TEST(draft_dropped_when_the_set_changes_kind) {
  paired(7, "plan-active");
  sel_on(0);
  const SetView *v = screen_set();
  int32_t row_w = v->w;
  screen_set_turn(1);
  CHECK(screen_set()->w != row_w);  // edited
  app_get()->plan->workout.entries[0].unit = UNIT_LB;
  CHECK(screen_set()->w == row_w);  // another unit: the row's own number again
}

// review T8 r2: a selection that did not save still names the row just logged: the next one is
// found from there (a superset's partner), now and after a relaunch
TEST(next_found_from_the_row_logged) {
  paired(7, "plan-active");
  CoreWorkout *w = &app_get()->plan->workout;
  uint32_t key = sel_on(3);  // Sit-Up, group 1 with Assisted Pull-Up
  int si = core_set_index(w, &app_get()->ss, 3, -1);
  w->entries[3].sets[si].flags |= SET_DONE;  // logged; the save of the next selection failed
  CHECK(app_get()->ss.sel_row == key);
  CHECK(screen_set()->ei == 4);  // the partner, not the phone's current exercise
}

// review T8 r2: a per-side row moved behind another open row keeps its second side next
TEST(per_side_row_keeps_its_other_side_after_reorder) {
  paired(7, "plan-active");
  CoreEntry *e = &app_get()->plan->workout.entries[1];
  e->sets[0].flags &= (uint8_t)~(SET_L_DONE | SET_R_DONE | SET_DONE);
  e->sets[1] = e->sets[0];
  snprintf(e->sets[1].sid, sizeof e->sets[1].sid, "s3b");
  e->n_sets = 2;
  sel_on(1);
  app_get()->ss.sel_row = core_fnv("s3");
  CHECK(screen_set()->si == 0 && screen_set()->side == SIDE_L);
  CoreSet t = e->sets[0];  // the phone puts the other row first
  e->sets[0] = e->sets[1];
  e->sets[1] = t;
  fake_connected = false;
  CHECK(screen_set_select() == OB_OK);
  const SetView *v = screen_set();
  CHECK(v->ei == 1 && v->si == 1 && v->side == SIDE_R);
}

// review T8 r2: a Stop that did not save keeps the hold and its seconds for another try
TEST(hold_stop_kept_when_not_saved) {
  paired(7, "plan-active");
  sel_on(5);
  screen_set();
  CHECK(screen_hold_begin());
  fake_fail_key = KEY_OUTBOX;
  CHECK(screen_hold_stop(42) == OB_FAIL);
  CHECK(screen_hold_stop(42) == OB_OK);
  CHECK(last_event().sec == 42);
}

// review T8 r2 R2: which folder a routine is under is part of what Start showed
TEST(start_signature_has_folders) {
  paired(7, "plan-asleep");
  CorePlan *p = app_get()->plan;
  snprintf(p->others[0].folder, sizeof p->others[0].folder, "F");
  snprintf(p->others[1].folder, sizeof p->others[1].folder, "F");
  snprintf(p->others[2].folder, sizeof p->others[2].folder, "G");
  uint32_t drawn = screen_start_sig();
  snprintf(p->others[1].folder, sizeof p->others[1].folder, "G");  // same order, other folders
  CHECK(screen_start_sig() != drawn);
}

// review T8 r2 R6: the phone says unpaired: a waiting pick is over, not sent later
TEST(pick_dropped_on_unpair) {
  paired(7, "plan-asleep");
  app_sync();
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_WAITING);
  js_status(app_get()->link.batch, LINK_UNPAIRED, 0);
  fake_advance(500);
  CHECK(app_get()->pick == PICK_FAILED && !(app_get()->link.active && app_get()->link.kind == XCH_PICK));
}

// review T8 r2 R7: the handoff timer of an earlier sync finds the link busy: the pick keeps waiting
TEST(pick_waits_through_a_stale_handoff) {
  paired(7, "plan-asleep");
  app_sync();
  app_sync();  // asked again while busy: a sync follows this one
  js_sync("plan-asleep", 7, -1);  // over: the next is due in 200 ms
  app_sync();  // the 15 s tick takes the link in the gap
  CHECK(app_get()->link.active);
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_WAITING);
  fake_advance(300);  // the old handoff fires
  CHECK(app_get()->pick == PICK_WAITING);
  js_sync("plan-asleep", 7, -1);
  fake_advance(300);
  CHECK(app_get()->pick == PICK_ASKING && app_get()->link.kind == XCH_PICK);
}

// review T8 r3 R12: a pick ended by an unpair heard on its own: its answer, come late, is not installed,
// and Back ends its exchange
TEST(dropped_pick_answer_not_installed) {
  paired(7, "plan-asleep");
  app_pick(PICK_RIDS);
  CHECK(app_get()->pick == PICK_ASKING);
  phone_takes_all();
  uint32_t b = last_exchange();
  js_status(b, LINK_OK, 7);  // the phone took the pick
  js_status(0, LINK_UNPAIRED, 0);  // then unpaired, on its own
  CHECK(app_get()->pick == PICK_FAILED);
  app_pick_cancel();  // Back on Asking
  CHECK(!(app_get()->link.active && app_get()->link.kind == XCH_PICK));
  size_t len = fixture("plan-asleep", BYTES);
  rename_routine(BYTES, len);
  rekey(BYTES, len, 7);
  js_plan(b, BYTES, len);  // the old answer arrives
  CHECK(!app_get()->picked && strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
}
// the same with no Back: the exchange still open, its answer refused
TEST(dropped_pick_answer_refused_while_open) {
  paired(7, "plan-asleep");
  app_pick(PICK_RIDS);
  phone_takes_all();
  uint32_t b = last_exchange();
  js_status(b, LINK_OK, 7);
  js_status(0, LINK_UNPAIRED, 0);
  size_t len = fixture("plan-asleep", BYTES);
  rename_routine(BYTES, len);
  rekey(BYTES, len, 7);
  js_plan(b, BYTES, len);
  CHECK(!app_get()->picked && strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
  CHECK(app_get()->pick == PICK_FAILED);
}


// --- Task 9: rest, its timer and alarm, following the phone

#define T0 1800000200000ull  // past the fixture phone rest's end (1800000150000): it is not followed
static uint64_t TL;  // the clock when the tests below start: after the pairing's sync
static void rest_ready(void) {
  fake_now_ms = T0;
  paired(7, "plan-active");
  TL = fake_now_ms;
}
static int log_bench(void) {  // Barbell Bench Press set 2: a 120 s rest follows (the next exercise)
  sel_on(0);
  screen_set();
  return screen_set_select();
}
static CoreSession *SS(void) { return &app_get()->ss; }
static bool LOSE_ALARM_AT_BOOT, ID_LOST_AT_BOOT;
static uint64_t BOOT_STEP_MS;
// The app closed, `after_ms` pass, and it opens again (by the wakeup `cookie` when `why` says so).
static void close_open(uint64_t after_ms, AppLaunchReason why, int32_t cookie) {
  link_deinit();
  app_deinit();
  memset(&s_app, 0, sizeof s_app);
  s_buf = NULL;
  s_every = s_expiry = s_next = s_pick_timer = NULL;
  s_rest_timer = NULL;
  s_warned = s_rest_unsaved = s_no_alarm = false;
  s_warned_gen = 0;
  s_warn_set = s_wake_held = s_woke = s_launch_due = false;
  s_warn_set_gen = 0;
  s_wake_cookie = 0;
  s_woke_wid = s_launch_at = 0;
  WOKE_AT_REFRESH = BUZZ_REFRESH_SEEN = false;
  memset(&s_out, 0, sizeof s_out);
  s_retry = NULL;
  memset(TIMERS, 0, sizeof TIMERS);
  IN_FLIGHT = OUT_BEGUN = false;
  fake_now_ms += after_ms;
  if (LOSE_ALARM_AT_BOOT) wakeup_cancel_all();
  LOSE_ALARM_AT_BOOT = false;
  if (ID_LOST_AT_BOOT) {  // the alarm's id never reached storage; the alarm stands
    CoreSession d;
    if (core_session_load(&STORE, &d)) {
      d.wakeup_id = -1;
      core_session_save(&STORE, &d);
    }
  }
  ID_LOST_AT_BOOT = false;
  LAUNCH = why;
  LAUNCH_COOKIE = cookie;
  LAUNCH_ID = alarm_one(NULL, NULL);
  fake_malloc_step_ms = BOOT_STEP_MS;  // the clock moving while the launch works
  boot();
  fake_malloc_step_ms = BOOT_STEP_MS = 0;
  LAUNCH = APP_LAUNCH_USER;
}

TEST(rest_after_logged_set_is_armed) {
  rest_ready();
  CHECK(!core_rest_running(SS()));  // control: the fixture's phone rest is over
  CHECK(log_bench() == OB_OK);
  CHECK(core_rest_running(SS()) && SS()->rest_end == TL / 1000 + 120 && SS()->rest_changed_ms == TL);
  time_t at;
  int32_t cookie;
  int id = alarm_one(&at, &cookie);
  CHECK(alarms_live() == 1 && (uint32_t)at == SS()->rest_end && cookie == (int32_t)SS()->rest_gen);
  CHECK(SS()->wakeup_id == id);
  relaunch();  // kept: in storage, and its alarm too
  CHECK(core_rest_running(SS()) && SS()->rest_end == TL / 1000 + 120);
  CHECK(alarms_live() == 1 && alarm_one(NULL, NULL) == id && NEXT_ALARM_ID == id);
}

TEST(no_rest_for_skip_pass_turn_or_timer_off) {
  rest_ready();
  sel_on(3);  // a superset turn: the sit-up, then the pull-up
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(!core_rest_running(SS()));
  sel_on(0);
  screen_set();
  CHECK(screen_set_skip() == OB_OK);
  CHECK(!core_rest_running(SS()));
  sel_on(6);  // cardio: passed
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(!core_rest_running(SS()) && alarms_live() == 0);
  fresh();
  rest_ready();
  app_get()->plan->workout.rest_s = 0;  // the phone's timer Off, no rest of the exercise's own
  app_get()->plan->workout.entries[0].rest_s = 0;
  CHECK(log_bench() == OB_OK);
  CHECK(!core_rest_running(SS()));
}

TEST(hold_stop_starts_rest) {
  rest_ready();
  sel_on(5);
  screen_set();
  CHECK(screen_hold_begin());
  CHECK(screen_hold_stop(50) == OB_OK);
  CHECK(core_rest_running(SS()) && SS()->rest_end == TL / 1000 + 45 && alarms_live() == 1);
}

TEST(timer_warns_then_ends_once) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  fake_advance(109000);
  CHECK(SHORT_PULSES == 0);
  fake_advance(2000);  // 10 s left
  CHECK(SHORT_PULSES == 1 && DOUBLE_PULSES == 0 && core_rest_running(SS()));
  fake_advance(10000);
  CHECK(DOUBLE_PULSES == 1 && !core_rest_running(SS()) && alarms_live() == 0);
  fake_advance(60000);
  CHECK(SHORT_PULSES == 1 && DOUBLE_PULSES == 1);
  relaunch();
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 1);
  fresh();
  rest_ready();
  app_get()->plan->settings &= (uint8_t)~OPT_REST_HAPTICS;  // the phone's rest haptics off
  CHECK(log_bench() == OB_OK);
  fake_advance(121000);
  CHECK(!core_rest_running(SS()) && SHORT_PULSES == 0 && DOUBLE_PULSES == 0);
}

TEST(plus_15_rearms_with_a_new_cookie) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  uint32_t gen = SS()->rest_gen, end = SS()->rest_end;
  screen_rest();
  CHECK(screen_rest_add(15) == OB_OK);
  time_t at;
  int32_t cookie;
  alarm_one(&at, &cookie);
  CHECK(SS()->rest_end == end + 15 && SS()->rest_gen == gen + 1);
  CHECK(alarms_live() == 1 && (uint32_t)at == end + 15 && cookie == (int32_t)gen + 1);
  screen_rest();
  fake_now_ms += 130000;  // 5 s left
  screen_rest();
  CHECK(screen_rest_add(-15) == OB_OK);  // a skip, silently
  CHECK(!core_rest_running(SS()) && alarms_live() == 0 && DOUBLE_PULSES == 0);
}

TEST(rest_press_acts_on_the_rest_drawn) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  screen_rest();
  CoreWorkout *w = &app_get()->plan->workout;  // the phone pauses it, newer
  w->rest_state = REST_PAUSED;
  w->phone_rest_left_s = 30;
  w->rest_at_ms = TL + 1000;
  fake_now_ms = TL + 2000;
  app_rest_follow();
  CHECK(core_rest_paused(SS()) && SS()->rest_left == 30 && alarms_live() == 0);
  CHECK(screen_rest_add(15) == SCREEN_MOVED);
  CHECK(screen_rest_skip() == SCREEN_MOVED);
  CHECK(core_rest_paused(SS()));
  const RestView *v = screen_rest();
  CHECK(v->kind == REST_PAUSED_VIEW && v->left == 30);
  CHECK(screen_rest_add(15) == 0 && core_rest_paused(SS()));  // paused: Up does nothing
  CHECK(screen_rest_skip() == OB_OK && !core_rest_paused(SS()) && SS()->rest_changed_ms == TL + 2000);
  CHECK(!screen_rest_up());
}

TEST(rest_change_not_saved_keeps_the_old) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  uint32_t end = SS()->rest_end, gen = SS()->rest_gen;
  int id = alarm_one(NULL, NULL);
  screen_rest();
  fake_fail_key = KEY_SESSION;
  CHECK(screen_rest_add(15) == OB_FAIL);
  CHECK(SS()->rest_end == end && SS()->rest_gen == gen && alarms_live() == 1 && alarm_one(NULL, NULL) == id);
  CHECK(screen_rest_add(15) == OB_OK);  // the next works, on the rest still drawn
}

TEST(logged_set_rest_unsaved_armed_once_saved) {
  rest_ready();
  CoreSession was = *SS();
  core_rest_set(SS(), TL + 120000, 120, TL);
  fake_fail_key = KEY_SESSION;
  CHECK(app_rest_commit(&was, true));  // kept, app-open only
  CHECK(core_rest_running(SS()) && alarms_live() == 0 && app_rest_no_alarm());
  CHECK(app_save_session());  // any later save: in storage, so armed
  CHECK(alarms_live() == 1 && !app_rest_no_alarm());
  // not saved at exit either: no alarm for a rest the next launch cannot know
  fresh();
  rest_ready();
  was = *SS();
  core_rest_set(SS(), TL + 120000, 120, TL);
  fake_fail_key = KEY_SESSION;
  CHECK(app_rest_commit(&was, true));
  fake_cut_at = fake_writes + 1;
  link_deinit();
  app_deinit();
  CHECK(alarms_live() == 0);
}

TEST(launch_rearms_a_missing_alarm_and_keeps_a_good_one) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int id = alarm_one(NULL, NULL);
  relaunch();
  CHECK(alarms_live() == 1 && alarm_one(NULL, NULL) == id);  // its own, at its end: kept
  LOSE_ALARM_AT_BOOT = true;  // lost after the exit's check: the launch puts it back
  close_open(1000, APP_LAUNCH_USER, 0);
  time_t at;
  int32_t cookie;
  alarm_one(&at, &cookie);
  CHECK(alarms_live() == 1 && (uint32_t)at == SS()->rest_end && cookie == (int32_t)SS()->rest_gen);
  CHECK(SS()->wakeup_id == alarm_one(NULL, NULL));
}

TEST(wakeup_launch_ends_rest_once_with_its_buzz) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int32_t gen = (int32_t)SS()->rest_gen;
  close_open(121000, APP_LAUNCH_WAKEUP, gen);
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 1 && alarms_live() == 0);
  close_open(1000, APP_LAUNCH_WAKEUP, gen);  // the same again: nothing
  CHECK(DOUBLE_PULSES == 1);
}

TEST(stale_cookie_launch_ends_nothing) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int32_t gen = (int32_t)SS()->rest_gen;
  screen_rest();
  CHECK(screen_rest_add(15) == OB_OK);  // a newer rest
  close_open(10000, APP_LAUNCH_WAKEUP, gen);
  CHECK(core_rest_running(SS()) && DOUBLE_PULSES == 0 && alarms_live() == 1);
  close_open(140000, APP_LAUNCH_WAKEUP, gen);  // the newer one is over meanwhile: it ends, silently
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 0 && alarms_live() == 0);
}

TEST(due_cookie_works_without_a_saved_id) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int32_t gen = (int32_t)SS()->rest_gen;
  ID_LOST_AT_BOOT = true;  // after the exit's check, so the launch meets the -1
  close_open(121000, APP_LAUNCH_WAKEUP, gen);
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 1);
}

TEST(overdue_rest_at_a_plain_launch_ends_silently) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  wakeup_cancel_all();  // refused or lost: no alarm came
  close_open(200000, APP_LAUNCH_USER, 0);
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 0 && alarms_live() == 0);
}

TEST(no_rest_no_alarm) {
  rest_ready();
  CHECK(wakeup_schedule((time_t)(TL / 1000 + 500), 99, false) > 0);  // one left over
  relaunch();
  CHECK(alarms_live() == 0);
}

TEST(workout_switch_clears_rest_and_alarm) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  CHECK(alarms_live() == 1);
  js_sync("plan-other", 7, -1);  // the phone runs another workout now
  CHECK(!core_rest_running(SS()) && alarms_live() == 0);
}

TEST(deferred_replay_touches_no_alarm) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int32_t gen = (int32_t)SS()->rest_gen;
  fail_reconcile_buffer(1);  // the launch's replay is put off
  close_open(121000, APP_LAUNCH_WAKEUP, gen);
  CHECK(app_get()->unconfirmed);
  CHECK(alarms_live() == 1 && DOUBLE_PULSES == 0);  // whose rest it is is not known yet
  fail_reconcile_buffer(1);  // closed and opened again, still short: exit touched nothing
  close_open(1000, APP_LAUNCH_USER, 0);
  CHECK(app_get()->unconfirmed && alarms_live() == 1);
  app_sync();  // the replay done before the exchange: now the overdue rest ends, silently
  CHECK(!app_get()->unconfirmed && !core_rest_running(SS()) && alarms_live() == 0 && DOUBLE_PULSES == 0);
}

TEST(phone_rest_followed_after_a_no_rest_tick) {
  rest_ready();
  CHECK(log_bench() == OB_OK);  // the watch's rest change at TL
  CoreWorkout *w = &app_get()->plan->workout;
  w->rest_state = REST_RUNNING;  // the echo of it: the phone's rest for that tick, stamped TL
  w->phone_rest_end_ms = TL + 120500;
  w->phone_rest_total_s = 120;
  w->rest_at_ms = TL;
  uint32_t gen = SS()->rest_gen;
  app_rest_follow();
  CHECK(SS()->rest_gen == gen);
  fake_now_ms = TL + 5000;
  sel_on(3);  // a superset turn at TL + 5000: no rest, no stamp
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  w->rest_state = REST_PAUSED;  // the phone paused at TL + 2000
  w->phone_rest_left_s = 100;
  w->rest_at_ms = TL + 2000;
  app_rest_follow();
  CHECK(core_rest_paused(SS()) && SS()->rest_left == 100);
}

TEST(refused_alarm_rest_still_ends_with_the_app_open) {
  rest_ready();
  ALARM_FAIL = E_INTERNAL;
  CHECK(log_bench() == OB_OK);
  CHECK(core_rest_running(SS()) && alarms_live() == 0 && app_rest_no_alarm());
  CHECK(screen_rest()->no_alarm);
  fake_advance(121000);
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 1);
}

TEST(rest_view_counts_down_with_up_next) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  const RestView *v = screen_rest();
  CHECK(v->kind == REST_RUN && v->left == 120 && v->total == 120 && !v->no_alarm);
  CHECK(v->next.kind == SET_ROW && v->next.ei == 1);  // up next: the lunge
  fake_now_ms += 30000;
  v = screen_rest();
  CHECK(v->left == 90 && v->total == 120);
  CHECK(screen_rest_up());
  fake_now_ms += 90000;
  CHECK(!screen_rest_up());  // over: Set again (the timer ends it)
}

// a plan whose phone rest is newer brings it: the fixture's runs until 1800000150 s, stamped 1800000060000
TEST(plan_brings_the_phone_rest) {
  paired(7, "plan-active");
  CHECK(core_rest_running(SS()) && SS()->rest_end == 1800000150u && SS()->rest_changed_ms == 1800000060000ull);
  CHECK(alarms_live() == 1);
}

// a rest whose workout is over under the same id (a Finish replayed): it goes, with its alarm
TEST(rest_of_an_ended_workout_goes) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  app_get()->live = LIVE_OVER;
  app_rest_follow();
  CHECK(!core_rest_running(SS()) && alarms_live() == 0);
}

TEST(phone_rest_not_saved_not_followed) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  uint32_t end = SS()->rest_end;
  CoreWorkout *w = &app_get()->plan->workout;
  w->rest_state = REST_PAUSED;
  w->phone_rest_left_s = 30;
  w->rest_at_ms = TL + 1000;
  fake_now_ms = TL + 2000;
  fake_fail_key = KEY_SESSION;
  app_rest_follow();
  CHECK(core_rest_running(SS()) && SS()->rest_end == end && alarms_live() == 1);
  app_rest_follow();  // the next plan: taken
  CHECK(core_rest_paused(SS()));
}

TEST(rest_press_after_a_phone_move_or_the_end_redraws) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  screen_rest();
  CoreWorkout *w = &app_get()->plan->workout;  // moved on the phone: still running, another end
  w->rest_state = REST_RUNNING;
  w->phone_rest_end_ms = TL + 200000;
  w->phone_rest_total_s = 200;
  w->rest_at_ms = TL + 1000;
  fake_now_ms = TL + 2000;
  app_rest_follow();
  CHECK(SS()->rest_end == (uint32_t)((TL + 200000) / 1000));
  CHECK(screen_rest_add(-15) == SCREEN_MOVED && SS()->rest_end == (uint32_t)((TL + 200000) / 1000));
  screen_rest();
  fake_now_ms = TL + 300000;  // over, its timer not run yet
  CHECK(screen_rest_add(15) == SCREEN_MOVED && SS()->rest_end == (uint32_t)((TL + 200000) / 1000));
}


// --- Task 9 review round 1

// R1: an unchanged plan processed after the end, before the timer ran: the open app still buzzes
TEST(open_overdue_rest_ends_with_its_buzz) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  fake_now_ms = (uint64_t)SS()->rest_end * 1000 + 200;  // its timer not run yet
  app_rest_follow();
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 1 && alarms_live() == 0);
}

// R1: a refresh just inside the last 10 s, before the warning's timer ran, still warns
TEST(warning_not_lost_to_a_refresh_at_ten_seconds) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  fake_now_ms = (uint64_t)SS()->rest_end * 1000 - 9500;
  app_rest_follow();
  fake_advance(5000);
  CHECK(SHORT_PULSES == 1 && DOUBLE_PULSES == 0);
  fake_advance(10000);
  CHECK(SHORT_PULSES == 1 && DOUBLE_PULSES == 1);
}

// R2: the phone's rest of a new workout taken but not saved: the old workout's alarm and timer go
TEST(unsaved_follow_of_another_workout_drops_the_old_alarm) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  CoreWorkout *w = &app_get()->plan->workout;
  snprintf(w->id, sizeof w->id, "w-other");  // the phone switched (the switch cleared the rest)
  core_session_for(SS(), w->id);
  w->rest_state = REST_RUNNING;
  w->phone_rest_end_ms = TL + 60000;
  w->phone_rest_total_s = 60;
  w->rest_at_ms = TL + 1000;
  fake_now_ms = TL + 2000;
  fake_fail_key = KEY_SESSION;
  app_rest_follow();
  CHECK(!core_rest_running(SS()) && alarms_live() == 0);
  fake_advance(200000);
  CHECK(SHORT_PULSES == 0 && DOUBLE_PULSES == 0);
}

// R2: while whose workout is live is not known, the open app's timer neither warns nor ends
TEST(deferred_replay_stops_the_rest_timer_acting) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  fail_reconcile_buffer(1000);  // opened again short of memory: the replay put off, and again
  close_open(1000, APP_LAUNCH_USER, 0);
  CHECK(app_get()->unconfirmed);
  fake_advance(130000);
  CHECK(core_rest_running(SS()) && SHORT_PULSES == 0 && DOUBLE_PULSES == 0);
  on_wakeup(alarm_one(NULL, NULL), (int32_t)SS()->rest_gen);  // its alarm comes: held
  CHECK(core_rest_running(SS()) && DOUBLE_PULSES == 0);
  fake_malloc_fails = 0;
  app_sync();  // the replay done: the held wakeup ends it, with its buzz
  CHECK(!app_get()->unconfirmed && !core_rest_running(SS()) && DOUBLE_PULSES == 1);
}

// R3: launched by the rest's wakeup with the replay put off: once it is done, the rest ends with its
// buzz and the app opens on Set
TEST(deferred_wakeup_launch_buzzes_once_replayed) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int32_t gen = (int32_t)SS()->rest_gen;
  fail_reconcile_buffer(1);
  close_open(121000, APP_LAUNCH_WAKEUP, gen);
  CHECK(app_get()->unconfirmed && DOUBLE_PULSES == 0);
  app_sync();
  CHECK(!app_get()->unconfirmed && !core_rest_running(SS()) && DOUBLE_PULSES == 1);
  CHECK(screen_open_on_set(false) && !screen_open_on_set(false));  // once
}

// R4: a rest kept unsaved, then +15 saved: one alarm scheduled, not two
TEST(unsaved_rest_then_change_schedules_once) {
  rest_ready();
  CoreSession was = *SS();
  core_rest_set(SS(), TL + 120000, 120, TL);
  fake_fail_key = KEY_SESSION;
  CHECK(app_rest_commit(&was, true));
  int before = NEXT_ALARM_ID;
  screen_rest();
  CHECK(screen_rest_add(15) == OB_OK);
  CHECK(alarms_live() == 1 && NEXT_ALARM_ID == before + 1);
}

// R6: the clock passes the end between the press's check and its change: nothing changes
TEST(rest_press_at_the_end_uses_one_time) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  screen_rest();
  uint32_t end = SS()->rest_end, gen = SS()->rest_gen;
  // -15 with 16 s left, the clock reaching 15 s left as the press is handled: a second read would
  // make it a skip; the one time the check used makes it a 1 s rest
  fake_now_ms = (uint64_t)end * 1000 - 15001;
  fake_now_step_ms = 2;
  int r = screen_rest_add(-15);
  fake_now_step_ms = 0;
  CHECK(r == OB_OK && core_rest_running(SS()) && SS()->rest_end == end - 15 && SS()->rest_gen != gen);
}

// R2: a timer set before the replay was put off (a plan in the open app) does nothing until it is done
TEST(timer_set_before_a_deferred_replay_waits) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  app_get()->unconfirmed = true;  // as a plan whose replay is put off leaves it
  fail_reconcile_buffer(1000);
  fake_advance(130000);
  CHECK(core_rest_running(SS()) && SHORT_PULSES == 0 && DOUBLE_PULSES == 0);
  fake_malloc_fails = 0;
}

// an overdue rest whose alarm was lost, the app closed after its end: it ends without a buzz
TEST(overdue_rest_at_exit_ends_silently) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  wakeup_cancel_all();
  if (s_rest_timer) app_timer_cancel(s_rest_timer);  // its timer did not run (the app was busy)
  fake_now_ms = (uint64_t)SS()->rest_end * 1000 + 500;
  link_deinit();
  app_deinit();
  CHECK(DOUBLE_PULSES == 0 && alarms_live() == 0);
  CoreSession saved;
  CHECK(core_session_load(&STORE, &saved) && !core_rest_running(&saved));
  boot();
}

// survivors: a Finish recorded takes the rest's alarm with it
TEST(finish_takes_the_alarm) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  CHECK(alarms_live() == 1);
  CoreEvent ev;
  memset(&ev, 0, sizeof ev);
  ev.type = EV_FINISH;
  snprintf(ev.wid, sizeof ev.wid, "%s", app_get()->plan->workout.id);
  CHECK(app_record_quiet(&ev) == OB_OK);
  CHECK(!core_rest_running(SS()) && alarms_live() == 0);
}

// survivors: Up and Down on a rest paused on the phone write nothing and touch no alarm
TEST(paused_rest_up_down_do_nothing) {
  rest_ready();
  CoreWorkout *w = &app_get()->plan->workout;
  w->rest_state = REST_PAUSED;
  w->phone_rest_left_s = 30;
  w->phone_rest_total_s = 60;
  w->rest_at_ms = TL + 1000;
  fake_now_ms = TL + 2000;
  app_rest_follow();
  CHECK(core_rest_paused(SS()));
  CHECK(wakeup_schedule((time_t)(TL / 1000 + 500), 99, false) > 0);  // a stand-in to see it untouched
  screen_rest();
  int writes = fake_writes;
  fake_fail_key = KEY_SESSION;
  CHECK(screen_rest_add(15) == 0 && screen_rest_add(-15) == 0);
  CHECK(fake_writes == writes && alarms_live() == 1 && core_rest_paused(SS()));
  fake_fail_key = -1;
}

// N1: a rest a long way off (more than an app timer's 49 days) is not timed weeks early
TEST(far_rest_timer_not_wrapped) {
  rest_ready();
  CoreSession was = *SS();
  core_rest_set(SS(), TL + 60ull * 86400000, 60u * 86400, TL);
  CHECK(app_rest_commit(&was, false));
  // the rest's timer: a warning only at 10 s before the end; anything sooner only looks again
  uint64_t end = (uint64_t)SS()->rest_end * 1000;
  CHECK(s_rest_timer && s_rest_timer->live);
  CHECK(s_rest_timer->due + 10000 >= end || s_rest_timer->data == NULL);
  fake_advance(3600000);
  CHECK(core_rest_running(SS()) && SHORT_PULSES == 0 && DOUBLE_PULSES == 0);
  CHECK(s_rest_timer && (s_rest_timer->due + 10000 >= end || s_rest_timer->data == NULL));
}


// --- Task 9 review round 2

// R1: the hourly look comes late, inside the last 10 s: the warning is still given
TEST(late_hourly_look_inside_ten_seconds_warns) {
  rest_ready();
  CoreSession was = *SS();
  core_rest_set(SS(), TL + 3615000, 3615, TL);
  CHECK(app_rest_commit(&was, false));
  CHECK(s_rest_timer && s_rest_timer->data == NULL);  // the hourly look
  uint64_t late = (uint64_t)SS()->rest_end * 1000 - 9000;  // it fires late, inside the last 10 s
  s_rest_timer->due = late;
  fake_advance(late - fake_now_ms);
  fake_advance(2000);
  CHECK(SHORT_PULSES == 1);
}

// R1: launched before the end with the replay put off, done only after the end: the open app buzzes
TEST(deferred_launch_before_the_end_buzzes_after_it) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  LOSE_ALARM_AT_BOOT = true;
  fail_reconcile_buffer(1);
  close_open(1000, APP_LAUNCH_USER, 0);
  CHECK(app_get()->unconfirmed && core_rest_running(SS()));
  fake_now_ms = (uint64_t)SS()->rest_end * 1000 + 500;
  app_sync();
  CHECK(!app_get()->unconfirmed && !core_rest_running(SS()) && DOUBLE_PULSES == 1);
}

// R2: while the replay is put off, Rest is not shown and its buttons change nothing (no alarm touched)
TEST(rest_press_while_deferred_changes_nothing) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  screen_rest();
  int id = alarm_one(NULL, NULL), next = NEXT_ALARM_ID;
  uint32_t end = SS()->rest_end;
  app_get()->unconfirmed = true;
  fail_reconcile_buffer(1000);
  CHECK(!screen_rest_up());
  CHECK(screen_rest_add(15) == SCREEN_MOVED && screen_rest_skip() == SCREEN_MOVED);
  CHECK(SS()->rest_end == end && alarm_one(NULL, NULL) == id && NEXT_ALARM_ID == next);
  fake_malloc_fails = 0;
}

// R3: the woke flag is set before the screens are redrawn, and belongs to its workout
TEST(woke_flag_set_before_refresh_and_bound_to_its_workout) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int32_t gen = (int32_t)SS()->rest_gen;
  fail_reconcile_buffer(1);
  close_open(121000, APP_LAUNCH_WAKEUP, gen);
  WOKE_AT_REFRESH = BUZZ_REFRESH_SEEN = false;
  app_sync();
  CHECK(DOUBLE_PULSES == 1 && WOKE_AT_REFRESH);
  js_sync("plan-other", 7, -1);  // the phone runs another workout before the flag was used
  CHECK(!screen_open_on_set(false));
}

// A launch that defers the reconcile while a rest runs keeps its alarm untouched; when the stored plan
// is read and the phone then runs another workout, the old workout's rest and alarm go (brief N2).
TEST(deferred_launch_then_another_workout_retires_the_alarm) {
  rest_ready();
  CHECK(log_bench() == OB_OK && alarms_live() == 1);
  int id = alarm_one(NULL, NULL);
  fail_reconcile_buffer(1);
  close_open(60000, APP_LAUNCH_USER, 0);  // mid-rest
  CHECK(app_get()->unconfirmed && alarms_live() == 1 && alarm_one(NULL, NULL) == id);
  app_sync();
  CHECK(!app_get()->unconfirmed && core_rest_running(SS()) && alarms_live() == 1);
  js_sync("plan-other", 7, -1);  // the phone runs another workout now
  CHECK(!core_rest_running(SS()) && alarms_live() == 0 && !screen_open_on_set(false));
}

// Task 10b R2: a re-pair while the stored plan is unconfirmed (rest_settle does nothing then) still
// takes the old pairing's rest and alarm. And when its header write fails (as a power cut there would
// leave it), the relaunch, with its reconcile failing too, arms nothing (option A, Doug 2026-12-24).
TEST(repair_while_unconfirmed_retires_the_alarm) {
  rest_ready();
  CHECK(log_bench() == OB_OK && alarms_live() == 1 && core_rest_running(SS()));
  app_get()->unconfirmed = true;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 9 && alarms_live() == 0 && !core_rest_running(SS()));
  fresh();
  rest_ready();
  CHECK(log_bench() == OB_OK && alarms_live() == 1);
  fake_writes = 0;
  fake_cut_at = 2;  // a power cut at the header write: the session (rest cleared) was the first write
  js_status(0, LINK_OK, 9);
  fake_cut_at = 0;
  CHECK(app_get()->h.pair == 7 && alarms_live() == 0 && !core_rest_running(SS()));
  fail_reconcile_buffer(1);
  relaunch();
  CHECK(app_get()->unconfirmed && alarms_live() == 0 && !core_rest_running(SS()));
  fail_40k_off();
}

// Task 10b round 3: the in-app timer goes with the rest: its 10 s warning (which buzzes without looking
// for a rest) never comes for the old pairing's rest after a re-pair.
TEST(repair_retires_the_rest_timer) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  js_status(0, LINK_OK, 9);
  int sp = SHORT_PULSES, dp = DOUBLE_PULSES;
  fake_advance(130000);  // past the warning and the end
  CHECK(SHORT_PULSES == sp && DOUBLE_PULSES == dp);
  fresh();  // and when the re-pair's header write fails (the rest already cleared, option A)
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  fake_fail_key = KEY_OUTBOX;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 7 && !core_rest_running(SS()));
  sp = SHORT_PULSES;
  dp = DOUBLE_PULSES;
  fake_advance(130000);
  CHECK(SHORT_PULSES == sp && DOUBLE_PULSES == dp);
}

// Task 10b R3: a status with another pairing number (BATCH 0) cancels the exchange in flight even when
// the re-pair's header write fails; the old exchange's late answers then change nothing.
TEST(failed_repair_cancels_the_exchange) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // a set waiting: the exchange will carry it
  fake_connected = true;
  app_sync();
  phone_takes_all();
  uint32_t b = last_exchange();
  char csv[CORE_BATCH_MAX * CORE_ID_LEN + 1];
  CHECK(app_get()->link.active && ids_sent(b, csv, sizeof csv) == 1);
  fake_fail_key = KEY_OUTBOX;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 7 && !app_get()->link.active && app_get()->unsent_sets == 1);
  js_status(b, LINK_OK, 7);
  size_t len = fixture("plan-other", BYTES);
  rekey(BYTES, len, 7);
  js_plan(b, BYTES, len);
  js_ack(b, csv);  // the server took the set, says the late ACK
  CHECK(strcmp(app_get()->plan->workout.id, "w1") == 0);  // the late plan was not installed
  CHECK(app_get()->unsent_sets == 1 && app_get()->accepted == 0);  // nor the set settled by it
}

// A watch upgraded from a build that had the pairing question open (session byte set, a set waiting
// under 7): the byte is ignored, and the phone's new pairing adopts, drops and syncs.
TEST(upgrade_with_the_question_open_syncs) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  SS()->prompt = 1;  // as an older build saved it
  CHECK(app_save_session());
  relaunch();
  CHECK(SS()->prompt == 0);
  fake_connected = true;
  int before = NSENT;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 9 && app_get()->unsent_sets == 0 && NSENT == before + 1);
}

// Task 11 code review r1 R1: a rest overdue at exit runs out while the app closes; sampling stays off.
TEST(exit_with_an_overdue_rest_leaves_sampling_off) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()) && HR_ON);
  fake_now_ms += 130000;  // past its end, the timer not yet run
  link_deinit();
  app_deinit();
  CHECK(!core_rest_running(SS()));  // it ran out on the way out
  CHECK(!HR_ON);
}

// R4: a launch with no workout gives back a sample period the last run may have left on.
TEST(launch_without_a_workout_gives_the_period_back) {
  paired(7, "plan-asleep");
  CHECK(!HR_ON && !HR_PENDING && HR_STOPS == 1 && HR_STARTS == 0);  // set back at the first look
  HR_PENDING = true;  // a stop whose reset was refused
  app_changed();      // the next look tries again
  CHECK(!HR_PENDING);
}

// Task 11 r2 R2: a rest past its end, its timer not yet run: the first reading after the end starts
// the next set, so the rest's readings do not go with it.
TEST(overdue_rest_readings_not_the_next_sets) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  hr_reading(170);        // during the rest
  fake_now_ms += 130000;  // past its end, no timer run
  hr_reading(110);        // the set
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(hr_last().hr_avg == 110 && hr_last().hr_max == 110);
}

// Task 11 r3: the rest's timer runs late, after a reading past the rest's end: that reading is the set's.
TEST(late_rest_timer_keeps_the_sets_readings) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  hr_reading(170);        // during the rest
  fake_now_ms += 125000;  // past its end, no timer run
  hr_reading(110);        // the set's
  fake_advance(1000);     // the timer runs now
  CHECK(!core_rest_running(SS()));
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(hr_last().hr_avg == 110 && hr_last().hr_max == 110);
}

// Task 11 r3: a warm-up, or one side of a left/right row, done on the phone is a set's end too.
TEST(phone_done_warmup_or_side_is_a_boundary) {
  for (int k = 0; k < 2; k++) {
    fresh();
    paired(7, "plan-active");
    fake_connected = false;
    app_changed();
    hr_reading(170);
    CoreWorkout *w = &app_get()->plan->workout;
    int si = core_set_index(w, &app_get()->ss, 1, -1);
    CHECK(si >= 0);
    w->entries[1].sets[si].flags |= k == 0 ? (SET_WARMUP | SET_DONE) : SET_R_DONE;  // its left side is done already
    hr_reading(110);
    CoreHr h;
    hr_set_get(&h);
    CHECK(h.n == 1 && h.max == 110);
  }
}

// Task 11 r2 R2: a set done on the phone, no rest after it: its readings are not the next set's.
TEST(phone_done_set_readings_not_the_next_sets) {
  paired(7, "plan-active");
  fake_connected = false;
  app_changed();
  hr_reading(170);
  CoreWorkout *w = &app_get()->plan->workout;
  int ei = 1, si = core_set_index(w, &app_get()->ss, ei, -1);
  CHECK(si >= 0);
  w->entries[ei].sets[si].flags |= SET_DONE;  // the phone ticked it
  hr_reading(110);
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(hr_last().hr_avg == 110 && hr_last().hr_max == 110);
}

// R2: readings taken during a rest do not go with the next set, whichever way the rest ends.
TEST(rest_ended_by_down_drops_its_readings) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  core_hr_add(&FAKE_HR_SET, 170);  // during the rest
  fake_now_ms += 110000;           // 10 s left
  screen_rest();
  CHECK(screen_rest_add(-15) == OB_OK && !core_rest_running(SS()));
  core_hr_add(&FAKE_HR_SET, 110);  // the set
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(hr_last().hr_avg == 110 && hr_last().hr_max == 110);
}

TEST(rest_ended_on_the_phone_drops_its_readings) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  core_hr_add(&FAKE_HR_SET, 170);
  CoreWorkout *w = &app_get()->plan->workout;
  w->rest_state = REST_NONE;  // the phone skipped it, newer
  w->rest_at_ms = TL + 1000;
  app_rest_follow();
  CHECK(!core_rest_running(SS()));
  core_hr_add(&FAKE_HR_SET, 110);
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(hr_last().hr_avg == 110 && hr_last().hr_max == 110);
}

TEST(skipped_set_drops_its_readings) {
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(0);
  screen_set();
  core_hr_add(&FAKE_HR_SET, 170);  // during the set skipped
  CHECK(screen_set_skip() == OB_OK);
  core_hr_add(&FAKE_HR_SET, 110);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(hr_last().hr_avg == 110 && app_get()->ss.hr_n == 1);
}

// R3: a rest that runs out while the set is recorded: the event and the totals have the same readings.
TEST(set_logged_over_an_overdue_rest_keeps_event_and_totals_together) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  fake_now_ms += 130000;  // overdue, the timer not yet run
  core_hr_add(&FAKE_HR_SET, 120);
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CoreEvent e = hr_last();
  CHECK(e.type == EV_SET_DONE);
  CHECK((e.hr_avg == 0) == (app_get()->ss.hr_n == 0));
  CHECK(e.hr_avg == 0 || app_get()->ss.hr_max == e.hr_max);
}

// Task 11: a rest's end (skipped or run out) starts the next set's readings.
TEST(set_begin_at_rest_end) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  core_hr_add(&FAKE_HR_SET, 170);  // during the rest
  screen_rest();
  CHECK(screen_rest_skip() == OB_OK && FAKE_HR_SET.n == 0);
  CHECK(log_bench() == OB_OK && core_rest_running(SS()));
  core_hr_add(&FAKE_HR_SET, 170);
  fake_advance(130000);  // this one runs out
  CHECK(!core_rest_running(SS()) && FAKE_HR_SET.n == 0);
}

// O: a held wakeup for the rest is not replaced by a stale one arriving after it
TEST(held_wakeup_not_replaced_by_a_stale_one) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  int32_t gen = (int32_t)SS()->rest_gen;
  app_get()->unconfirmed = true;
  fail_reconcile_buffer(1000);
  fake_now_ms = (uint64_t)SS()->rest_end * 1000 + 100;
  on_wakeup(1, gen);
  on_wakeup(2, gen - 1);
  fake_malloc_fails = 0;
  app_get()->unconfirmed = false;
  app_rest_follow();
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 1);
  CHECK(screen_open_on_set(false));  // ended by its own wakeup: Set opens
}

// R2: a set logged while the replay is put off: its rest is kept, but no alarm is touched until then
TEST(set_logged_while_deferred_touches_no_alarm) {
  rest_ready();
  int next = NEXT_ALARM_ID;
  app_get()->unconfirmed = true;
  fail_reconcile_buffer(1000);
  int r = log_bench();
  CHECK(alarms_live() == 0 && NEXT_ALARM_ID == next);
  fake_malloc_fails = 0;
  app_get()->unconfirmed = false;
  app_rest_follow();
  CHECK(r != OB_OK || (core_rest_running(SS()) && alarms_live() == 1));
}

// R4: a rest kept unsaved, then a newer phone rest followed and saved: one alarm scheduled
TEST(unsaved_rest_then_follow_schedules_once) {
  rest_ready();
  CoreSession was = *SS();
  core_rest_set(SS(), TL + 120000, 120, TL);
  fake_fail_key = KEY_SESSION;
  CHECK(app_rest_commit(&was, true));
  int before = NEXT_ALARM_ID;
  CoreWorkout *w = &app_get()->plan->workout;
  w->rest_state = REST_RUNNING;
  w->phone_rest_end_ms = TL + 90000;
  w->phone_rest_total_s = 90;
  w->rest_at_ms = TL + 1000;
  fake_now_ms = TL + 2000;
  app_rest_follow();
  CHECK(alarms_live() == 1 && NEXT_ALARM_ID == before + 1 && SS()->rest_end == (uint32_t)((TL + 90000 + 999) / 1000));
}


// --- Task 9 review round 3

// R1: opened just before the end, its alarm lost, the launch's work crossing the end: the rest was
// running at the launch, so it ends with its buzz
TEST(launch_just_before_the_end_crossing_it_buzzes) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  LOSE_ALARM_AT_BOOT = true;
  uint64_t end_ms = (uint64_t)SS()->rest_end * 1000;
  BOOT_STEP_MS = 1;
  close_open(end_ms - 1 - fake_now_ms, APP_LAUNCH_USER, 0);
  CHECK(!core_rest_running(SS()) && DOUBLE_PULSES == 1);
}

// R2: the put-off replay done by a sync whose exchange then cannot start: the screens are redrawn
TEST(deferred_replay_done_redraws_even_if_the_sync_fails) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  fail_reconcile_buffer(1);
  close_open(1000, APP_LAUNCH_USER, 0);
  CHECK(app_get()->unconfirmed && !screen_rest_up());
  int before = REFRESHES;
  fake_fail_key = KEY_SESSION;  // the batch number's save
  app_sync();
  CHECK(!app_get()->unconfirmed && screen_rest_up() && REFRESHES > before);
  fake_fail_key = -1;
}

TEST(fmt_lines) {
  char b[64];
  SetView v;
  memset(&v, 0, sizeof v);
  v.set_no = 2;
  v.set_of = 4;
  v.side = SIDE_L;
  fmt_set_line(b, sizeof b, &v);
  CHECK(strcmp(b, "Set 2 of 4  Left") == 0);
  v.set_no = 0;
  v.side = SIDE_NONE;
  fmt_set_line(b, sizeof b, &v);
  CHECK(strcmp(b, "Warm-up") == 0);
  fmt_clock(b, sizeof b, 65);
  CHECK(strcmp(b, "1:05") == 0);
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(0);
  screen_set();  // drawn: Select acts on what the screen showed
  CHECK(screen_set_select() == OB_OK);
  fmt_waiting(b, sizeof b);
  CHECK(strcmp(b, "1 set waiting to sync") == 0);
  for (int i = 0; i < S_COUNT; i++) CHECK(fmt_str((StrId)i)[0] && !strstr(fmt_str((StrId)i), "\xe2\x80\x94"));  // no em dash
}

TEST(set_all_done) {
  paired(7, "plan-active");
  for (int k = 0; k < 40 && screen_set()->kind != SET_ALL_DONE; k++) {
    if (screen_set()->kind == SET_ROW && screen_set()->has == BOX_S) {
      screen_hold_begin();
      CHECK(screen_hold_stop(10) == OB_OK);
    } else {
      CHECK(screen_set_select() == OB_OK);
    }
  }
  CHECK(screen_set()->kind == SET_ALL_DONE);
}

// --- Task 10: Finish, Discard, the summary, the superset anchor

// Every row of the live workout done but entry `ei`'s next open set (as a phone's sync would tick them).
static void all_done_but(int ei) {
  CoreWorkout *w = &app_get()->plan->workout;
  int keep = core_set_index(w, &app_get()->ss, ei, -1);
  for (int e = 0; e < w->n_entries; e++)
    for (int k = 0; k < w->entries[e].n_sets; k++)
      if (e != ei || k != keep) w->entries[e].sets[k].flags |= SET_DONE;
}
static bool outbox_has(int type, const char *wid) {
  CoreEvent ev;
  for (uint32_t pos = app_get()->h.first; pos < app_get()->h.end; pos++)
    if (core_outbox_read(&STORE, &app_get()->h, pos, &ev) && ev.type == type && strcmp(ev.wid, wid) == 0) return true;
  return false;
}

// The Select that logs the last open set opens Finish, once: Down back to Set and a redraw do not reopen it.
TEST(last_set_opens_finish_once) {
  paired(7, "plan-active");
  all_done_but(1);
  CHECK(!screen_finish_take());  // control: nothing logged yet
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  CHECK(screen_finish_take());
  CHECK(!screen_finish_take());
  app_changed();
  CHECK(!screen_finish_take());
  CHECK(screen_set()->kind == SET_ALL_DONE);
  CHECK(screen_set_select() == OB_OK && screen_finish_take());  // Select on "All sets done" opens it again
  fresh();  // a set that is not the last: no Finish
  paired(7, "plan-active");
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK && !screen_finish_take());
}

// Finish: the event written, the workout ended, its summary shown once; then Start.
TEST(finish_writes_event_and_shows_summary) {
  paired(7, "plan-active");
  int before = app_get()->unsent_other;
  screen_menu_finish();
  const FinishView *f = screen_finish();
  CHECK(f->kind == FIN_SHOW && strcmp(f->sum.name, app_get()->plan->workout.name) == 0 && f->sum.sets == 1);
  CHECK(screen_summary() == NULL);
  char name[CORE_NAME_LEN];
  snprintf(name, sizeof name, "%s", f->sum.name);
  HR_STOPS = 0;
  fake_now_ms += 1800 * 1000;  // half an hour on
  uint32_t ran = (uint32_t)(fake_now_ms / 1000) - app_get()->plan->workout.start;
  CHECK(screen_finish_select() == OB_OK);
  CHECK(HR_STOPS == 1);
  CHECK(screen_summary() && screen_summary()->sum.duration_s == ran && ran >= 1800);
  CHECK(outbox_has(EV_FINISH, "w1") && app_get()->unsent_other == before + 1);
  CHECK(!core_live_running(app_get()->live) && core_is_ended(SS(), NULL, "w1"));
  const AppEnded *s = screen_summary();
  CHECK(s && s->here && s->sum.sets == 1 && strcmp(s->sum.name, name) == 0);
  CHECK(screen_start_kind() != START_CONTINUE);
  screen_summary_close();
  CHECK(screen_summary() == NULL);
  CHECK(screen_finish_select() == SCREEN_GONE);  // a second press: nothing more
  CHECK(app_get()->unsent_other == before + 1);
}

// Finish retires the workout's rest and its alarm, also while the last confirm still needs a retry.
TEST(finish_retires_rest_and_alarm_while_unconfirmed) {
  rest_ready();
  CHECK(log_bench() == OB_OK && core_rest_running(SS()) && alarms_live() == 1);
  fake_connected = false;  // no exchange: nothing confirms or settles it meanwhile
  app_get()->unconfirmed = true;
  screen_menu_finish();
  screen_finish();
  CHECK(screen_finish_select() == OB_OK);
  CHECK(!core_rest_running(SS()) && alarms_live() == 0 && SS()->wakeup_id == -1);
  CHECK(s_rest_timer == NULL);
  relaunch();
  CHECK(!core_rest_running(SS()) && alarms_live() == 0);
}

// A Finish that can't be written changes nothing: workout, rest and alarm as they were, no summary.
TEST(refused_finish_changes_nothing) {
  rest_ready();
  CHECK(log_bench() == OB_OK && alarms_live() == 1);
  screen_menu_finish();
  screen_finish();
  fake_fail_key = KEY_OUTBOX;
  CHECK(screen_finish_select() == OB_FAIL);
  CHECK(core_live_running(app_get()->live) && core_rest_running(SS()) && alarms_live() == 1);
  CHECK(screen_summary() == NULL && !outbox_has(EV_FINISH, "w1"));
  CoreOutboxHeader was = app_get()->h;
  app_get()->h.end = app_get()->h.first + CORE_OUTBOX_MAX;  // the ring full, nothing confirmed
  CHECK(screen_finish_select() == OB_FULL);
  app_get()->h = was;
  CHECK(core_live_running(app_get()->live) && core_rest_running(SS()) && alarms_live() == 1 && !screen_summary());
  CHECK(screen_finish_select() == OB_OK);  // as drawn, still: it goes now
}

// The Discard confirm acts only on the workout as drawn: a tick, an end or another workout in between redraws.
TEST(discard_acts_on_the_drawn_workout) {
  paired(7, "plan-active");
  screen_menu_discard();
  CHECK(screen_discard()->kind == FIN_SHOW);
  app_get()->plan->workout.entries[1].sets[0].flags |= SET_DONE;  // the phone ticks a set meanwhile
  int before = app_get()->unsent_other;
  CHECK(screen_discard_select() == SCREEN_MOVED);
  CHECK(app_get()->unsent_other == before && core_live_running(app_get()->live));
  screen_discard();
  app_get()->plan->workout.entries[7].sets[0].flags |= SET_DONE;  // a warm-up: the work-set count stays
  CHECK(screen_discard_select() == SCREEN_MOVED && app_get()->unsent_other == before);
  screen_discard();
  CHECK(screen_discard_select() == OB_OK);
  CHECK(outbox_has(EV_DISCARD, "w1") && !core_live_running(app_get()->live));
  CHECK(screen_summary() == NULL);  // a discard shows none
  fresh();
  paired(7, "plan-active");
  screen_menu_discard();
  screen_discard();
  app_sync();
  js_sync("plan-other", 7, -1);  // another workout runs now
  CHECK(screen_discard_select() == SCREEN_GONE && !outbox_has(EV_DISCARD, "w1"));
  CHECK(!outbox_has(EV_DISCARD, app_get()->plan->workout.id));
}

// Ended on the phone: the old workout's summary, once, for that pairing only; its alarm retired.
TEST(phone_end_shows_summary_once) {
  rest_ready();
  CHECK(log_bench() == OB_OK && alarms_live() == 1);
  app_sync();
  js_sync("plan-asleep", 7, -1);  // the phone finished it
  CHECK(app_get()->transition == 1);
  const AppEnded *s = screen_summary();
  CHECK(s && !s->here && s->sum.sets == 2);
  CHECK(alarms_live() == 0 && !core_rest_running(SS()));
  screen_summary_close();
  CHECK(screen_summary() == NULL);
  app_sync();
  js_sync("plan-asleep", 7, -1);
  CHECK(screen_summary() == NULL);  // once
  fresh();
  paired(7, "plan-active");
  app_sync();
  js_sync("plan-asleep", 7, -1);
  CHECK(screen_summary() != NULL);
  app_get()->h.pair = 9;  // another pairing adopted before it was seen
  CHECK(screen_summary() == NULL);
  app_get()->h.pair = 7;
  CHECK(screen_summary() == NULL);  // cleared, not hidden
}

// The phone re-pairs to another account, whose first plan has no workout: the old account's workout
// is not shown as "Ended on your phone" under the new pairing.
TEST(no_phone_end_summary_across_a_repair) {
  paired(7, "plan-active");
  CHECK(core_live_running(app_get()->live));
  js_status(0, LINK_OK, 9);
  js_sync("plan-asleep", 9, -1);
  CHECK(app_get()->h.pair == 9);
  CHECK(screen_summary() == NULL);
  fresh();  // with a set waiting: dropped by the re-pair (Task 10b), and still no summary
  paired(7, "plan-active");
  fake_connected = false;
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);
  fake_connected = true;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->h.pair == 9 && app_get()->unsent_sets == 0);
  CHECK(screen_summary() == NULL);
  js_sync("plan-asleep", 9, -1);  // the new account's plan, now shown
  CHECK(screen_summary() == NULL);
}

// A -> B: the phone runs another workout now; A's summary is shown.
TEST(phone_switch_shows_old_summary) {
  paired(7, "plan-active");
  app_sync();
  js_sync("plan-other", 7, -1);
  const AppEnded *s = screen_summary();
  CHECK(app_get()->transition == 1 && s && !s->here && s->wid == core_fnv("w1"));
}

// A workout the phone discarded shows no summary.
TEST(phone_discard_shows_no_summary) {
  paired(7, "plan-active");
  app_sync();
  js_sync("plan-discarded", 7, -1);
  CHECK(app_get()->transition == 1 && screen_summary() == NULL);
}

// The phone ends the workout while the confirm can't write: the alarm is retired all the same.
TEST(phone_end_retires_alarm_while_unconfirmed) {
  rest_ready();
  CHECK(log_bench() == OB_OK && alarms_live() == 1);
  CHECK(js_sync("plan-active", 7, -1) == 1);  // the server takes the set; the workout runs on
  CHECK(core_rest_running(SS()) && alarms_live() == 1);
  app_sync();
  fake_fail_key = KEY_EVENTS + app_get()->h.first % CORE_OUTBOX_MAX;  // the set's confirm can't write
  js_sync("plan-asleep", 7, -1);
  CHECK(app_get()->unconfirmed);
  CHECK(alarms_live() == 0 && !core_rest_running(SS()) && screen_summary() != NULL);
}

// A plan stored but not shown, then shown by reconcile before the next exchange, whose confirm fails:
// the summary of the workout it replaced is still published.
TEST(reconcile_publishes_phone_end) {
  paired(7, "plan-active");
  fake_connected = false;  // no exchange under way when the sync below is asked for
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // an event waiting, for the confirm to fail on
  size_t len = fixture("plan-asleep", BYTES);
  rekey(BYTES, len, 7);
  CHECK(core_plan_store(&STORE, BYTES, len, fake_there(KEY_PLAN_PTR)));
  app_get()->unconfirmed = true;
  fake_fail_key = KEY_EVENTS + app_get()->h.first % CORE_OUTBOX_MAX;
  fake_connected = true;
  app_sync();
  CHECK(!core_live_running(app_get()->live));
  const AppEnded *s = screen_summary();
  CHECK(s && !s->here && s->sum.sets == 2);
}

// The same with the confirm failing (an accepted set's mark can't write): the sync does not start, and
// the summary still reaches the screen (review T10 R4).
TEST(failed_reconcile_still_redraws) {
  rest_ready();
  CHECK(log_bench() == OB_OK);
  CHECK(js_sync("plan-active", 7, -1) == 1);  // the server takes the set; the workout runs on
  size_t len = fixture("plan-asleep", BYTES);
  rekey(BYTES, len, 7);
  CHECK(core_plan_store(&STORE, BYTES, len, fake_there(KEY_PLAN_PTR)));
  app_get()->unconfirmed = true;
  fake_fail_key = KEY_EVENTS + app_get()->h.first % CORE_OUTBOX_MAX;
  int before = REFRESHES;
  app_sync();
  CHECK(app_get()->unconfirmed && screen_summary() != NULL && REFRESHES > before);
}

// R11: A1 and B1 of a superset logged with every selection save failing, then a relaunch: A2 is next,
// not the phone's current exercise (the lunge).
TEST(superset_next_after_failed_selection_saves) {
  paired(7, "plan-superset");
  sel_on(3);
  CHECK(app_save_session());
  fake_connected = false;
  fake_fail_key = KEY_SESSION;
  fake_fail_key_left = 50;
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // A1
  const SetView *v = screen_set();
  CHECK(v->ei == 4 && v->si == 0);      // B1
  CHECK(screen_set_select() == OB_OK);
  fake_fail_key = -1;
  fake_fail_key = -1;
  fake_fail_key_left = 0;
  relaunch();
  v = screen_set();
  CHECK(v->kind == SET_ROW && v->ei == 3 && v->si == 1);
}

// The same after the server took A1 and B1 and the phone's plan shows them done (the watch's events
// confirmed, no longer what marks them): A2 still follows, from the header's anchor.
TEST(superset_next_after_confirm) {
  paired(7, "plan-superset");
  sel_on(3);
  CHECK(app_save_session());
  fake_fail_key = KEY_SESSION;
  fake_fail_key_left = 50;
  fake_connected = false;
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // A1
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // B1
  CHECK(app_get()->h.end - app_get()->h.first == 2 && app_get()->unsent_sets == 2);
  fake_fail_key = -1;  // storage works again; the selection in memory is still A1's (not moved)
  fake_fail_key_left = 0;
  fake_connected = true;
  app_sync();
  CHECK(js_sync("plan-superset-ab", 7, -1) == 2);  // the server takes both; the phone shows them done
  app_sync();
  js_sync("plan-superset-ab", 7, -1);
  CHECK(app_get()->h.first == app_get()->h.end && app_get()->unsent_sets == 0);  // the ring let both go
  relaunch();
  const SetView *v = screen_set();
  CHECK(v->kind == SET_ROW && v->ei == 3 && v->si == 1);
}

// The other way round: the selection saved after the last log (B1), then the phone does B1: the
// selection is newer than the anchor (A1), so A2 follows B1, not B2 after A1.
TEST(superset_selection_newer_than_anchor) {
  paired(7, "plan-superset");
  fake_connected = false;
  sel_on(3);
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // A1; B1 selected and saved
  CHECK(screen_set()->ei == 4);
  app_get()->plan->workout.entries[4].sets[0].flags |= SET_DONE;  // the phone logs B1 (a sync's plan)
  const SetView *v = screen_set();
  CHECK(v->kind == SET_ROW && v->ei == 3 && v->si == 1);
}

// The anchor's move to the phone's set id did not write (the confirm returned -1 with the rows' ids
// live): it still names B1 by its place. B1 is found by it all the same, so A2 follows, not B2 after the
// older selection (A1) (review T10 r3 R5).
TEST(superset_anchor_found_by_its_place) {
  paired(7, "plan-superset");
  fake_connected = false;
  CoreWorkout *w = &app_get()->plan->workout;
  CoreOutboxHeader *h = &app_get()->h;
  w->entries[3].sets[0].flags |= SET_DONE;  // A1
  w->entries[4].sets[0].flags |= SET_DONE;  // B1
  app_get()->ss.sel_row = core_row_key(w, 3, 0);
  app_get()->ss.sel_seq = 1;
  h->last_wid = core_fnv(w->id);
  h->last_key = core_place_key(w->entries[4].ex_id, 4, 0);
  h->last_seq = 2;
  const SetView *v = screen_set();
  CHECK(v->kind == SET_ROW && v->ei == 3 && v->si == 1);
}

// A stored plan that can't be read (a busy bus) is not the phone ending the workout: nothing changes,
// no summary, the alarm and heart rate kept; it is read again before the next exchange (review T10 R4).
TEST(unreadable_plan_is_not_an_end) {
  rest_ready();
  fake_connected = false;  // no exchange under way when the sync below is asked for
  CHECK(log_bench() == OB_OK && alarms_live() == 1);
  fake_connected = true;
  app_get()->unconfirmed = true;
  HR_STOPS = 0;
  fake_read_fail_key = KEY_PLAN_PTR;
  app_sync();
  CHECK(screen_summary() == NULL && HR_STOPS == 0 && alarms_live() == 1);
  CHECK(app_get()->unconfirmed && core_live_running(app_get()->live) && core_rest_running(SS()));
  app_sync();  // read now: the workout runs on
  CHECK(!app_get()->unconfirmed && core_live_running(app_get()->live) && alarms_live() == 1);
  CHECK(screen_summary() == NULL);
}

// The phone ended the workout and the app was closed: at the relaunch the confirm can't write, and no
// workout is in memory yet. The ended workout's alarm is retired all the same (review T10 R3).
TEST(relaunch_retires_an_ended_workouts_alarm_while_unconfirmed) {
  rest_ready();
  CHECK(log_bench() == OB_OK && alarms_live() == 1);
  CHECK(js_sync("plan-active", 7, -1) == 1);  // the server takes the set; the workout runs on
  size_t len = fixture("plan-asleep", BYTES);
  rekey(BYTES, len, 7);
  CHECK(core_plan_store(&STORE, BYTES, len, fake_there(KEY_PLAN_PTR)));  // the phone ended it: stored, not shown yet
  fake_fail_key = KEY_EVENTS + app_get()->h.first % CORE_OUTBOX_MAX;
  relaunch();
  CHECK(app_get()->unconfirmed && !core_live_running(app_get()->live));
  CHECK(alarms_live() == 0 && SS()->wakeup_id == -1);
}

// Finish and Discard draw the waiting line: a press after it changed only redraws (review T10 R2).
TEST(end_press_after_the_waiting_line_changed_redraws) {
  paired(7, "plan-active");
  screen_menu_finish();
  screen_finish();
  app_get()->unsent_sets += 1;  // an ACK or a log since it was drawn
  CHECK(screen_finish_select() == SCREEN_MOVED);
  screen_finish();
  CHECK(screen_finish_select() == OB_OK);
}

// "All sets done" draws the waiting line: its Select after that changed only redraws (T10 r2 R2).
TEST(all_done_select_after_the_waiting_line_changed_redraws) {
  paired(7, "plan-active");
  all_done_but(1);
  sel_on(1);
  screen_set();
  CHECK(screen_set_select() == OB_OK && screen_finish_take());
  CHECK(screen_set()->kind == SET_ALL_DONE);
  app_get()->unsent_sets += 1;
  CHECK(screen_set_select() == SCREEN_MOVED && !screen_finish_take());
  CHECK(screen_set()->kind == SET_ALL_DONE);
  CHECK(screen_set_select() == OB_OK && screen_finish_take());
  CHECK(screen_menu_finish());
  CHECK(screen_set()->kind == SET_ALL_DONE);
  strcpy(app_get()->plan->workout.name, "Renamed");  // the phone renames it: the screen showed the old
  CHECK(screen_set_select() == SCREEN_MOVED && !screen_finish_take());  // name (review T10 r3 R2)
  CHECK(screen_set()->kind == SET_ALL_DONE);
  CHECK(screen_set_select() == OB_OK && screen_finish_take());
}

// A rest's end under the summary does not open Set when the summary closes: it closes to Start, and
// the flag does not linger (review T10).
TEST(summary_close_goes_to_start) {
  paired(7, "plan-active");
  app_sync();
  js_sync("plan-other", 7, -1);  // A's summary up, B runs
  CHECK(screen_summary() && screen_start_kind() == START_CONTINUE);
  s_woke = true;  // B's rest ended under the summary
  s_woke_wid = SS()->wid_hash;
  CHECK(!screen_open_on_set(false) && !s_woke);
  screen_summary_close();
  CHECK(!screen_open_on_set(false));
}

// The last set's sync swaps the workout (a stored plan reconciled first): Finish, bound to the old one
// before the sync, is gone, and Set with it; no press reaches the new workout (review T10 R1).
TEST(last_set_finish_gone_when_its_sync_swaps_the_workout) {
  paired(7, "plan-active");
  screen_set_open();
  all_done_but(1);
  size_t len = fixture("plan-other", BYTES);
  rekey(BYTES, len, 7);
  CHECK(core_plan_store(&STORE, BYTES, len, fake_there(KEY_PLAN_PTR)));
  app_get()->unconfirmed = true;
  sel_on(1);
  screen_set();
  FIN_DUE_SEEN = false;
  CHECK(screen_set_select() == OB_OK);
  CHECK(FIN_DUE_SEEN);  // Finish was put up before the sync (brief 1), then taken away with Set
  CHECK(core_live_running(app_get()->live) && strcmp(app_get()->plan->workout.id, "w1") != 0);
  CHECK(screen_finish_take() && !screen_set_bound());
  CHECK(screen_finish()->kind == FIN_GONE && screen_finish_select() == SCREEN_GONE);
  CHECK(!outbox_has(EV_FINISH, app_get()->plan->workout.id));
}

// R11's anchor counts only when it is newer than the selection; when a newer selection's row is gone,
// the phone's current exercise follows, as the spec says (T10 r2 R5: Claude conceded).
TEST(superset_vanished_selection_falls_back_to_the_phone) {
  paired(7, "plan-superset");
  fake_connected = false;
  sel_on(3);
  screen_set();
  CHECK(screen_set_select() == OB_OK);  // A1 logged; B1 selected and saved after it
  CHECK(screen_set()->ei == 4);
  strcpy(app_get()->plan->workout.entries[4].sets[0].sid, "b1-new");  // the phone's B1 now another row
  const SetView *v = screen_set();
  const CoreWorkout *w = &app_get()->plan->workout;
  CHECK(v->kind == SET_ROW && v->ei == open_from(w, SS(), w->cur) && v->ei != 4);
}

int main(void) {
  RUN(gate_pair_then_plan);
  RUN(gate_relaunch_shows_plan_before_sync);
  RUN(gate_offline_start_and_sets_delivered);
  RUN(gate_sync_every_15_seconds);
  RUN(pick_dropped_when_repaired);
  RUN(pick_dropped_when_repair_drops_unsent);
  RUN(repair_with_sets_waiting_drops_them);
  RUN(pick_dropped_before_repair_saved);
  RUN(pick_kept_through_failed_confirm_and_reload);
  RUN(start_reload_in_the_middle_keeps_the_pick);
  RUN(pick_on_rest_day_can_start);
  RUN(pick_survives_failed_start);
  RUN(pick_survives_cut_during_start);
  RUN(failed_second_pick_leaves_a_startable_routine);
  RUN(cut_today_start_not_taken_for_a_pick);
  RUN(failed_repair_keeps_the_pick);
  RUN(old_pick_never_shown_under_new_pairing);
  RUN(pick_for_another_pairing_not_taken);
  RUN(pick_survives_failed_unclaim);
  RUN(failed_pick_short_of_memory_offers_no_start);
  RUN(repair_with_unsent_cut_at_every_write);
  RUN(start_while_plan_not_shown_keeps_shown_routine);
  RUN(pick_claim_survives_a_phone_workout);
  RUN(own_workout_kept_when_its_template_read_fails);
  RUN(failed_plan_save_keeps_summary_and_says_so);
  RUN(start_kinds);
  RUN(start_select_starts_today);
  RUN(others_grouped_by_folder);
  RUN(pick_waits_for_running_sync);
  RUN(pick_cancelled_answer_changes_nothing);
  RUN(pick_changed_or_failed_said);
  RUN(set_shows_the_open_row);
  RUN(set_turn_then_log_moves_on);
  RUN(set_superset_partner_and_lb);
  RUN(set_hold_logs_seconds);
  RUN(set_cardio_passed_over);
  RUN(set_skip_moves_on);
  RUN(set_edit_kept_through_a_sync);
  RUN(set_select_after_workout_swapped);
  RUN(set_select_after_row_done_on_phone);
  RUN(hold_stop_after_workout_swapped);
  RUN(set_all_done);
  RUN(fmt_lines);
  RUN(set_side_values_kept_as_sent);
  RUN(draft_dropped_when_the_set_changes_kind);
  RUN(next_found_from_the_row_logged);
  RUN(per_side_row_keeps_its_other_side_after_reorder);
  RUN(hold_stop_kept_when_not_saved);
  RUN(start_signature_has_folders);
  RUN(rest_after_logged_set_is_armed);
  RUN(no_rest_for_skip_pass_turn_or_timer_off);
  RUN(hold_stop_starts_rest);
  RUN(timer_warns_then_ends_once);
  RUN(plus_15_rearms_with_a_new_cookie);
  RUN(rest_press_acts_on_the_rest_drawn);
  RUN(rest_change_not_saved_keeps_the_old);
  RUN(logged_set_rest_unsaved_armed_once_saved);
  RUN(launch_rearms_a_missing_alarm_and_keeps_a_good_one);
  RUN(wakeup_launch_ends_rest_once_with_its_buzz);
  RUN(stale_cookie_launch_ends_nothing);
  RUN(due_cookie_works_without_a_saved_id);
  RUN(overdue_rest_at_a_plain_launch_ends_silently);
  RUN(no_rest_no_alarm);
  RUN(workout_switch_clears_rest_and_alarm);
  RUN(deferred_replay_touches_no_alarm);
  RUN(phone_rest_followed_after_a_no_rest_tick);
  RUN(refused_alarm_rest_still_ends_with_the_app_open);
  RUN(rest_view_counts_down_with_up_next);
  RUN(plan_brings_the_phone_rest);
  RUN(rest_of_an_ended_workout_goes);
  RUN(phone_rest_not_saved_not_followed);
  RUN(rest_press_after_a_phone_move_or_the_end_redraws);
  RUN(open_overdue_rest_ends_with_its_buzz);
  RUN(warning_not_lost_to_a_refresh_at_ten_seconds);
  RUN(unsaved_follow_of_another_workout_drops_the_old_alarm);
  RUN(deferred_replay_stops_the_rest_timer_acting);
  RUN(deferred_wakeup_launch_buzzes_once_replayed);
  RUN(unsaved_rest_then_change_schedules_once);
  RUN(rest_press_at_the_end_uses_one_time);
  RUN(timer_set_before_a_deferred_replay_waits);
  RUN(overdue_rest_at_exit_ends_silently);
  RUN(finish_takes_the_alarm);
  RUN(paused_rest_up_down_do_nothing);
  RUN(far_rest_timer_not_wrapped);
  RUN(late_hourly_look_inside_ten_seconds_warns);
  RUN(deferred_launch_before_the_end_buzzes_after_it);
  RUN(rest_press_while_deferred_changes_nothing);
  RUN(woke_flag_set_before_refresh_and_bound_to_its_workout);
  RUN(held_wakeup_not_replaced_by_a_stale_one);
  RUN(set_begin_at_rest_end);
  RUN(repair_while_unconfirmed_retires_the_alarm);
  RUN(repair_retires_the_rest_timer);
  RUN(failed_repair_cancels_the_exchange);
  RUN(upgrade_with_the_question_open_syncs);
  RUN(set_logged_while_deferred_touches_no_alarm);
  RUN(unsaved_rest_then_follow_schedules_once);
  RUN(launch_just_before_the_end_crossing_it_buzzes);
  RUN(deferred_replay_done_redraws_even_if_the_sync_fails);
  RUN(pick_dropped_on_unpair);
  RUN(dropped_pick_answer_not_installed);
  RUN(dropped_pick_answer_refused_while_open);
  RUN(pick_waits_through_a_stale_handoff);
  RUN(start_signature_follows_the_list);
  RUN(pick_dropped_on_pairing_change);
  RUN(queued_pick_goes_first_and_ends);
  RUN(set_reordered_logs_the_drawn_set);
  RUN(set_unit_changed_refused);
  RUN(set_bound_to_its_workout);
  RUN(skip_and_pass_need_their_save);
  RUN(buttons_act_on_the_drawn_view);
  RUN(failed_last_session_save_same_after_relaunch);
  RUN(budget_reconcile_and_sync_fit_a_small_plan);
  RUN(reconcile_asks_only_the_stored_length);
  RUN(pick_kept_after_a_sync_short_of_40k);
  RUN(memory_shortage_still_blocks_the_exchange_until_reconciled);
  RUN(unreadable_plan_pointer_defers_at_once);
  RUN(unreadable_own_pointer_defers_then_reconciles);
  RUN(plan_not_stored_over_an_unreadable_pointer);
  RUN(keep_and_debug_plans_fit_the_budget);
  RUN(deferred_launch_then_another_workout_retires_the_alarm);
  RUN(set_event_carries_heart_rate);
  RUN(refused_set_keeps_its_readings);
  RUN(relaunch_keeps_workout_heart_rate);
  RUN(sampling_follows_the_live_workout);
  RUN(exit_with_an_overdue_rest_leaves_sampling_off);
  RUN(overdue_rest_readings_not_the_next_sets);
  RUN(phone_done_set_readings_not_the_next_sets);
  RUN(late_rest_timer_keeps_the_sets_readings);
  RUN(phone_done_warmup_or_side_is_a_boundary);
  RUN(launch_without_a_workout_gives_the_period_back);
  RUN(rest_ended_by_down_drops_its_readings);
  RUN(rest_ended_on_the_phone_drops_its_readings);
  RUN(skipped_set_drops_its_readings);
  RUN(set_logged_over_an_overdue_rest_keeps_event_and_totals_together);
  RUN(skip_note_shown_and_cleared);
  RUN(skip_reworks_live_workout);
  RUN(skip_with_failed_reconcile_holds_the_exchange);
  RUN(skip_reconcile_retried_shows_no_summary);
  RUN(skip_after_a_full_note_waits_its_turn);
  RUN(front_tombstone_holds_the_exchange);
  RUN(skip_after_the_note_waits_its_turn);
  RUN(watch_end_saved_soon);
  RUN(launch_counted);
  RUN(launch_short_of_memory_reconciles_before_next_exchange);
  RUN(own_workout_kept_when_plan_comes_short_of_memory);
  RUN(start_short_of_memory_still_starts);
  RUN(late_sent_of_old_sync_not_taken_for_next);
  RUN(late_failure_of_old_sync_not_counted_for_next);
  RUN(version_write_failure_stops_launch);
  RUN(old_layout_not_blessed_until_cleared);
  RUN(launch_without_memory_gives_the_period_back);
  RUN(last_set_opens_finish_once);
  RUN(finish_writes_event_and_shows_summary);
  RUN(finish_retires_rest_and_alarm_while_unconfirmed);
  RUN(refused_finish_changes_nothing);
  RUN(discard_acts_on_the_drawn_workout);
  RUN(phone_end_shows_summary_once);
  RUN(phone_discard_shows_no_summary);
  RUN(no_phone_end_summary_across_a_repair);
  RUN(phone_switch_shows_old_summary);
  RUN(phone_end_retires_alarm_while_unconfirmed);
  RUN(reconcile_publishes_phone_end);
  RUN(failed_reconcile_still_redraws);
  RUN(superset_next_after_failed_selection_saves);
  RUN(superset_selection_newer_than_anchor);
  RUN(superset_anchor_found_by_its_place);
  RUN(superset_next_after_confirm);
  RUN(unreadable_plan_is_not_an_end);
  RUN(relaunch_retires_an_ended_workouts_alarm_while_unconfirmed);
  RUN(end_press_after_the_waiting_line_changed_redraws);
  RUN(summary_close_goes_to_start);
  RUN(last_set_finish_gone_when_its_sync_swaps_the_workout);
  RUN(superset_vanished_selection_falls_back_to_the_phone);
  RUN(all_done_select_after_the_waiting_line_changed_redraws);
  printf("%d failed\n", failures);
  return failures != 0;
}

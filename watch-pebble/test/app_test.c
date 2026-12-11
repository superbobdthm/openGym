// The watch's own files (store.c, link.c, app.c) on the computer, over the stand-in pebble.h in
// test/pebble: launch, the phone half's messages, plans, picks, power cuts and relaunches, driven
// through the same entry points the watch uses. Run by scripts/test-c.sh.
//
// The three files are included here, so a "relaunch" can clear their statics the way a real close
// and reopen does (only storage survives).
#include <pebble.h>

bool fake_log_on;
size_t fake_malloc_fail_from;
size_t fake_malloc_fail_size;
int fake_malloc_fails;
uint64_t fake_now_ms;
bool fake_connected;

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
    fake_now_ms = next->due;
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

static int REFRESHES;  // screens redrawn: each pick outcome must reach the screen
void ui_refresh(void) { REFRESHES++; }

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
  memset(&s_out, 0, sizeof s_out);
  s_retry = NULL;
  memset(TIMERS, 0, sizeof TIMERS);
  IN_FLIGHT = OUT_BEGUN = false;
  boot();
}
// A new watch: nothing stored.
static void fresh(void) {
  fake_reset();
  fake_malloc_fail_from = 0;
  fake_malloc_fail_size = 0;
  fake_malloc_fails = 0;
  fake_now_ms = 1800000000000ull;
  fake_connected = true;
  OPEN_RESULT = APP_MSG_OK;
  NSENT = 0;
  memset(&s_app, 0, sizeof s_app);
  s_buf = NULL;
  s_every = s_expiry = s_next = s_pick_timer = NULL;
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
  CHECK(app_get()->h.pair == 9 && !app_get()->ss.prompt);
  CHECK(!own_pick_stored());
  js_sync("plan-asleep", 9, -1);
  relaunch();
  CHECK(!app_get()->picked);
  CHECK(strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
}

// review T8 R8: the answer goes to the pairing the question was shown for, or nowhere
TEST(prompt_answer_bound_to_its_pairing) {
  paired(7, "plan-asleep");
  fake_connected = false;
  CHECK(app_start());
  fake_connected = true;
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->ss.prompt && app_prompt_dest() == 9);
  uint32_t shown = app_prompt_dest();
  js_status(0, LINK_OK, 10);  // the phone re-paired again before the owner answered
  CHECK(app_prompt_dest() != shown);
  CHECK(!app_resolve_prompt_for(shown, true));
  CHECK(app_get()->ss.prompt && app_get()->h.pair != 9);
  CHECK(app_resolve_prompt_for(app_prompt_dest(), true) && !app_get()->ss.prompt);
}

TEST(pick_dropped_when_repair_question_answered) {
  paired(7, "plan-asleep");
  fake_connected = false;  // a workout started and discarded with the phone away: two events wait
  CHECK(app_start());
  CoreEvent ev;
  core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
  CHECK(app_record(&ev) == OB_OK);
  fake_connected = true;
  app_pick(PICK_RIDS);
  js_pick("plan-asleep", 7);
  CHECK(app_get()->picked);
  js_status(0, LINK_OK, 9);
  CHECK(app_get()->ss.prompt);  // Send or Delete the earlier sets first
  app_resolve_prompt(false);
  CHECK(app_get()->h.pair == 9 && !app_get()->ss.prompt);
  CHECK(!app_get()->picked && !own_pick_stored());
  js_sync("plan-asleep", 9, -1);
  relaunch();
  CHECK(!app_get()->picked);
  CHECK(strcmp(app_get()->plan->template_.name, template_name("plan-asleep")) == 0);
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
TEST(failed_pick_short_of_memory_offers_no_start) {
  for (int k = 1; k <= 3; k++) {
    fresh();
    picked_on_7();
    app_pick(PICK_RIDS);
    phone_takes_all();
    fake_writes = 0;
    fake_fail_once = k;
    fake_malloc_fail_from = CORE_PLAN_MAX;
    fake_malloc_fails = -1;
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

// The answer to the pairing question is saved, but the session after it is not: a relaunch never
// asks again under the account already adopted (Task 7 fixes review R4).
TEST(answered_pairing_question_not_asked_again) {
  for (int send = 0; send < 2; send++)
  for (int k = 1; k <= 4; k++) {
    fresh();
    paired(7, "plan-asleep");
    fake_connected = false;
    CHECK(app_start());
    CoreEvent ev;
    core_make_end_event(&ev, EV_DISCARD, app_get()->plan->workout.id, 1800000100, 0);
    CHECK(app_record(&ev) == OB_OK);
    fake_connected = true;
    js_status(0, LINK_OK, 9);
    CHECK(app_get()->ss.prompt);
    fake_writes = 0;
    fake_cut_at = k;
    app_resolve_prompt(send);
    fake_cut_at = 0;
    fake_connected = false;
    relaunch();
    CHECK(!(app_get()->ss.prompt && app_get()->h.pair == 9));
    CHECK(app_get()->h.pair == (k <= 2 ? 7u : 9u));  // the answer, then the header: writes 1 and 2
    if (app_get()->h.pair == 9) CHECK(app_get()->unsent_other == (send ? 2 : 0));  // as answered
    else CHECK(app_get()->unsent_other == 2);  // nothing of the answer taken
    if (app_get()->h.pair == 7) {  // the answer didn't stick: the question comes again
      fake_connected = true;
      js_status(0, LINK_OK, 9);
      CHECK(app_get()->ss.prompt);
    }
  }
}

// --- Review T7 R5: short of memory is not taken for "no such workout".

TEST(launch_short_of_memory_reconciles_before_next_exchange) {
  paired(7, "plan-asleep");
  fake_malloc_fail_from = CORE_PLAN_MAX;
  fake_malloc_fails = 1;  // the launch's reconcile gets no buffer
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
  CHECK(reopen() == APP_OK);  // the next open works
  CHECK(persist_read_int(KEY_VERSION) == STORE_VERSION);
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

int main(void) {
  RUN(gate_pair_then_plan);
  RUN(gate_relaunch_shows_plan_before_sync);
  RUN(gate_offline_start_and_sets_delivered);
  RUN(gate_sync_every_15_seconds);
  RUN(pick_dropped_when_repaired);
  RUN(pick_dropped_when_repair_question_answered);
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
  RUN(answered_pairing_question_not_asked_again);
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
  RUN(pick_dropped_on_unpair);
  RUN(dropped_pick_answer_not_installed);
  RUN(dropped_pick_answer_refused_while_open);
  RUN(pick_waits_through_a_stale_handoff);
  RUN(start_signature_follows_the_list);
  RUN(prompt_answer_bound_to_its_pairing);
  RUN(pick_dropped_on_pairing_change);
  RUN(queued_pick_goes_first_and_ends);
  RUN(set_reordered_logs_the_drawn_set);
  RUN(set_unit_changed_refused);
  RUN(set_bound_to_its_workout);
  RUN(skip_and_pass_need_their_save);
  RUN(buttons_act_on_the_drawn_view);
  RUN(failed_last_session_save_same_after_relaunch);
  RUN(launch_short_of_memory_reconciles_before_next_exchange);
  RUN(own_workout_kept_when_plan_comes_short_of_memory);
  RUN(start_short_of_memory_still_starts);
  RUN(late_sent_of_old_sync_not_taken_for_next);
  RUN(late_failure_of_old_sync_not_counted_for_next);
  RUN(version_write_failure_stops_launch);
  RUN(old_layout_not_blessed_until_cleared);
  printf("%d failed\n", failures);
  return failures != 0;
}

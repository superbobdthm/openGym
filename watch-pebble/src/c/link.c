// link.c: AppMessages to and from the phone half. Out: an exchange's events, one message each, then
// SYNC (or one PICK). In: JS's status, the plan's parts, the ACK, read into a CoreMsg for app.c.
//
// PEBBLE: an AppMessage is a small dictionary (keys from package.json messageKeys, available here as
// MESSAGE_KEY_*). Only one outgoing message can be on its way at a time: the next goes once the phone
// acknowledged the last (outbox_sent), and a refused one (outbox_failed) is tried twice more.
#include <pebble.h>
#include "app.h"
#include "link.h"
#include "store.h"

#define INBOX_SIZE 2200  // a plan part: four tuples and CORE_PART_MAX bytes (2041), with room to spare
#define OUTBOX_SIZE 512  // the largest event, a set with every field, is about 360
#define RETRIES 2
#define RETRY_MS 300

static struct {
  bool on;
  uint32_t batch;
  int kind;        // XCH_SYNC or XCH_PICK
  int i, total;    // message i of total: a sync's events, then SYNC; a pick's one PICK
  int tries;
  bool flying;     // message i was handed to the system and its "sent" or "failed" is still to come
  char rids[CORE_RIDS_LEN];
} s_out;
static AppTimer *s_retry;
static char s_ack[CORE_BATCH_MAX * CORE_ID_LEN + 1];

static bool still_ours(void) {
  const App *a = app_get();
  return s_out.on && a->link.active && a->link.batch == s_out.batch;
}

static bool write_event(DictionaryIterator *it, const CoreEvent *e) {
  bool ok = dict_write_uint32(it, MESSAGE_KEY_BATCH, s_out.batch) == DICT_OK &&
            dict_write_uint8(it, MESSAGE_KEY_T, e->type) == DICT_OK &&
            dict_write_cstring(it, MESSAGE_KEY_ID, e->id) == DICT_OK &&
            dict_write_cstring(it, MESSAGE_KEY_WID, e->wid) == DICT_OK &&
            dict_write_uint32(it, MESSAGE_KEY_AT, e->at) == DICT_OK &&
            dict_write_uint16(it, MESSAGE_KEY_MS, e->ms) == DICT_OK;
  if (ok && e->type == EV_START) ok = dict_write_cstring(it, MESSAGE_KEY_RIDS, e->rids) == DICT_OK;
  if (ok && e->type == EV_SET_DONE) {
    ok = dict_write_cstring(it, MESSAGE_KEY_EX, e->ex_id) == DICT_OK &&
         dict_write_uint8(it, MESSAGE_KEY_EI, e->ei) == DICT_OK &&
         dict_write_uint8(it, MESSAGE_KEY_SI, e->si) == DICT_OK &&
         dict_write_uint8(it, MESSAGE_KEY_SIDE, e->side) == DICT_OK;
    if (ok && e->sid[0]) ok = dict_write_cstring(it, MESSAGE_KEY_SID, e->sid) == DICT_OK;
    if (ok && (e->has & HAS_W)) ok = dict_write_int32(it, MESSAGE_KEY_W, e->w) == DICT_OK;
    if (ok && (e->has & HAS_R)) ok = dict_write_int16(it, MESSAGE_KEY_R, e->r) == DICT_OK;
    if (ok && (e->has & HAS_SEC)) ok = dict_write_int16(it, MESSAGE_KEY_SEC, e->sec) == DICT_OK;
    if (ok && e->hr_avg > 0 && e->hr_max > 0)
      ok = dict_write_uint8(it, MESSAGE_KEY_HRA, e->hr_avg) == DICT_OK && dict_write_uint8(it, MESSAGE_KEY_HRM, e->hr_max) == DICT_OK;
  }
  return ok;
}

// Message i, written and handed to the system; false when it could not be.
static bool send_current(void) {
  App *a = app_get();
  DictionaryIterator *it;
  if (app_message_outbox_begin(&it) != APP_MSG_OK) return false;
  bool ok;
  if (s_out.kind == XCH_PICK) {
    ok = dict_write_uint32(it, MESSAGE_KEY_BATCH, s_out.batch) == DICT_OK &&
         dict_write_cstring(it, MESSAGE_KEY_PICK, s_out.rids) == DICT_OK &&
         dict_write_cstring(it, MESSAGE_KEY_PFX, a->h.prefix) == DICT_OK &&
         dict_write_uint32(it, MESSAGE_KEY_PAIR, a->link.pair) == DICT_OK;
  } else if (s_out.i < s_out.total - 1) {
    // read back from storage one at a time: the events are never all in memory
    CoreEvent ev;
    ok = core_outbox_read(&STORE, &a->h, a->link.sent_from + (uint32_t)s_out.i, &ev) &&
         strcmp(ev.id, a->link.sent_ids[s_out.i]) == 0 && write_event(it, &ev);
  } else {
    ok = dict_write_uint32(it, MESSAGE_KEY_SYNC, s_out.batch) == DICT_OK &&
         dict_write_uint8(it, MESSAGE_KEY_COUNT, a->link.sent_n) == DICT_OK &&
         dict_write_cstring(it, MESSAGE_KEY_PFX, a->h.prefix) == DICT_OK &&
         dict_write_uint32(it, MESSAGE_KEY_PAIR, a->link.pair) == DICT_OK;
  }
  s_out.flying = ok && app_message_outbox_send() == APP_MSG_OK;
  return s_out.flying;
}

static void failed_once(void);

static void retry(void *data) {
  s_retry = NULL;
  if (!still_ours()) return;
  if (!send_current()) failed_once();
}

static void failed_once(void) {
  if (++s_out.tries > RETRIES) {
    uint32_t batch = s_out.batch;
    link_stop();
    app_on_send_failed(batch);
    return;
  }
  if (s_retry) app_timer_cancel(s_retry);
  s_retry = app_timer_register(RETRY_MS, retry, NULL);
}

static void start(int kind, int total) {
  link_stop();
  s_out.on = true;
  s_out.batch = app_get()->link.batch;
  s_out.kind = kind;
  s_out.i = 0;
  s_out.total = total;
  s_out.tries = 0;
  s_out.flying = false;
  if (!send_current()) failed_once();
}

void link_send_sync(void) { start(XCH_SYNC, app_get()->link.sent_n + 1); }

void link_send_pick(const char *rids) {
  snprintf(s_out.rids, sizeof s_out.rids, "%s", rids);
  start(XCH_PICK, 1);
}

void link_stop(void) {
  s_out.on = false;
  if (s_retry) {
    app_timer_cancel(s_retry);
    s_retry = NULL;
  }
}

// Whether the system's "sent" or "failed" is for the message this exchange has on its way: a
// cancelled exchange's message can still be on its way when the next exchange begins (Task 7 review
// R6). PEBBLE: the callback's iterator is the message that was sent; its exchange number is BATCH, or
// SYNC on the sync's last message.
static bool num(DictionaryIterator *it, uint32_t key, int32_t *out);
static bool for_ours(DictionaryIterator *it) {
  int32_t b;
  if (!still_ours() || !s_out.flying) return false;
  if (!num(it, MESSAGE_KEY_BATCH, &b) && !num(it, MESSAGE_KEY_SYNC, &b)) return false;
  return (uint32_t)b == s_out.batch;
}

static void on_sent(DictionaryIterator *it, void *ctx) {
  if (!for_ours(it)) return;
  s_out.flying = false;
  s_out.tries = 0;
  if (++s_out.i >= s_out.total) {
    s_out.on = false;  // all out: JS answers now
    return;
  }
  if (!send_current()) failed_once();
}

static void on_failed(DictionaryIterator *it, AppMessageResult reason, void *ctx) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "message %d not delivered (%d)", s_out.i, (int)reason);
  if (!for_ours(it)) return;
  s_out.flying = false;
  failed_once();
}

// A whole number from a tuple, whatever width JS chose (PebbleKit JS sends numbers as 32-bit ints).
static bool num(DictionaryIterator *it, uint32_t key, int32_t *out) {
  Tuple *t = dict_find(it, key);
  if (!t) return false;
  if (t->type == TUPLE_INT) {
    *out = t->length == 1 ? t->value->int8 : t->length == 2 ? t->value->int16 : t->value->int32;
    return true;
  }
  if (t->type == TUPLE_UINT) {
    *out = t->length == 1 ? t->value->uint8 : t->length == 2 ? t->value->uint16 : (int32_t)t->value->uint32;
    return true;
  }
  return false;
}

static void on_received(DictionaryIterator *it, void *ctx) {
  CoreMsg m;
  memset(&m, 0, sizeof m);
  int32_t v;
  if (num(it, MESSAGE_KEY_BATCH, &v)) { m.has |= MSG_BATCH; m.batch = (uint32_t)v; }
  if (num(it, MESSAGE_KEY_LINK, &v)) { m.has |= MSG_LINK; m.link = v; }
  if (num(it, MESSAGE_KEY_PAIR, &v)) { m.has |= MSG_PAIR; m.pair = (uint32_t)v; }
  if (num(it, MESSAGE_KEY_PART, &v)) { m.has |= MSG_PART; m.part = v; }
  if (num(it, MESSAGE_KEY_PARTS, &v)) { m.has |= MSG_PARTS; m.parts = v; }
  if (num(it, MESSAGE_KEY_PICKED, &v)) { m.has |= MSG_PICKED; m.picked = v; }
  Tuple *t = dict_find(it, MESSAGE_KEY_PLAN);
  if (t && t->type == TUPLE_BYTE_ARRAY) {
    m.has |= MSG_PLAN;
    m.plan = t->value->data;
    m.plan_len = t->length;
  }
  t = dict_find(it, MESSAGE_KEY_ACK);
  if (t && t->type == TUPLE_CSTRING) {
    // copied out with its end made sure of: an empty list may come with no terminator at all
    size_t n = t->length < sizeof s_ack ? t->length : sizeof s_ack - 1;
    memcpy(s_ack, t->value->cstring, n);
    s_ack[n] = 0;
    m.has |= MSG_ACK;
    m.ack = s_ack;
  }
  if (!(m.has & MSG_BATCH)) return;
  app_on_message(&m);
}

static void on_dropped(AppMessageResult reason, void *ctx) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "incoming message dropped (%d)", (int)reason);
}

void link_init(void) {
  app_message_register_inbox_received(on_received);
  app_message_register_inbox_dropped(on_dropped);
  app_message_register_outbox_sent(on_sent);
  app_message_register_outbox_failed(on_failed);
  // PEBBLE: the two buffers come out of the app's heap, so they are no bigger than the largest message.
  app_message_open(INBOX_SIZE, OUTBOX_SIZE);
}

void link_deinit(void) {
  link_stop();
  app_message_deregister_callbacks();
}

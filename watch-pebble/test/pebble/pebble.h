// pebble.h, a stand-in for the host tests of app.c, link.c and store.c (test/app_test.c). Only what
// those files use. Values and contracts are copied from the SDK 4.44 header
// (sdk-core/pebble/emery/include/pebble.h); the line given with each is where they come from.
//
// Storage sits over test/fake_persist.h, so a test can cut the power or fail one write. Timers run
// only when the test moves the clock. One outgoing AppMessage can be on its way at a time, as on the
// watch; the test decides when (and whether) the phone acknowledges it.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fake_persist.h"
#include "message_keys.h"  // made from package.json's messageKeys by scripts/test-c.sh

// --- Status codes (pebble.h:3306-3354)
typedef int32_t status_t;
enum { S_SUCCESS = 0, E_ERROR = -1, E_INTERNAL = -3, E_INVALID_ARGUMENT = -4, E_OUT_OF_STORAGE = -6,
       E_OUT_OF_RESOURCES = -7, E_RANGE = -8, E_DOES_NOT_EXIST = -9, S_TRUE = 1 };

// --- Logging
enum { APP_LOG_LEVEL_ERROR = 1, APP_LOG_LEVEL_WARNING = 50, APP_LOG_LEVEL_INFO = 100, APP_LOG_LEVEL_DEBUG = 200 };
extern bool fake_log_on;
#define APP_LOG(level, ...) do { (void)(level); if (fake_log_on) { printf("    log: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// --- Memory: a test can make the next borrowings of at least `fake_malloc_fail_from` bytes fail.
extern size_t fake_malloc_fail_from;  // 0: never
extern int fake_malloc_fails;         // how many of those fail before it works again (-1: all)
extern size_t fake_malloc_fail_size;  // 0: any; else only borrowings of exactly this many bytes fail
extern uint64_t fake_malloc_step_ms;  // the clock moves on by this at each borrowing (work takes time)
extern uint64_t fake_now_ms;
// A heap budget (Task 10a): with `fake_heap_cap` set, a borrowing fails once the bytes borrowed and not
// given back would pass it. Every borrowing carries its size in front, so free gives it back. The cap
// is set relative to what is live: `fake_heap_arm(size, free)` makes it "live + free" right after the
// next borrowing of `size` bytes (the CorePlan at launch), so the test models the watch's free heap
// whatever the host's structs weigh. Demand only: the watch's fragmentation is not modelled.
extern size_t fake_heap_cap;       // 0: no budget
extern size_t fake_heap_live;      // bytes borrowed and not given back
extern size_t fake_heap_arm_size;  // 0: nothing armed
extern size_t fake_heap_arm_free;
#define FAKE_HEAP_HDR 16
static inline void *fake_malloc(size_t n) {
  fake_now_ms += fake_malloc_step_ms;
  bool sized = !fake_malloc_fail_size || n == fake_malloc_fail_size;
  if (fake_malloc_fail_from && n >= fake_malloc_fail_from && sized && fake_malloc_fails != 0) {
    if (fake_malloc_fails > 0) fake_malloc_fails--;
    return NULL;
  }
  if (fake_heap_cap && fake_heap_live + n > fake_heap_cap) return NULL;
  unsigned char *b = malloc(n + FAKE_HEAP_HDR);
  if (!b) return NULL;
  memcpy(b, &n, sizeof n);
  fake_heap_live += n;
  if (fake_heap_arm_size && n == fake_heap_arm_size) {
    fake_heap_cap = fake_heap_live + fake_heap_arm_free;
    fake_heap_arm_size = 0;
  }
  return b + FAKE_HEAP_HDR;
}
static inline void fake_free(void *p) {
  if (!p) return;
  unsigned char *b = (unsigned char *)p - FAKE_HEAP_HDR;
  size_t n;
  memcpy(&n, b, sizeof n);
  fake_heap_live -= n;
  free(b);
}
static inline void fake_heap_arm(size_t size, size_t free_bytes) {
  fake_heap_arm_size = size;
  fake_heap_arm_free = free_bytes;
}
static inline void fake_heap_budget(size_t free_bytes) { fake_heap_cap = fake_heap_live + free_bytes; }
#define malloc(n) fake_malloc(n)
#define free(p) fake_free(p)
static inline size_t heap_bytes_free(void) { return 60000; }

// --- Storage (pebble.h:3374-3442). persist_write_* return the bytes written, else a negative
// StatusCode; persist_delete returns S_TRUE, or E_DOES_NOT_EXIST when nothing was there.
static inline bool persist_exists(const uint32_t key) { return key < FAKE_KEYS && FAKE[key].used; }
static inline int persist_read_data(const uint32_t key, void *buf, const size_t size) {
  int r = fake_read(key, buf, size);
  return r < 0 ? E_DOES_NOT_EXIST : r;
}
static inline int persist_write_data(const uint32_t key, const void *data, const size_t size) {
  return fake_write(key, data, size) ? (int)size : E_OUT_OF_STORAGE;
}
static inline int32_t persist_read_int(const uint32_t key) {
  int32_t v = 0;  // "If the value has not yet been set, this will return 0."
  fake_read(key, &v, sizeof v);
  return v;
}
static inline status_t persist_write_int(const uint32_t key, const int32_t value) {
  return fake_write(key, &value, sizeof value) ? (status_t)sizeof value : E_OUT_OF_STORAGE;
}
static inline status_t persist_delete(const uint32_t key) {
  bool was = persist_exists(key);
  if (!fake_remove(key)) return E_ERROR;
  return was ? S_TRUE : E_DOES_NOT_EXIST;
}

// --- Time: the test's clock.
extern uint64_t fake_now_ms;  // since the epoch
extern uint64_t fake_now_step_ms;  // the clock moves on by this after each read (0: it stands)
extern int fake_now_reads;
static inline uint16_t time_ms(time_t *t, uint16_t *ms) {
  uint64_t n = fake_now_ms;
  fake_now_ms += fake_now_step_ms;
  fake_now_reads++;
  if (t) *t = (time_t)(n / 1000);
  if (ms) *ms = (uint16_t)(n % 1000);
  return (uint16_t)(n % 1000);
}
#define time(t) ((time_t)(fake_now_ms / 1000))

// --- Timers: they fire from fake_advance only.
typedef void (*AppTimerCallback)(void *data);
typedef struct AppTimer AppTimer;
AppTimer *app_timer_register(uint32_t ms, AppTimerCallback cb, void *data);
void app_timer_cancel(AppTimer *t);

// --- Wakeup (pebble.h:3450-3506). Up to 8 per app; none within a minute of another of the app's own
// (E_RANGE); a time in the past is E_INVALID_ARGUMENT. Kept by the system: they outlive a close.
typedef int32_t WakeupId;
typedef void (*WakeupHandler)(WakeupId wakeup_id, int32_t cookie);
void wakeup_service_subscribe(WakeupHandler handler);
WakeupId wakeup_schedule(time_t timestamp, int32_t cookie, bool notify_if_missed);
void wakeup_cancel(WakeupId wakeup_id);
void wakeup_cancel_all(void);
bool wakeup_get_launch_event(WakeupId *wakeup_id, int32_t *cookie);
bool wakeup_query(WakeupId wakeup_id, time_t *timestamp);

// --- Launch reason (pebble.h:3520-3546)
typedef enum {
  APP_LAUNCH_SYSTEM = 0, APP_LAUNCH_USER, APP_LAUNCH_PHONE, APP_LAUNCH_WAKEUP, APP_LAUNCH_WORKER,
  APP_LAUNCH_QUICK_LAUNCH, APP_LAUNCH_TIMELINE_ACTION, APP_LAUNCH_SMARTSTRAP,
} AppLaunchReason;
AppLaunchReason launch_reason(void);

// --- Vibes (pebble.h:8949, 8956): counted by the test.
void vibes_short_pulse(void);
void vibes_double_pulse(void);

// --- The phone connection
extern bool fake_connected;
static inline bool connection_service_peek_pebble_app_connection(void) { return fake_connected; }

// --- Dictionaries (pebble.h:1898-1964). The real Tuple is packed with its value inline; here the
// value is a pointer to the same union, which is all link.c reads (t->value->int32, ->data, ...).
typedef enum {
  DICT_OK = 0, DICT_NOT_ENOUGH_STORAGE = 1 << 1, DICT_INVALID_ARGS = 1 << 2,
} DictionaryResult;
typedef enum { TUPLE_BYTE_ARRAY = 0, TUPLE_CSTRING = 1, TUPLE_UINT = 2, TUPLE_INT = 3 } TupleType;
#define FAKE_VALUE_MAX 2048
typedef union {
  uint8_t data[FAKE_VALUE_MAX];
  char cstring[FAKE_VALUE_MAX];
  uint8_t uint8; uint16_t uint16; uint32_t uint32;
  int8_t int8; int16_t int16; int32_t int32;
} TupleValue;
typedef struct {
  uint32_t key;
  TupleType type;
  uint16_t length;
  TupleValue *value;
} Tuple;
#define FAKE_TUPLES 16
typedef struct {
  int n;
  Tuple t[FAKE_TUPLES];
  TupleValue v[FAKE_TUPLES];
  size_t bytes, max;  // the dictionary's size so far and its buffer (the outbox's size)
} DictionaryIterator;

DictionaryResult fake_dict_put(DictionaryIterator *it, uint32_t key, TupleType type, const void *data, uint16_t len);
static inline DictionaryResult dict_write_uint8(DictionaryIterator *it, uint32_t key, uint8_t v) { return fake_dict_put(it, key, TUPLE_UINT, &v, 1); }
static inline DictionaryResult dict_write_uint16(DictionaryIterator *it, uint32_t key, uint16_t v) { return fake_dict_put(it, key, TUPLE_UINT, &v, 2); }
static inline DictionaryResult dict_write_uint32(DictionaryIterator *it, uint32_t key, uint32_t v) { return fake_dict_put(it, key, TUPLE_UINT, &v, 4); }
static inline DictionaryResult dict_write_int16(DictionaryIterator *it, uint32_t key, int16_t v) { return fake_dict_put(it, key, TUPLE_INT, &v, 2); }
static inline DictionaryResult dict_write_int32(DictionaryIterator *it, uint32_t key, int32_t v) { return fake_dict_put(it, key, TUPLE_INT, &v, 4); }
static inline DictionaryResult dict_write_cstring(DictionaryIterator *it, uint32_t key, const char *s) {
  return fake_dict_put(it, key, TUPLE_CSTRING, s, (uint16_t)(strlen(s) + 1));
}
static inline Tuple *dict_find(const DictionaryIterator *it, const uint32_t key) {
  for (int i = 0; i < it->n; i++)
    if (it->t[i].key == key) return (Tuple *)&it->t[i];
  return NULL;
}

// --- AppMessage (pebble.h:2479-2600). outbox_sent/outbox_failed get the iterator of the message
// that was sent ("The iterator will be in the final state that was sent"). Only one outgoing message
// is on its way at a time: outbox_begin answers APP_MSG_BUSY until the phone has answered it.
typedef enum {
  APP_MSG_OK = 0, APP_MSG_SEND_TIMEOUT = 1 << 1, APP_MSG_SEND_REJECTED = 1 << 2,
  APP_MSG_NOT_CONNECTED = 1 << 3, APP_MSG_APP_NOT_RUNNING = 1 << 4, APP_MSG_INVALID_ARGS = 1 << 5,
  APP_MSG_BUSY = 1 << 6, APP_MSG_BUFFER_OVERFLOW = 1 << 7, APP_MSG_OUT_OF_MEMORY = 1 << 12,
} AppMessageResult;
typedef void (*AppMessageInboxReceived)(DictionaryIterator *it, void *ctx);
typedef void (*AppMessageInboxDropped)(AppMessageResult reason, void *ctx);
typedef void (*AppMessageOutboxSent)(DictionaryIterator *it, void *ctx);
typedef void (*AppMessageOutboxFailed)(DictionaryIterator *it, AppMessageResult reason, void *ctx);

void app_message_register_inbox_received(AppMessageInboxReceived cb);
void app_message_register_inbox_dropped(AppMessageInboxDropped cb);
void app_message_register_outbox_sent(AppMessageOutboxSent cb);
void app_message_register_outbox_failed(AppMessageOutboxFailed cb);
void app_message_deregister_callbacks(void);
AppMessageResult app_message_open(const uint32_t size_inbound, const uint32_t size_outbound);
AppMessageResult app_message_outbox_begin(DictionaryIterator **iterator);
AppMessageResult app_message_outbox_send(void);

// --- HealthService (hr.c; its own test, test/hr_test.c, gives the bodies)
typedef int32_t HealthValue;
typedef enum { HealthMetricHeartRateBPM = 10 } HealthMetric;
typedef enum { HealthEventSignificantUpdate = 0, HealthEventHeartRateUpdate = 4 } HealthEventType;
typedef void (*HealthEventHandler)(HealthEventType event, void *context);
bool health_service_events_subscribe(HealthEventHandler handler, void *context);
bool health_service_events_unsubscribe(void);
bool health_service_set_heart_rate_sample_period(uint16_t interval_sec);
HealthValue health_service_peek_current_value(HealthMetric metric);

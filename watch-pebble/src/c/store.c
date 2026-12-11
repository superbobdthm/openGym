// store.c: core.c's storage interface over the Pebble's own key-value storage.
//
// PEBBLE: persist_* is a small key-value store kept on the watch's flash, per app, kept across
// launches and app updates (same UUID). A value is at most 256 bytes; this app may keep 1 MB in all
// on the Pebble Time 2. A write either lands whole or fails: core.c orders its writes so a power cut
// between any two still leaves a state the next launch can read.
#include <pebble.h>
#include "store.h"

#define STORE_VERSION 1  // the layout of core.c's keys; a new layout clears the old data

static bool st_write(uint32_t key, const void *data, size_t len) {
  // PEBBLE: persist_write_data returns the bytes written, or a negative status_t on failure.
  return persist_write_data(key, data, len) == (int)len;
}

static int st_read(uint32_t key, void *buf, size_t len) {
  // the bytes read (core.c checks the length it expects), or E_DOES_NOT_EXIST (negative)
  return persist_read_data(key, buf, len);
}

static bool st_remove(uint32_t key) {
  // PEBBLE: persist_delete returns S_TRUE when it deleted, E_DOES_NOT_EXIST when there was nothing.
  status_t r = persist_delete(key);
  return r >= 0 || r == E_DOES_NOT_EXIST;
}

const CorePersist STORE = { st_write, st_read, st_remove };

static void clear_range(uint32_t from, uint32_t to) {
  for (uint32_t k = from; k < to; k++) persist_delete(k);
}

void store_init(void) {
  int32_t v = persist_exists(KEY_VERSION) ? persist_read_int(KEY_VERSION) : 0;
  if (v == STORE_VERSION) return;
  if (v != 0) {  // another layout: nothing of it can be read as this one
    clear_range(KEY_PLAN_PTR, KEY_OWN_PTR + 1);
    persist_delete(KEY_SESSION);
    persist_delete(KEY_OUTBOX);
    clear_range(KEY_SLOT_A, KEY_OWN + CORE_SLOT_VALUES);
    clear_range(KEY_EVENTS, KEY_EVENTS + CORE_OUTBOX_MAX);
  }
  persist_write_int(KEY_VERSION, STORE_VERSION);
}

// fake_persist.h: the watch's storage for the host tests, over an array. It counts writes (a removal
// is one) and can
// cut the power at the k-th write (that write and every later one fail, as if the watch died) or fail
// one single write (a full flash, a busy bus: the next works again), or one read of a key. After a cut
// the test "relaunches" by reading back what got written.
#pragma once

#include <string.h>

#include "core.h"

#define FAKE_KEYS 1700

typedef struct {
  bool used;
  uint16_t len;
  uint8_t data[256];
} FakeValue;

static FakeValue FAKE[FAKE_KEYS];
static int fake_writes;      // writes tried since fake_reset
static int fake_cut_at;      // 0: never; else the write number that dies, with all after it
static int fake_fail_once;   // 0: never; else the one write number that fails
static int fake_fail_key = -1; // -1: never; else the next write (or removal) of this key fails, once
static int fake_fail_key_left;  // more than 1: that many writes (or removals) of the key fail in a row
static int fake_read_fail_key = -1; // -1: never; else a read of this key fails, once (a busy bus)
static int fake_read_fail_skip;      // reads of that key that still work before the one that fails

static void fake_reset(void) {
  memset(FAKE, 0, sizeof FAKE);
  fake_writes = fake_cut_at = fake_fail_once = 0;
  fake_fail_key = -1;
  fake_fail_key_left = 0;
  fake_read_fail_key = -1;
  fake_read_fail_skip = 0;
}

static bool fake_key_fails(uint32_t key) {
  if (fake_fail_key < 0 || key != (uint32_t)fake_fail_key) return false;
  if (fake_fail_key_left > 1) fake_fail_key_left--;
  else fake_fail_key = -1, fake_fail_key_left = 0;
  return true;
}

static bool fake_write(uint32_t key, const void *data, size_t len) {
  fake_writes++;
  if (fake_key_fails(key)) return false;
  if (fake_cut_at && fake_writes >= fake_cut_at) return false;
  if (fake_fail_once && fake_writes == fake_fail_once) return false;
  if (key >= FAKE_KEYS || len > 256) return false;
  FAKE[key].used = true;
  FAKE[key].len = (uint16_t)len;
  memcpy(FAKE[key].data, data, len);
  return true;
}

static int fake_read(uint32_t key, void *buf, size_t len) {
  if (fake_read_fail_key >= 0 && key == (uint32_t)fake_read_fail_key && fake_read_fail_skip-- <= 0) {
    fake_read_fail_key = -1;
    fake_read_fail_skip = 0;
    return -1;  // as the SDK reports it: E_DOES_NOT_EXIST, while persist_exists says it is there
  }
  if (key >= FAKE_KEYS || !FAKE[key].used) return -1;
  size_t n = FAKE[key].len < len ? FAKE[key].len : len;
  memcpy(buf, FAKE[key].data, n);
  return (int)n;
}

static bool fake_remove(uint32_t key) {
  fake_writes++;
  if (fake_key_fails(key)) return false;
  if (fake_cut_at && fake_writes >= fake_cut_at) return false;
  if (fake_fail_once && fake_writes == fake_fail_once) return false;
  if (key < FAKE_KEYS) FAKE[key].used = false;
  return true;
}

// What persist_exists answers on the watch: the caller of core_plan_len/store/install passes it.
static bool fake_there(uint32_t key) { return key < FAKE_KEYS && FAKE[key].used; }

static const CorePersist FAKE_PERSIST = { fake_write, fake_read, fake_remove };

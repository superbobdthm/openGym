// hr.c on the computer (Task 11 code review r1 R4): the HealthService stands in here, so what the
// app asks of it, and what happens when it refuses, is checked. Run by scripts/test-c.sh.
#include <pebble.h>

bool fake_log_on;
static bool SUB_OK = true, PERIOD_OK = true, SUBSCRIBED;
static int PERIOD = -1, PERIOD_CALLS, REDRAWS;
static HealthEventHandler HANDLER;
static HealthValue BPM;
bool health_service_events_subscribe(HealthEventHandler h, void *c) {
  (void)c;
  if (!SUB_OK) return false;
  HANDLER = h;
  SUBSCRIBED = true;
  return true;
}
bool health_service_events_unsubscribe(void) { SUBSCRIBED = false; HANDLER = NULL; return true; }
bool health_service_set_heart_rate_sample_period(uint16_t s) {
  PERIOD_CALLS++;
  if (!PERIOD_OK) return false;
  PERIOD = s;
  return true;
}
HealthValue health_service_peek_current_value(HealthMetric m) { (void)m; return BPM; }
void ui_hr_changed(void) { REDRAWS++; }
static int BOUNDARIES;
void app_hr_boundary(void) { BOUNDARIES++; }

#include "../src/c/hr.c"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define TEST(name) static void name(void)
#define RUN(name) do { int f = failures; reset(); name(); printf("%s %s\n", failures == f ? "ok  " : "FAIL", #name); } while (0)

static void reset(void) {
  s_on = s_period = false;
  memset(&s_set, 0, sizeof s_set);
  s_now = 0;
  SUB_OK = PERIOD_OK = true;
  SUBSCRIBED = false;
  PERIOD = -1;
  PERIOD_CALLS = REDRAWS = BOUNDARIES = 0;
  HANDLER = NULL;
  BPM = 0;
}
static void reading(int bpm) {
  BPM = bpm;
  if (HANDLER) HANDLER(HealthEventHeartRateUpdate, NULL);
}

TEST(start_samples_and_stop_gives_the_period_back) {
  hr_workout_start();
  CHECK(hr_workout_on() && SUBSCRIBED && PERIOD == HR_PERIOD_S);
  reading(120);
  reading(250);  // implausible: not kept, not shown
  CoreHr h;
  hr_set_get(&h);
  CHECK(h.n == 1 && hr_now() == 120 && REDRAWS == 1);
  CHECK(BOUNDARIES == 2);  // each reading looks for a set boundary first (r2 R2)
  hr_workout_stop();
  CHECK(!hr_workout_on() && !SUBSCRIBED && PERIOD == 0 && !hr_pending() && hr_now() == 0);
}

TEST(refused_subscription_is_not_sampling) {
  SUB_OK = false;
  hr_workout_start();
  CHECK(!hr_workout_on());  // the next look tries again
  CHECK(PERIOD_CALLS == 0 && !hr_pending());  // no faster sampling with nothing to read it
  SUB_OK = true;
  hr_workout_start();
  CHECK(hr_workout_on() && PERIOD == HR_PERIOD_S);
}

TEST(refused_reset_is_tried_again) {
  hr_workout_start();
  PERIOD_OK = false;
  hr_workout_stop();
  CHECK(!hr_workout_on() && !SUBSCRIBED && hr_pending());  // still 5 s
  PERIOD_OK = true;
  hr_workout_stop();
  CHECK(PERIOD == 0 && !hr_pending());
}

TEST(launch_gives_back_a_period_left_by_the_last_run) {
  PERIOD = HR_PERIOD_S;  // a reset that failed before the last exit
  hr_init();
  CHECK(hr_pending() && !hr_workout_on());
  hr_workout_stop();  // what the app does with no workout live
  CHECK(PERIOD == 0 && !hr_pending());
}

TEST(refused_period_still_samples) {
  PERIOD_OK = false;
  hr_workout_start();
  CHECK(hr_workout_on() && SUBSCRIBED && hr_pending());  // the system's own pace, still read
  PERIOD_OK = true;
  hr_workout_stop();
  CHECK(PERIOD == 0 && !hr_pending());
}

int main(void) {
  RUN(start_samples_and_stop_gives_the_period_back);
  RUN(refused_subscription_is_not_sampling);
  RUN(refused_reset_is_tried_again);
  RUN(launch_gives_back_a_period_left_by_the_last_run);
  RUN(refused_period_still_samples);
  printf("%d failed\n", failures);
  return failures ? 1 : 0;
}

// hr.c: heart rate during a workout (Task 11; spec "Heart rate"). Pebble glue only: the math (readings
// outside 30 to 240 dropped, the average rounded) is core.c's, tested on the computer.
//
// PEBBLE: the HealthService gives the heart-rate sensor's readings. By default the system samples
// when it sees fit (every few minutes at rest, more often when you move); an app can ask for a period
// with health_service_set_heart_rate_sample_period. That request outlives the app unless it is set
// back to 0, so the watch's battery would pay for it after the workout: hr_workout_stop sets it back,
// and app_deinit calls it. Each new reading comes as a HealthEventHeartRateUpdate to the handler given
// to health_service_events_subscribe; the value is read with health_service_peek_current_value.
#include <pebble.h>
#include "hr.h"
#include "ui.h"
#include "app.h"

static bool s_on;      // heart-rate events subscribed: sampling
static bool s_period;  // our sample period may still be in force: set back to 0 until that works (review R4)
static CoreHr s_set;  // the current set's readings
static int s_now;     // the last plausible reading, for the screens

static void on_health(HealthEventType type, void *context) {
  if (type != HealthEventHeartRateUpdate || !s_on) return;
  app_hr_boundary();  // a rest or set that ended since the last look starts the set over first (r2 R2)
  HealthValue bpm = health_service_peek_current_value(HealthMetricHeartRateBPM);
  core_hr_add(&s_set, (int)bpm);  // implausible values are dropped there
  if (bpm > 30 && bpm < 240) {
    s_now = (int)bpm;
    ui_hr_changed();
  }
}

// A launch does not know whether the last run gave its period back (a refused reset, a crash): the
// first look with no workout live sets it back (hr_pending; app.c hr_follow).
void hr_init(void) { s_period = true; }

void hr_workout_start(void) {
  if (s_on) return;
  // no events, no sampling: the faster period is not asked for, and the next look tries again
  if (!health_service_events_subscribe(on_health, NULL)) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "no heart-rate events");
    return;
  }
  s_on = true;
  memset(&s_set, 0, sizeof s_set);
  s_now = 0;
  s_period = true;  // refused, the system's own pace is still read
  if (!health_service_set_heart_rate_sample_period(HR_PERIOD_S)) APP_LOG(APP_LOG_LEVEL_WARNING, "heart-rate period refused");
}

void hr_workout_stop(void) {
  if (s_on) {
    s_on = false;
    health_service_events_unsubscribe();
  }
  memset(&s_set, 0, sizeof s_set);
  s_now = 0;
  // back to the system's own sampling; refused, the next stop (the next look, the exit) tries again
  if (s_period && health_service_set_heart_rate_sample_period(0)) s_period = false;
}

bool hr_workout_on(void) { return s_on; }
bool hr_pending(void) { return s_period; }

void hr_set_begin(void) { memset(&s_set, 0, sizeof s_set); }

void hr_set_get(CoreHr *out) { *out = s_set; }

int hr_now(void) { return s_now; }

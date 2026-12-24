// hr.h: heart rate during a workout (Task 11). The sensor is sampled every HR_PERIOD_S seconds while a
// workout runs; a set's readings go with its event, then into the workout's totals in the session.
#pragma once
#include <stdbool.h>
#include "core.h"

#define HR_PERIOD_S 5  // Doug 2026-12-24 (the proposal was 1 s)

void hr_workout_start(void);
void hr_workout_stop(void);
bool hr_workout_on(void);
void hr_set_begin(void);                 // the current set's readings start over
bool hr_set_peek(int *avg, int *max);    // the current set's average and max; false with no readings
void hr_set_take(CoreHr *out);           // its readings, and the set starts over (after it was recorded)
int hr_now(void);                        // the last plausible reading, 0 when none

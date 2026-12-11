// hr.h: heart rate during a workout. No-ops until Task 11.
#pragma once
#include <stdbool.h>

void hr_workout_start(void);
void hr_workout_stop(void);
void hr_set_begin(void);
bool hr_set_end(int *avg, int *max);  // false with no readings
int hr_now(void);                     // 0 when unknown

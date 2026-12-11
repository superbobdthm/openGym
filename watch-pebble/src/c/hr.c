// hr.c: heart rate during a workout. Task 11 fills these in; until then a set carries no heart rate.
#include "hr.h"

void hr_workout_start(void) {}
void hr_workout_stop(void) {}
void hr_set_begin(void) {}
bool hr_set_end(int *avg, int *max) {
  *avg = *max = 0;
  return false;
}
int hr_now(void) { return 0; }

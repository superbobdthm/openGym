// fmt.c: the strings table and the shared formatters (see fmt.h). No em dashes in what the user reads.
#include "fmt.h"
#include <stdio.h>

static const char *const STR[S_COUNT] = {
  [S_CONTINUE] = "Continue workout",
  [S_USE_PHONE] = "Use your phone for this workout",
  [S_TODAY] = "Today",
  [S_PICKED] = "Picked",
  [S_START] = "Start",
  [S_START_ON_PHONE] = "Start this one on your phone",
  [S_START_A_ROUTINE] = "Start a routine on your phone",
  [S_SYNCING] = "Syncing...",
  [S_OTHER_ROUTINES] = "Other routines",
  [S_MORE_ON_PHONE] = "+%d more on your phone",
  [S_PHONE_ONLY] = "On your phone only",
  [S_WEEK_STREAK] = "%d week streak",
  [S_ASKING] = "Asking your phone...",
  [S_PICK_CHANGED] = "That routine changed on your phone",
  [S_PICK_FAILED] = "Needs your phone",
  [S_BACK_TO_CANCEL] = "Back cancels",
  [S_SET_OF] = "Set %d of %d",
  [S_WARMUP] = "Warm-up",
  [S_LEFT] = "Left",
  [S_RIGHT] = "Right",
  [S_SUPERSET] = "Then %s",
  [S_REPS] = "reps",
  [S_SECONDS] = "seconds",
  [S_ADDED] = "+%s",
  [S_LAST_TIME] = "Last: %s",
  [S_LOG_ON_PHONE] = "Log this one on your phone",
  [S_SELECT_TO_PASS] = "Select passes it",
  [S_ALL_DONE] = "All sets done",
  [S_ALL_DONE_HINT] = "Select to finish",
  [S_HOLD] = "Hold",
  [S_STOP] = "Select stops",
  [S_SKIP_SET] = "Skip set",
  [S_FULL] = "Watch is full. Open the Pebble app on your phone to sync.",
  [S_COULDNT_SAVE] = "Couldn't save. Try again.",
  [S_SKIPS_FULL] = "Too many skipped",
  [S_UPDATED] = "Updated from your phone",
  [S_WAITING_SETS] = "%d sets waiting to sync",
  [S_WAITING_ONE] = "1 set waiting to sync",
  [S_WAITING] = "Waiting to sync",
  [S_SENT] = "Sent, waiting for your phone",
  [S_ALL_SYNCED] = "All synced",
  [S_SKIPPED_ONE] = "1 item couldn't be read, skipped",
  [S_SKIPPED] = "%d items couldn't be read, skipped",
  [S_BPM] = "%d bpm",
  [S_REST] = "Rest",
  [S_UP_NEXT] = "Up next",
  [S_REST_PAUSED] = "Paused on your phone",
  [S_NO_ALARM] = "No alarm outside the app",
  [S_FINISH] = "Finish",
  [S_DISCARD] = "Discard",
  [S_FINISH_Q] = "Finish and save?",
  [S_FINISH_KEYS] = "Select: finish   Down: back",
  [S_DISCARD_Q] = "Discard this workout?",
  [S_DISCARD_KEYS] = "Select discards, Back keeps it.",
  [S_SETS_DONE] = "%d sets done",
  [S_ONE_SET_DONE] = "1 set done",
  [S_NOT_ON_WATCH] = "Not on the watch: %d exercises, %d sets. Log them on your phone.",
  [S_SAVED] = "Saved",
  [S_ENDED_ON_PHONE] = "Ended on your phone",
  [S_TIME] = "Time",
  [S_SETS] = "Sets",
  [S_VOLUME] = "Volume",
  [S_HEART] = "Heart rate",
  [S_PRS] = "PRs",
  [S_HR_AVG_MAX] = "%d / %d",
};

const char *fmt_str(StrId id) { return id < S_COUNT && STR[id] ? STR[id] : ""; }

void fmt_waiting(char *buf, size_t n) {
  App *a = app_get();
  if (a->ss.skipped_n) {  // told once, in place of the waiting line (Task 10c)
    if (a->ss.skipped_n == 1) snprintf(buf, n, "%s", fmt_str(S_SKIPPED_ONE));
    else snprintf(buf, n, fmt_str(S_SKIPPED), (int)a->ss.skipped_n);
    a->skip_drawn = a->ss.skipped_n;
    a->skip_drawn_gen = a->ss.skip_gen;
    return;
  }
  if (a->unsent_sets == 1) snprintf(buf, n, "%s", fmt_str(S_WAITING_ONE));
  else if (a->unsent_sets > 1) snprintf(buf, n, fmt_str(S_WAITING_SETS), a->unsent_sets);
  else if (a->unsent_other > 0) snprintf(buf, n, "%s", fmt_str(S_WAITING));
  else if (a->accepted > 0) snprintf(buf, n, "%s", fmt_str(S_SENT));
  else snprintf(buf, n, "%s", fmt_str(S_ALL_SYNCED));
}

void fmt_clock(char *buf, size_t n, int sec) {
  if (sec < 0) sec = 0;
  snprintf(buf, n, "%d:%02d", sec / 60, sec % 60);
}

void fmt_duration(char *buf, size_t n, uint32_t sec) {
  if (sec >= 3600) snprintf(buf, n, "%d:%02d:%02d", (int)(sec / 3600), (int)(sec / 60 % 60), (int)(sec % 60));
  else fmt_clock(buf, n, (int)sec);
}

void fmt_volume(char *buf, size_t n, int64_t hundredths, int unit) {
  int64_t v = hundredths < 0 ? 0 : (hundredths + 50) / 100;  // whole units
  if (v > 4000000000) v = 4000000000;
  char digits[24], grouped[32];
  // PEBBLE: the SDK's printf has no %lld; whole units fit an unsigned long
  int k = snprintf(digits, sizeof digits, "%lu", (unsigned long)v), j = 0;
  for (int i = 0; i < k && j < (int)sizeof grouped - 2; i++) {
    if (i && (k - i) % 3 == 0) grouped[j++] = ',';
    grouped[j++] = digits[i];
  }
  grouped[j] = 0;
  snprintf(buf, n, "%s %s", grouped, unit == UNIT_LB ? "lb" : "kg");
}

void fmt_set_line(char *buf, size_t n, const SetView *v) {
  const char *side = v->side == SIDE_L ? fmt_str(S_LEFT) : v->side == SIDE_R ? fmt_str(S_RIGHT) : "";
  if (!v->set_no) snprintf(buf, n, "%s%s%s", fmt_str(S_WARMUP), side[0] ? "  " : "", side);
  else {
    int k = snprintf(buf, n, fmt_str(S_SET_OF), v->set_no, v->set_of);
    if (side[0] && k > 0 && (size_t)k < n) snprintf(buf + k, n - (size_t)k, "  %s", side);
  }
}

// fmt.h: every user-facing string in one table (English only in v1; the table is where a later
// translation goes in, as wear-strings.mjs feeds the Zepp app), and the small formatters the screens
// share.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "screen.h"

typedef enum {
  S_CONTINUE,        // "Continue workout"
  S_USE_PHONE,       // "Use your phone for this workout"
  S_TODAY,
  S_PICKED,
  S_START,
  S_START_ON_PHONE,  // "Start this one on your phone"
  S_START_A_ROUTINE, // "Start a routine on your phone"
  S_SYNCING,
  S_OTHER_ROUTINES,
  S_MORE_ON_PHONE,   // "+%d more on your phone"
  S_PHONE_ONLY,
  S_WEEK_STREAK,     // "%d week streak"
  S_ASKING,
  S_PICK_CHANGED,
  S_PICK_FAILED,
  S_BACK_TO_CANCEL,
  S_SET_OF,          // "Set %d of %d"
  S_WARMUP,
  S_LEFT,
  S_RIGHT,
  S_SUPERSET,        // "Then %s" (the partner)
  S_REPS,
  S_SECONDS,
  S_ADDED,           // "+%s" a bodyweight exercise's added weight unit: "+kg"
  S_LAST_TIME,       // "Last: %s"
  S_LOG_ON_PHONE,
  S_SELECT_TO_PASS,
  S_ALL_DONE,
  S_ALL_DONE_HINT,
  S_HOLD,
  S_STOP,
  S_SKIP_SET,
  S_FULL,
  S_COULDNT_SAVE,
  S_SKIPS_FULL,
  S_UPDATED,
  S_WAITING_SETS,    // "%d sets waiting to sync"
  S_WAITING_ONE,     // "1 set waiting to sync"
  S_WAITING,         // "Waiting to sync"
  S_SENT,            // "Sent, waiting for your phone"
  S_ALL_SYNCED,
  S_PROMPT_SETS,     // "%d sets were logged under an earlier pairing. Send them to this account?"
  S_PROMPT_ONE,
  S_PROMPT_OTHER,    // a workout started, no sets
  S_PROMPT_KEYS,     // "Select: send\nHold Down: delete"
  S_PROMPT_SURE,     // "Delete them for good? Hold Down again."
  S_REST,            // "Rest"
  S_UP_NEXT,         // "Up next"
  S_REST_PAUSED,     // "Paused on your phone"
  S_NO_ALARM,        // "No alarm outside the app"
  S_FINISH,          // the menu's "Finish"
  S_DISCARD,         // the menu's "Discard"
  S_FINISH_Q,        // "Finish and save?"
  S_FINISH_KEYS,     // "Select: finish  Down: back"
  S_DISCARD_Q,       // "Discard this workout?"
  S_DISCARD_KEYS,    // "Select discards, Back keeps it."
  S_SETS_DONE,       // "%d sets done"
  S_ONE_SET_DONE,    // "1 set done"
  S_NOT_ON_WATCH,    // "Not on the watch: %d exercises, %d sets. Log them on your phone."
  S_SAVED,           // the summary's title after a Finish here: "Saved"
  S_ENDED_ON_PHONE,  // "Ended on your phone"
  S_TIME,
  S_SETS,
  S_VOLUME,
  S_HEART,           // "Heart rate"
  S_PRS,             // "PRs"
  S_HR_AVG_MAX,      // "%d / %d"
  S_COUNT
} StrId;

const char *fmt_str(StrId id);
void fmt_waiting(char *buf, size_t n);                    // the top line: what waits to sync
void fmt_clock(char *buf, size_t n, int sec);             // "0:45", "12:05"
void fmt_duration(char *buf, size_t n, uint32_t sec);     // "45:12", "1:05:00"
void fmt_volume(char *buf, size_t n, int64_t hundredths, int unit);  // "12,345 kg"
void fmt_set_line(char *buf, size_t n, const SetView *v); // "Set 2 of 4  L", "Warm-up", ...

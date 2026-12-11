// app.h: what the app holds in memory, and the few things the screens and the link may do to it.
#pragma once
#include <pebble.h>
#include "core.h"

// A workout's summary to show once: finished on the watch (`here`), or ended on the phone. Only for
// the pairing it was ended under (Task 10).
typedef struct {
  bool on, here;
  uint32_t pair, wid;
  CoreSummary sum;
} AppEnded;

typedef struct {
  CorePlan *plan;      // plan->workout is the live workout: the phone's, with the outbox re-applied
  CoreSession ss;
  CoreOutboxHeader h;
  CoreLink link;       // the exchange under way, if link.active
  int live;            // LIVE_*
  bool unconfirmed;    // the last confirm could not write: done again before the next exchange
  bool again;          // a sync was asked for while one ran
  bool picked;         // plan->template_ came from a pick: its bytes wait in the own-template slot
  int pick;            // PICK_*: a routine asked of the phone, and how that went
  char pick_rids[CORE_RIDS_LEN];
  int js;              // the phone half's last status (LINK_*), or -1 before it said anything
  uint32_t js_pair;    // the pairing it named
  int transition;      // what became of the live workout at the last plan (core_plan_transition)
  CoreSummary ended;   // the live workout as it was just before a plan ended it
  AppEnded shown;      // the summary to show once (Task 10): finished here, or ended on the phone
  int unsent_sets, unsent_other, accepted;  // for the waiting line, counted at each change
  char note[48];       // the last thing worth telling ("3 settled", "No answer from your phone")
} App;

enum {
  PICK_IDLE = 0,
  PICK_WAITING,   // asked while a sync was on its way: goes as soon as that one is over
  PICK_ASKING,    // "Asking your phone..."
  PICK_READY,     // its template is shown, ready to start
  PICK_CHANGED,   // "That routine changed on your phone"
  PICK_FAILED,    // "Needs your phone" (no phone, no answer, or it could not be taken)
};

App *app_get(void);
enum { APP_OK = 0, APP_NO_MEMORY = 1, APP_NO_STORAGE = 2 };
int app_init(void);     // APP_*: anything but APP_OK, and the app can't run this time
void app_deinit(void);
bool app_has_plan(void);
bool app_needs_pairing(void);  // "Pair me": not paired, and nothing from a phone yet

// A new event: appended (OB_OK, OB_FULL, OB_FAIL), then applied to the live workout and the session
// saved, then a sync. Nothing changes unless it returns OB_OK.
int app_record(CoreEvent *ev);
int app_record_quiet(CoreEvent *ev);  // app_record without the sync and screen change after
bool app_start(void);              // the plan's template as a new workout started on the watch
// Finish (EV_FINISH) or Discard (EV_DISCARD) the live workout: OB_OK, OB_FULL, OB_FAIL; refused, nothing
// changes. Its rest and alarm retired, a Finish's summary put up, then a sync (Task 10).
int app_end(int type);
void app_sync(void);               // an exchange now, or right after the one under way
void app_pick(const char *rids);   // ask the phone for that routine as the template (PICK_*)
void app_pick_cancel(void);        // Back on "Asking your phone...": a late answer changes nothing
void app_pick_seen(void);  // its outcome was shown: back to none, nothing redrawn
bool app_save_session(void);       // the session as it is now (selection, skips, passes)
uint32_t app_now(uint16_t *ms);    // the watch's clock: seconds, and the milliseconds
void app_resolve_prompt(bool send);  // for the pairing the phone has now
// The pairing question's destination: the pairing the phone has now (0: none, or no question).
uint32_t app_prompt_dest(void);
// The answer, given for destination `dest` (as shown): false and nothing done when that is not the
// destination now, or the save failed (review T8 R8).
bool app_resolve_prompt_for(uint32_t dest, bool send);

// From link.c: a message of JS's (BATCH 0 with LINK is a status nobody asked for); the exchange's
// own messages could not be sent.
void app_on_message(const CoreMsg *m);
void app_on_send_failed(uint32_t batch);

void app_on_plan(void);
void app_on_ack(const char *csv);
void app_on_pair(uint32_t pair);
void app_changed(void);  // the screens redraw

// --- Rest (Task 9). The session holds it (core.h "Rest"); the app keeps its timer and its alarm.
uint64_t app_now_ms(void);   // the watch's clock in ms
// A rest change made in the session (`was`: the session before it): saved and armed. Not saved: put
// back (false), or for a set just logged (`keep`) kept with the app open only.
bool app_rest_commit(const CoreSession *was, bool keep);
bool app_rest_expired(int32_t cookie, bool buzz);  // the end, once (core_rest_expire), with its buzz
void app_rest_follow(void);  // the phone's rest in the plan now, then the alarm put right
bool app_rest_no_alarm(void);
bool app_rest_take_woke(void);  // a rest's wakeup ended it (once): the app opens on the next set  // "No alarm outside the app": refused, or the rest is not in storage


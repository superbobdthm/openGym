// app.h: what the app holds in memory, and the few things the screens and the link may do to it.
#pragma once
#include <pebble.h>
#include "core.h"

typedef struct {
  CorePlan *plan;      // plan->workout is the live workout: the phone's, with the outbox re-applied
  CoreSession ss;
  CoreOutboxHeader h;
  CoreLink link;       // the exchange under way, if link.active
  int live;            // LIVE_*
  bool unconfirmed;    // the last confirm could not write: done again before the next exchange
  bool again;          // a sync was asked for while one ran
  bool picked;         // plan->template_ came from a pick: its bytes wait in the own-template slot
  bool paused;         // test menu only: no exchange begins (sets queue up, as with the phone away)
  int js;              // the phone half's last status (LINK_*), or -1 before it said anything
  uint32_t js_pair;    // the pairing it named
  int transition;      // what became of the live workout at the last plan (core_plan_transition)
  CoreSummary ended;   // the live workout as it was just before a plan ended it
  int unsent_sets, unsent_other, accepted;  // for the waiting line, counted at each change
  char note[48];       // the last thing worth telling ("3 settled", "No answer from your phone")
} App;

App *app_get(void);
enum { APP_OK = 0, APP_NO_MEMORY = 1, APP_NO_STORAGE = 2 };
int app_init(void);     // APP_*: anything but APP_OK, and the app can't run this time
void app_deinit(void);
bool app_has_plan(void);
bool app_needs_pairing(void);  // "Pair me": not paired, and nothing from a phone yet

// A new event: appended (OB_OK, OB_FULL, OB_FAIL), then applied to the live workout and the session
// saved, then a sync. Nothing changes unless it returns OB_OK.
int app_record(CoreEvent *ev);
bool app_start(void);              // the plan's template as a new workout started on the watch
void app_sync(void);               // an exchange now, or right after the one under way
void app_pick(const char *rids);   // ask the phone for that routine as the template
void app_resolve_prompt(bool send);

// From link.c: a message of JS's (BATCH 0 with LINK is a status nobody asked for); the exchange's
// own messages could not be sent.
void app_on_message(const CoreMsg *m);
void app_on_send_failed(uint32_t batch);

void app_on_plan(void);
void app_on_ack(const char *csv);
void app_on_pair(uint32_t pair);
void app_changed(void);  // the screens redraw

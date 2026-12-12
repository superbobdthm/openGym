// screen.h: what the screens show and what their buttons do, apart from drawing. The ui_*.c files
// draw what these say and call them on a button; the host tests (test/app_test.c) drive them the
// same way.
//
// Nothing here points into the live workout across calls: a sync every 15 s rebuilds it in place.
// The set being done is found again at every call from the session's selected row (by row identity),
// and the numbers being edited are kept only while it is the same workout, row and side.
#pragma once
#include "app.h"

// --- Start

enum {
  START_CONTINUE = 1,  // a workout runs: Select goes to it
  START_USE_PHONE,     // it runs but is phone-only: nothing on the watch
  START_ROUTINE,       // today's (or the picked) routine: Select starts it
  START_ON_PHONE,      // that routine is phone-only
  START_NONE,          // no routine at all: "Start a routine on your phone"
  START_SYNCING,       // a plan is stored but not shown yet (or a new pairing waits for its plan)
};
int screen_start_kind(void);
// Select on the main line: true when the Set screen should come up (a workout runs now).
bool screen_start_select(void);
// The other routines, grouped by folder in the order folders first come: how many, and the i-th as
// an index into plan->others. "+N more on your phone" is plan->more_others.
int screen_others_count(void);
int screen_other_at(int i);
void screen_pick(int i);
// What Start shows, as one number: kind, the main row's workout or routine, the others in order.
// A press counts only when it matches the one drawn (review T8 R2).
uint32_t screen_start_sig(void);  // ask the phone for the i-th (as screen_other_at counts)

// --- Set

enum { BOX_W = 1, BOX_R = 2, BOX_S = 4 };  // the same bits as HAS_W, HAS_R, HAS_SEC
enum {
  SET_NONE = 0,   // no workout runs (go back to Start)
  SET_ROW,        // a set to do
  SET_PHONE,      // cardio or phone-only exercise: "Log this one on your phone"
  SET_ALL_DONE,   // every set done, skipped or passed
  SET_PHONE_WK,   // the whole workout is phone-only
};
typedef struct {
  int kind;            // SET_*
  int ei, si, side;    // the row now (valid until the next call)
  uint8_t has;         // the boxes: BOX_* (a hold: BOX_S only)
  int32_t w;           // hundredths of the exercise's own unit
  int r, sec;
  int focus;           // the outlined box
  int set_no, set_of;  // "Set 2 of 4" (work sets only; 0 for a warm-up)
  int partner;         // the superset member next in turn, or -1
} SetView;
// The set to do now, with the numbers as edited. Moves the session's selection to it when the one
// selected is done or gone.
// The view to draw, made again from the workout now. Call it only to draw: it records what was shown,
// and Select, Skip and Hold act on that (a sync between drawing and the press makes them SCREEN_MOVED).
const SetView *screen_set(void);
// The view as last drawn, not made again: what a button handler reads (kind, has, focus).
const SetView *screen_set_last(void);
void screen_set_open(void);   // Set opened: bound to the workout running now (review T8 R2)
bool screen_set_bound(void);  // that workout still runs: else Set closes
void screen_reset(void);      // forgets the drawn view, draft and binding (tests)
int screen_set_turn(int steps);  // Up (+1) / Down (-1) on the outlined box; 0, or SCREEN_MOVED/GONE
int screen_set_switch(void);      // long Select: the other box; 0, or SCREEN_MOVED/GONE
// Select: logs the set as shown (OB_OK, OB_FULL, OB_FAIL), or passes a phone-only exercise (OB_OK).
// SCREEN_MOVED when the set shown is no longer the one to do (a sync changed it): nothing is logged
// and the screen shows the set now. SCREEN_GONE when its workout no longer runs.
enum { SCREEN_MOVED = 100, SCREEN_GONE = 101 };
int screen_set_select(void);
int screen_set_skip(void);         // long Up menu: Skip set
// A hold: started on Select, stopped with the seconds held. The same checks as Select.
void screen_hold_drop(void);       // Back on Hold: nothing logged
bool screen_hold_begin(void);      // false when the set shown is not a hold to do now
int screen_hold_stop(uint32_t sec);  // OB_FULL/OB_FAIL: the hold stays, Stop again with the same seconds

// --- Rest (Task 9). Draw-only screen_rest() records the rest shown; the buttons act on it and only
// while it is still the rest now (else SCREEN_MOVED, and the screen redraws).
enum { REST_HIDE = 0, REST_RUN, REST_PAUSED_VIEW };
typedef struct {
  int kind;       // REST_*
  int left;       // seconds left (paused: as the phone paused it)
  int total;      // for the bar
  bool no_alarm;  // "No alarm outside the app"
  SetView next;   // up next (SET_ROW, SET_PHONE; else nothing)
} RestView;
bool screen_rest_up(void);  // a rest to show now: running and not over, or paused on the phone
// Set should open over Start: a continuing workout with a rest up at launch (`launch`), or a rest
// its wakeup just ended (once); never while the pairing question is open (review T9 R3, R5).
bool screen_open_on_set(bool launch);
const RestView *screen_rest(void);
int screen_rest_add(int delta_s);  // Up +15, Down -15 (a skip at 15 s or less): OB_OK, OB_FAIL, SCREEN_MOVED
int screen_rest_skip(void);         // Select

// --- Finish, Discard, the summary (Task 10). Finish and the Discard confirm are bound to the workout
// they opened for, and their Select acts only on the state last drawn (else SCREEN_MOVED: redraw;
// SCREEN_GONE: that workout no longer runs). Refused while the pairing question is open.
enum { FIN_GONE = 0, FIN_SHOW };
typedef struct {
  int kind;         // FIN_*
  CoreSummary sum;  // name, sets done, what the watch could not show
} FinishView;
bool screen_finish_take(void);   // Finish should open now (the last set logged, Select on All sets done): once
bool screen_menu_finish(void);   // the menu's Finish: Finish opens for the workout now (false: refused)
bool screen_menu_discard(void);  // the menu's Discard: its confirm opens for the workout now (false: refused)
const FinishView *screen_finish(void);   // draw-only
const FinishView *screen_discard(void);  // draw-only
int screen_finish_select(void);  // OB_OK (the summary is up), OB_FULL, OB_FAIL, SCREEN_MOVED, SCREEN_GONE
int screen_discard_select(void); // the same, Start after OB_OK
const AppEnded *screen_summary(void);  // the summary to show now, or NULL
void screen_summary_close(void);

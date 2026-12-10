// Host tests for core.c. Run by scripts/test-c.sh; the exit code is the number of failed checks.
#include <stdio.h>
#include <string.h>

#include "core.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define TEST(name) static void name(void)
#define RUN(name) do { int before = failures; name(); printf("%s %s\n", failures == before ? "ok  " : "FAIL", #name); } while (0)

static CoreWorkout W;
static CoreSession S;

// A workout of n entries, each with `sets` open sets, no supersets, no sids.
static void make(int n, int sets) {
  memset(&W, 0, sizeof W);
  memset(&S, 0, sizeof S);
  W.n_entries = (uint8_t)n;
  for (int i = 0; i < n; i++) {
    CoreEntry *e = &W.entries[i];
    snprintf(e->ex_id, sizeof e->ex_id, "ex%d", i);
    e->mode = MODE_REPS;
    e->n_sets = (uint8_t)sets;
  }
}

static void done(int ei, int si) { W.entries[ei].sets[si].flags |= SET_DONE; }

TEST(set_index_first_open) {
  make(1, 3);
  CHECK(core_set_index(&W, &S, 0, -1) == 0);
  done(0, 0);
  CHECK(core_set_index(&W, &S, 0, -1) == 1);
  CHECK(core_set_index(&W, &S, 0, 2) == 2);   // a picked open set wins
  CHECK(core_set_index(&W, &S, 0, 0) == 1);   // a picked done set does not
  done(0, 1); done(0, 2);
  CHECK(core_set_index(&W, &S, 0, -1) == -1);
  CHECK(core_set_index(&W, &S, 5, -1) == -1); // no such entry
}

TEST(set_index_skips_skipped) {
  make(1, 3);
  CHECK(core_skip(&S, core_row_key(&W, 0, 0)));
  CHECK(core_set_index(&W, &S, 0, -1) == 1);
  CHECK(core_is_skipped(&S, core_row_key(&W, 0, 0)));
  CHECK(!core_is_skipped(&S, core_row_key(&W, 0, 1)));
}

TEST(skip_follows_sid_after_reorder) {
  make(1, 3);
  strcpy(W.entries[0].sets[0].sid, "s0");
  strcpy(W.entries[0].sets[1].sid, "s1");
  strcpy(W.entries[0].sets[2].sid, "s2");
  CHECK(core_skip(&S, core_row_key(&W, 0, 1)));
  // the phone moves row s1 to the end
  CoreSet moved = W.entries[0].sets[1];
  W.entries[0].sets[1] = W.entries[0].sets[2];
  W.entries[0].sets[2] = moved;
  CHECK(core_is_skipped(&S, core_row_key(&W, 0, 2)));
  CHECK(!core_is_skipped(&S, core_row_key(&W, 0, 1)));
  // without a sid the key is the exercise and position, so another exercise's row differs
  CHECK(core_row_key(&W, 0, 0) == core_fnv("s0"));
  W.entries[0].sets[0].sid[0] = 0;
  CHECK(core_row_key(&W, 0, 0) == core_fnv("ex0#0#0"));
}

TEST(next_same_exercise_then_rest) {
  make(2, 2);
  bool rest = false;
  done(0, 0);
  CHECK(core_next(&W, &S, 0, 0, &rest) == 0);
  CHECK(rest);
  done(0, 1);
  rest = false;
  CHECK(core_next(&W, &S, 0, 1, &rest) == 1);
  CHECK(rest);
}

TEST(next_per_side_no_rest) {
  make(1, 2);
  CoreSet *s = &W.entries[0].sets[0];
  s->flags = SET_SIDES | SET_L_DONE;
  CHECK(core_side_up(s) == SIDE_R);
  bool rest = true;
  CHECK(core_next(&W, &S, 0, 0, &rest) == 0);
  CHECK(!rest);
  s->flags = SET_SIDES;
  CHECK(core_side_up(s) == SIDE_L);
  s->flags = SET_SIDES | SET_L_DONE | SET_R_DONE | SET_DONE;
  CHECK(core_side_up(s) == SIDE_NONE);
  rest = false;
  CHECK(core_next(&W, &S, 0, 0, &rest) == 0);  // the row is done: on to set 2, after a rest
  CHECK(rest);
  W.entries[0].sets[1].flags = 0;
  CHECK(core_side_up(&W.entries[0].sets[1]) == SIDE_NONE);  // not a per-side row
}

TEST(next_superset_turn) {
  make(3, 2);
  W.entries[0].group = 1;
  W.entries[1].group = 1;
  bool rest = true;
  done(0, 0);
  CHECK(core_next(&W, &S, 0, 0, &rest) == 1);
  CHECK(!rest);
  done(1, 0);
  CHECK(core_next(&W, &S, 1, 0, &rest) == 0);
  CHECK(rest);
  done(0, 1); done(1, 1);
  rest = false;
  CHECK(core_next(&W, &S, 1, 1, &rest) == 2);  // the superset is done: on to the next exercise
  CHECK(rest);
}

TEST(next_after_last_is_finish) {
  make(2, 1);
  done(0, 0); done(1, 0);
  bool rest = false;
  CHECK(core_next(&W, &S, 1, 0, &rest) == 2);
  CHECK(rest);
  CHECK(core_next(&W, &S, 0, 0, &rest) == 2);
}

TEST(next_tail_superset_wraps_to_earlier) {
  make(3, 1);
  W.entries[1].group = 1;
  W.entries[2].group = 1;
  done(1, 0); done(2, 0);
  bool rest = false;
  CHECK(core_next(&W, &S, 2, 0, &rest) == 0);  // the superset is done: back to the open exercise before it
  CHECK(rest);
}

TEST(next_separated_equal_groups_are_separate) {
  make(4, 1);
  W.entries[0].group = 1;
  W.entries[1].group = 2;
  W.entries[2].group = 1;
  W.entries[3].group = 1;
  done(2, 0);
  bool rest = true;
  CHECK(core_next(&W, &S, 2, 0, &rest) == 3);  // its run is entries 2 and 3, not entry 0
  CHECK(!rest);
  done(0, 0);
  CHECK(core_next(&W, &S, 0, 0, &rest) == 1);  // entry 0 alone: no partner, a rest, then entry 1
  CHECK(rest);
}

TEST(out_of_range_rows) {
  make(1, 2);
  bool rest = false;
  CHECK(core_set_index(&W, &S, 0, 7) == 0);    // a picked row that does not exist
  CHECK(core_set_index(&W, &S, 0, -3) == 0);
  CHECK(core_next(&W, &S, 0, 9, &rest) == 0);  // an si past the rows: no side shortcut, normal order
  CHECK(rest);
  CHECK(core_side_up(NULL) == SIDE_NONE);
}

TEST(picked_skipped_row_wins) {
  make(1, 2);
  CHECK(core_skip(&S, core_row_key(&W, 0, 0)));
  CHECK(core_set_index(&W, &S, 0, 0) == 0);   // the owner chose it on the list
  CHECK(core_set_index(&W, &S, 0, -1) == 1);
}

TEST(next_passed_side_row_moves_on) {
  make(2, 1);
  W.entries[0].flags = EX_PHONE_ONLY;
  W.entries[0].sets[0].flags = SET_SIDES | SET_L_DONE;
  CHECK(core_pass_entry(&S, &W, 0));
  bool rest = false;
  CHECK(core_next(&W, &S, 0, 0, &rest) == 1);  // not back to the passed exercise for its right side
  CHECK(rest);
}

TEST(pass_follows_exercise_after_reorder) {
  make(3, 1);
  strcpy(W.entries[1].ex_id, "run");
  W.entries[1].mode = MODE_CARDIO;
  CHECK(core_pass_entry(&S, &W, 1));
  // the phone moves the run to the end: [ex0, ex2, run]
  CoreEntry moved = W.entries[1];
  W.entries[1] = W.entries[2];
  W.entries[2] = moved;
  CHECK(core_is_passed(&S, &W, 2));
  CHECK(!core_is_passed(&S, &W, 1));
  CHECK(core_set_index(&W, &S, 1, -1) == 0);
  CHECK(core_set_index(&W, &S, 2, -1) == -1);
  // the same exercise twice: each time is its own (the passed one is the first "run")
  strcpy(W.entries[0].ex_id, "run");
  CHECK(core_is_passed(&S, &W, 0));
  CHECK(!core_is_passed(&S, &W, 2));
}

TEST(fnv_known_values) {
  CHECK(core_fnv("a") == 0xe40c292cu);        // FNV-1a 32-bit reference values
  CHECK(core_fnv("foobar") == 0xbf9cf968u);
  CHECK(core_fnv("sdjP1DM") == 1);            // its real hash is 0, which is kept for "none"
}

TEST(next_wraps_to_earlier_open) {
  make(3, 1);
  done(1, 0); done(2, 0);
  bool rest = false;
  CHECK(core_next(&W, &S, 2, 0, &rest) == 0);
  CHECK(rest);
}

TEST(cardio_entry_is_visited) {
  make(3, 1);
  W.entries[1].mode = MODE_CARDIO;
  done(0, 0);
  bool rest = false;
  CHECK(core_next(&W, &S, 0, 0, &rest) == 1);
  CHECK(core_pass_entry(&S, &W, 1));
  CHECK(core_is_passed(&S, &W, 1));
  CHECK(!core_is_passed(&S, &W, 0));
  CHECK(core_set_index(&W, &S, 1, -1) == -1);
  CHECK(core_next(&W, &S, 0, 0, &rest) == 2);
  done(2, 0);
  CHECK(core_next(&W, &S, 2, 0, &rest) == 3);  // never back to the passed one
}

TEST(skip_refused_when_full) {
  make(1, 1);
  for (uint32_t k = 1; k <= CORE_MAX_SKIPS; k++) CHECK(core_skip(&S, k));
  CHECK(core_skip(&S, 5));             // already skipped: fine
  CHECK(!core_skip(&S, 1000));         // no room
  CHECK(!core_is_skipped(&S, 1000));
  CHECK(S.n_skips == CORE_MAX_SKIPS);
}

// --- Task 2: sets, events, summary, heart rate ----------------------------------------------

TEST(tick_plain) {
  make(1, 2);
  W.entries[0].sets[0].w = 5000;
  W.entries[0].sets[0].r = 5;
  W.entries[0].sets[0].has = HAS_W | HAS_R;
  core_tick(&W, 0, 0, SIDE_NONE, 6000, 8, 0, HAS_W | HAS_R, 1000);
  CoreSet *s = &W.entries[0].sets[0];
  CHECK(s->flags & SET_DONE);
  CHECK(s->w == 6000 && s->r == 8);
  CHECK(s->sec == 0);
  CHECK(!(W.entries[0].sets[1].flags & SET_DONE));
  core_tick(&W, 0, 1, SIDE_L, 7000, 3, 0, HAS_W | HAS_R, 1000);  // a side on a plain row: the row
  CHECK(W.entries[0].sets[1].flags & SET_DONE);
  CHECK(!(W.entries[0].sets[1].flags & SET_L_DONE));
}

TEST(tick_per_side_both) {
  make(1, 1);
  CoreSet *s = &W.entries[0].sets[0];
  s->flags = SET_SIDES;
  core_tick(&W, 0, 0, SIDE_L, 2000, 10, 0, HAS_W | HAS_R, 1000);
  CHECK(s->flags & SET_L_DONE);
  CHECK(!(s->flags & SET_DONE));
  CHECK(s->wl == 2000 && s->rl == 10);
  CHECK(s->w == 2000 && s->r == 10);
  core_tick(&W, 0, 0, SIDE_R, 2200, 8, 0, HAS_W | HAS_R, 2000);
  CHECK(s->flags & SET_R_DONE);
  CHECK(s->flags & SET_DONE);
  CHECK(s->wr == 2200 && s->rr == 8);
  CHECK(s->r == 18);    // reps add up
  CHECK(s->w == 2200);  // the heavier side
}

TEST(tick_keeps_zero_weight) {
  make(1, 2);
  W.entries[0].sets[0].w = 4000;
  W.entries[0].sets[0].has = HAS_W | HAS_R;
  core_tick(&W, 0, 0, SIDE_NONE, 0, 10, 0, HAS_W | HAS_R, 1000);
  CHECK(W.entries[0].sets[0].w == 0);
  CHECK(W.entries[0].sets[0].has & HAS_W);
  W.entries[0].sets[1].w = 4000;
  core_tick(&W, 0, 1, SIDE_NONE, 0, 10, 0, HAS_R, 1000);  // weight not shown: the row's stays
  CHECK(W.entries[0].sets[1].w == 4000);
  CHECK(W.entries[0].sets[1].r == 10);
}

TEST(tick_sets_row_at) {
  make(1, 2);
  W.entries[0].sets[0].at = 5000;
  core_tick(&W, 0, 0, SIDE_NONE, 100, 1, 0, HAS_W | HAS_R, 7000);
  CHECK(W.entries[0].sets[0].at == 7000);
  CoreSet *s = &W.entries[0].sets[1];
  s->flags = SET_SIDES;
  s->at = 9000;
  core_tick(&W, 0, 1, SIDE_L, 100, 1, 0, HAS_W | HAS_R, 8000);  // a side keeps the row's newer stamp
  CHECK(s->at == 9000);
  core_tick(&W, 0, 1, SIDE_R, 100, 1, 0, HAS_W | HAS_R, 9500);
  CHECK(s->at == 9500);
}

TEST(set_event_copies_identity) {
  make(2, 2);
  strcpy(W.id, "w-123");
  strcpy(W.entries[1].sets[1].sid, "abc");
  W.entries[1].sets[1].flags = SET_SIDES;
  CoreEvent ev;
  memset(&ev, 0x55, sizeof ev);
  core_make_set_event(&ev, &W, 1, 1, SIDE_R, 6250, 8, 0, HAS_W | HAS_R, 1700000000u, 250, 131, 141);
  CHECK(ev.type == EV_SET_DONE);
  CHECK(strcmp(ev.wid, "w-123") == 0);
  CHECK(strcmp(ev.ex_id, "ex1") == 0);
  CHECK(strcmp(ev.sid, "abc") == 0);
  CHECK(ev.ei == 1 && ev.si == 1 && ev.side == SIDE_R);
  CHECK(ev.w == 6250 && ev.r == 8 && ev.sec == 0);
  CHECK(ev.has == (HAS_W | HAS_R | HAS_HR));
  CHECK(ev.hr_avg == 131 && ev.hr_max == 141);
  CHECK(ev.at == 1700000000u && ev.ms == 250);
  CHECK(ev.id[0] == 0 && ev.rids[0] == 0 && ev.confirmed == 0);
  core_make_set_event(&ev, &W, 0, 0, SIDE_L, 6250, 8, 0, HAS_W | HAS_R, 1, 0, 0, 0);
  CHECK(ev.side == SIDE_NONE);  // a side on a plain row is the row
  CHECK(ev.has == (HAS_W | HAS_R));
  CHECK(ev.sid[0] == 0);
  core_make_set_event(&ev, &W, 0, 0, SIDE_NONE, 6250, 8, 30, HAS_R, 1, 0, 0, 0);
  CHECK(ev.w == 0 && ev.sec == 0 && ev.r == 8);  // only the values shown travel
}

TEST(set_event_has_follows_screen) {
  make(3, 1);
  W.entries[0].flags = EX_BODYWEIGHT;
  CHECK(core_set_boxes(&W.entries[0], &W.entries[0].sets[0]) == HAS_R);
  W.entries[0].sets[0].has = HAS_W | HAS_R;  // a bodyweight row with added weight
  CHECK(core_set_boxes(&W.entries[0], &W.entries[0].sets[0]) == (HAS_W | HAS_R));
  W.entries[1].mode = MODE_TIME;
  W.entries[1].sets[0].w = 1000;
  W.entries[1].sets[0].has = HAS_W | HAS_SEC;
  CHECK(core_set_boxes(&W.entries[1], &W.entries[1].sets[0]) == HAS_SEC);
  CHECK(core_set_boxes(&W.entries[2], &W.entries[2].sets[0]) == (HAS_W | HAS_R));  // no weight yet: 0 shown
  W.entries[2].mode = MODE_CARDIO;
  CHECK(core_set_boxes(&W.entries[2], &W.entries[2].sets[0]) == 0);
  CoreEvent ev;
  core_make_set_event(&ev, &W, 1, 0, SIDE_NONE, 1000, 0, 45, core_set_boxes(&W.entries[1], &W.entries[1].sets[0]), 1, 0, 0, 0);
  CHECK(ev.has == HAS_SEC && ev.sec == 45 && ev.w == 0);
  W.entries[2].mode = MODE_REPS;
  core_make_set_event(&ev, &W, 2, 0, SIDE_NONE, 0, 5, 0, core_set_boxes(&W.entries[2], &W.entries[2].sets[0]), 1, 0, 0, 0);
  CHECK(ev.has == (HAS_W | HAS_R) && ev.w == 0);
}

TEST(outbox_ids) {
  CoreOutboxHeader h;
  memset(&h, 0, sizeof h);
  strcpy(h.prefix, "ab12cd34");
  CoreEvent ev;
  core_assign_id(&h, &ev);
  CHECK(strcmp(ev.id, "ab12cd34-1") == 0);
  core_assign_id(&h, &ev);
  CHECK(strcmp(ev.id, "ab12cd34-2") == 0);
  for (int i = 0; i < 34; i++) core_assign_id(&h, &ev);
  CHECK(strcmp(ev.id, "ab12cd34-10") == 0);
  CHECK(h.seq == 36);
  h.seq = 0xFFFFFFFEu;
  core_assign_id(&h, &ev);
  CHECK(strcmp(ev.id, "ab12cd34-1z141z3") == 0);  // the longest id fits
}

TEST(start_from_clears_rows) {
  make(2, 2);
  strcpy(W.name, "Pebble test");
  strcpy(W.rids, "r1,r2");
  W.unit = UNIT_LB;
  W.rest_state = REST_RUNNING;
  W.cur = 1;
  W.entries[0].sets[0].flags = SET_DONE | SET_WARMUP;
  W.entries[0].sets[0].w = 6000;
  W.entries[0].sets[0].at = 99;
  strcpy(W.entries[0].sets[0].sid, "x1");
  W.entries[1].sets[1].flags = SET_SIDES | SET_L_DONE | SET_R_DONE | SET_DONE;
  static CoreWorkout D;
  memset(&D, 0x55, sizeof D);
  core_start_from(&D, &W, "watch-ab12cd34-3", 1700000000u);
  CHECK(strcmp(D.id, "watch-ab12cd34-3") == 0);
  CHECK(strcmp(D.name, "Pebble test") == 0);
  CHECK(strcmp(D.rids, "r1,r2") == 0);
  CHECK(D.unit == UNIT_LB);
  CHECK(D.start == 1700000000u);
  CHECK(D.rest_state == REST_NONE && D.cur == 0);
  CHECK(D.n_entries == 2);
  CHECK(D.entries[0].sets[0].flags == SET_WARMUP);  // done gone, warm-up kept
  CHECK(D.entries[0].sets[0].w == 6000);           // the target stays
  CHECK(D.entries[0].sets[0].at == 0);
  CHECK(D.entries[0].sets[0].sid[0] == 0);
  CHECK(D.entries[1].sets[1].flags == SET_SIDES);
}

TEST(step_on_grid_kg_and_lb) {
  CHECK(core_step_weight(6100, 250, UNIT_KG, 1) == 6250);
  CHECK(core_step_weight(6250, 250, UNIT_KG, -1) == 6000);
  CHECK(core_step_weight(0, 250, UNIT_KG, -1) == 0);
  CHECK(core_step_weight(6000, 0, UNIT_KG, 1) == 6250);
  CHECK(core_step_weight(13500, 0, UNIT_LB, 1) == 14000);
  CHECK(core_step_weight(6100, 250, UNIT_KG, -1) == 6000);  // off the grid: onto it first
  CHECK(core_step_weight(6000, 250, UNIT_KG, 0) == 6000);
  CHECK(core_step_weight(1000, 125, UNIT_KG, 4) == 1500);
  CHECK(core_step_reps(5, 1) == 6);
  CHECK(core_step_reps(0, -1) == 0);
  CHECK(core_step_reps(999, 1) == 999);
}

TEST(fmt_weight_cases) {
  char b[16];
  core_fmt_weight(b, sizeof b, 6225); CHECK(strcmp(b, "62.25") == 0);
  core_fmt_weight(b, sizeof b, 6250); CHECK(strcmp(b, "62.5") == 0);
  core_fmt_weight(b, sizeof b, 6000); CHECK(strcmp(b, "60") == 0);
  core_fmt_weight(b, sizeof b, 0);    CHECK(strcmp(b, "0") == 0);
  core_fmt_weight(b, sizeof b, 5);    CHECK(strcmp(b, "0.05") == 0);
  core_fmt_weight(b, sizeof b, 123456); CHECK(strcmp(b, "1234.56") == 0);
}

TEST(summary_mixed_units) {
  make(2, 1);
  W.unit = UNIT_KG;
  W.start = 1000;
  W.entries[0].unit = UNIT_KG;
  W.entries[0].sets[0] = (CoreSet){ .w = 6000, .r = 8, .flags = SET_DONE, .has = HAS_W | HAS_R };
  W.entries[1].unit = UNIT_LB;
  W.entries[1].sets[0] = (CoreSet){ .w = 10000, .r = 10, .flags = SET_DONE, .has = HAS_W | HAS_R };
  CoreSummary m = core_summary(&W, 1000 + 3600, &S);
  CHECK(m.volume == 93359);
  CHECK(m.sets == 2);
  CHECK(m.duration_s == 3600);
  CHECK(m.unit == UNIT_KG);
  W.unit = UNIT_LB;  // the other way: 480 kg is 1058.22 lb
  m = core_summary(&W, 1000, &S);
  CHECK(m.volume == 105822 + 100000);
}

TEST(summary_skips_warmups) {
  make(1, 3);
  W.entries[0].sets[0] = (CoreSet){ .w = 2000, .r = 10, .flags = SET_DONE | SET_WARMUP };
  W.entries[0].sets[1] = (CoreSet){ .w = 6000, .r = 5, .flags = SET_DONE };
  W.entries[0].sets[2] = (CoreSet){ .w = 6000, .r = 5 };  // not done
  CoreSummary m = core_summary(&W, 0, &S);
  CHECK(m.sets == 1);
  CHECK(m.volume == 30000);
  CHECK(m.duration_s == 0);  // no start
  make(2, 1);
  W.entries[0].mode = MODE_TIME;
  W.entries[0].sets[0] = (CoreSet){ .w = 1000, .sec = 60, .flags = SET_DONE };
  W.entries[1].sets[0] = (CoreSet){ .flags = SET_SIDES | SET_L_DONE | SET_R_DONE | SET_DONE,
                                    .wl = 2000, .rl = 10, .wr = 2200, .rr = 8 };
  m = core_summary(&W, 0, &S);
  CHECK(m.sets == 2);
  CHECK(m.volume == 2000 * 10 + 2200 * 8);  // a hold adds no volume; each side its own
}

TEST(summary_counts_cut_sets) {
  make(3, 1);
  strcpy(W.name, "Legs");
  W.more_entries = 2;
  W.entries[0].more_sets = 3;
  W.entries[2].more_sets = 1;
  W.entries[1].flags = EX_PHONE_ONLY;
  S.hr_sum = 261; S.hr_n = 2; S.hr_max = 141;
  CoreSummary m = core_summary(&W, 0, &S);
  CHECK(m.cut_entries == 3);
  CHECK(m.cut_sets == 4);
  CHECK(strcmp(m.name, "Legs") == 0);
  CHECK(m.hr_avg == 131 && m.hr_max == 141);
  m = core_summary(&W, 0, NULL);
  CHECK(m.hr_avg == 0 && m.hr_max == 0);
}

TEST(beats_best_cases) {
  make(1, 1);
  CoreEntry *e = &W.entries[0];
  CoreSet *s = &e->sets[0];
  *s = (CoreSet){ .w = 6250, .r = 5, .flags = SET_DONE };
  CHECK(!core_beats_best(e, 0));  // no best known
  e->flags = EX_HAS_BEST; e->best_w = 6000; e->best_r = 5;
  CHECK(core_beats_best(e, 0));   // heavier
  s->w = 6000; s->r = 6;
  CHECK(core_beats_best(e, 0));   // same weight, more reps
  s->r = 5;
  CHECK(!core_beats_best(e, 0));  // the same
  s->w = 5000; s->r = 20;
  CHECK(!core_beats_best(e, 0));  // lighter, whatever the reps
  e->flags |= EX_ASSISTED;
  CHECK(core_beats_best(e, 0));   // assisted: less help is better
  s->w = 0;
  CHECK(!core_beats_best(e, 0));  // no weight at all is not a lighter weight
  e->flags = EX_HAS_BEST; e->best_w = 0; e->best_r = 0;
  s->w = 0; s->r = 50;
  CHECK(!core_beats_best(e, 0));  // an empty best
  e->mode = MODE_TIME; e->best_sec = 60; s->sec = 61;
  CHECK(core_beats_best(e, 0));
  s->sec = 60;
  CHECK(!core_beats_best(e, 0));
  e->mode = MODE_CARDIO; e->best_w = 100; e->best_r = 1; s->w = 200;
  CHECK(!core_beats_best(e, 0));
  // the summary counts an exercise once, from its done work sets
  make(2, 2);
  W.entries[0].flags = EX_HAS_BEST; W.entries[0].best_w = 6000; W.entries[0].best_r = 5;
  W.entries[0].sets[0] = (CoreSet){ .w = 7000, .r = 5, .flags = SET_DONE };
  W.entries[0].sets[1] = (CoreSet){ .w = 7500, .r = 5, .flags = SET_DONE };
  W.entries[1].flags = EX_HAS_BEST; W.entries[1].best_w = 6000; W.entries[1].best_r = 5;
  W.entries[1].sets[0] = (CoreSet){ .w = 9000, .r = 5, .flags = SET_WARMUP | SET_DONE };
  W.entries[1].sets[1] = (CoreSet){ .w = 9000, .r = 5 };
  CHECK(core_summary(&W, 0, &S).prs == 1);
}

TEST(hr_drops_outliers_and_rounds) {
  CoreHr h;
  memset(&h, 0, sizeof h);
  int avg = -1, max = -1;
  CHECK(!core_hr_result(&h, &avg, &max));
  core_hr_add(&h, 20);
  core_hr_add(&h, 120);
  core_hr_add(&h, 141);
  core_hr_add(&h, 250);
  core_hr_add(&h, 30);
  core_hr_add(&h, 240);
  CHECK(core_hr_result(&h, &avg, &max));
  CHECK(avg == 131 && max == 141);
}

TEST(summary_huge_volume_no_overflow) {
  // 24 exercises × 12 sets × 999 reps × 20,000: far past real use, still exact
  make(24, 12);
  W.unit = UNIT_KG;
  for (int i = 0; i < 24; i++) {
    W.entries[i].unit = UNIT_LB;
    for (int j = 0; j < 12; j++) W.entries[i].sets[j] = (CoreSet){ .w = 2000000, .r = 999, .flags = SET_DONE };
  }
  CHECK(core_summary(&W, 0, &S).volume == 261007935915LL);
  W.unit = UNIT_LB;
  for (int i = 0; i < 24; i++) W.entries[i].unit = UNIT_KG;
  CHECK(core_summary(&W, 0, &S).volume == 1268592767555LL);
}

// --- Task 4: the plan decoder, on the golden bytes plan.js made (test/fixtures/plan-*.bin) ------

static uint8_t BUF[CORE_PLAN_MAX + 16];
static CorePlan P;

static size_t load(const char *name) {
  char path[128];
  snprintf(path, sizeof path, "test/fixtures/%s", name);
  FILE *f = fopen(path, "rb");
  if (!f) { failures++; printf("  FAIL missing %s\n", path); return 0; }
  size_t n = fread(BUF, 1, sizeof BUF, f);
  fclose(f);
  return n;
}

// The checksum again after a test changed a byte, so only the change itself is judged.
static void reseal(size_t len) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i + 4 < len; i++) { h ^= BUF[i]; h *= 16777619u; }
  BUF[len - 4] = (uint8_t)h; BUF[len - 3] = (uint8_t)(h >> 8); BUF[len - 2] = (uint8_t)(h >> 16); BUF[len - 1] = (uint8_t)(h >> 24);
}

#define SET_IS(st, sid_, at_, flags_, has_, w_, r_, sec_) do { \
  CHECK(strcmp((st).sid, sid_) == 0); CHECK((st).at == (at_)); CHECK((st).flags == (flags_)); \
  CHECK((st).has == (has_)); CHECK((st).w == (w_)); CHECK((st).r == (r_)); CHECK((st).sec == (sec_)); } while (0)
#define ENTRY_IS(en, ex_, name_, mode_, flags_, unit_, group_, rest_, step_, n_) do { \
  CHECK(strcmp((en).ex_id, ex_) == 0); CHECK(strcmp((en).name, name_) == 0); CHECK((en).mode == (mode_)); \
  CHECK((en).flags == (flags_)); CHECK((en).unit == (unit_)); CHECK((en).group == (group_)); \
  CHECK((en).rest_s == (rest_)); CHECK((en).step == (step_)); CHECK((en).n_sets == (n_)); } while (0)

TEST(plan_decode_active) {
  size_t n = load("plan-active.bin");
  CHECK(core_plan_decode(BUF, n, NULL));  // a dry run
  CHECK(core_plan_decode(BUF, n, &P));
  CHECK(P.flags == (PLAN_HAS_WORKOUT | PLAN_HAS_TEMPLATE | PLAN_HAS_READY));
  CHECK(P.pair == 7);
  CHECK(P.settings == (OPT_REST_HAPTICS | OPT_SHOW_HR | OPT_SHOW_NEXT | OPT_STREAK));  // "last" off
  CHECK(P.streak_weeks == 3);
  CoreWorkout *w = &P.workout;
  CHECK(strcmp(w->id, "w1") == 0);
  CHECK(strcmp(w->name, "Push day") == 0);
  CHECK(w->rids[0] == 0);
  CHECK(w->unit == UNIT_KG && w->flags == 0);
  CHECK(w->start == 1800000000u);
  CHECK(w->rest_state == REST_RUNNING);
  CHECK(w->phone_rest_end_ms == 1800000150000ull);
  CHECK(w->phone_rest_total_s == 90 && w->phone_rest_left_s == 0);
  CHECK(w->rest_at_ms == 1800000060000ull);
  CHECK(w->cur == 1 && w->rest_s == 90);
  CHECK(w->n_entries == 8 && w->more_entries == 0);
  CoreEntry *e = w->entries;
  ENTRY_IS(e[0], "0025", "Barbell Bench Press", MODE_REPS, EX_HAS_BEST, UNIT_KG, 0, 120, 125, 2);
  CHECK(strcmp(e[0].last, "55\xc3\x97" "8, 57.5\xc3\x97" "6") == 0);
  CHECK(e[0].best_w == 5750 && e[0].best_r == 6 && e[0].best_sec == 0);
  SET_IS(e[0].sets[0], "s1", 1800000050000ull, SET_DONE, HAS_W | HAS_R, 6000, 8, 0);
  SET_IS(e[0].sets[1], "s2", 0, 0, HAS_W | HAS_R, 6000, 8, 0);
  ENTRY_IS(e[1], "0400", "Dumbbell Lunge", MODE_REPS, EX_PER_SIDE, UNIT_KG, 0, 60, 125, 1);
  SET_IS(e[1].sets[0], "s3", 1800000055000ull, SET_SIDES | SET_L_DONE, HAS_W | HAS_R, 2000, 10, 0);
  CHECK(e[1].sets[0].wl == 2000 && e[1].sets[0].rl == 10);
  CHECK(e[1].sets[0].wr == 2000 && e[1].sets[0].rr == 10);  // the right side without numbers: the row's
  ENTRY_IS(e[2], "0500", "Cable Row", MODE_REPS, 0, UNIT_LB, 0, 0, 250, 1);
  SET_IS(e[2].sets[0], "s4", 0, 0, HAS_W | HAS_R, 13500, 10, 0);
  ENTRY_IS(e[3], "0001", "3/4 Sit-Up", MODE_REPS, EX_BODYWEIGHT, UNIT_KG, 1, 0, 125, 1);
  SET_IS(e[3].sets[0], "s5", 0, 0, HAS_R, 0, 15, 0);  // the null weight: no HAS_W
  ENTRY_IS(e[4], "0009", "Assisted Pull-Up", MODE_REPS, EX_ASSISTED | EX_HAS_BEST, UNIT_KG, 1, 0, 125, 1);
  CHECK(e[4].best_w == 3000 && e[4].best_r == 8);
  SET_IS(e[4].sets[0], "s6", 0, 0, HAS_W | HAS_R, 2500, 8, 0);
  ENTRY_IS(e[5], "0007", "Plank", MODE_TIME, EX_HAS_BEST, UNIT_KG, 0, 45, 0, 1);
  CHECK(e[5].best_sec == 45 && e[5].best_w == 0);
  SET_IS(e[5].sets[0], "s7", 0, 0, HAS_SEC, 0, 0, 60);
  ENTRY_IS(e[6], "0600", "Treadmill Run", MODE_CARDIO, 0, UNIT_KG, 0, 0, 0, 1);
  SET_IS(e[6].sets[0], "s8", 0, 0, HAS_SEC, 0, 0, 600);
  ENTRY_IS(e[7], "0025", "Barbell Bench Press", MODE_REPS, EX_HAS_BEST, UNIT_KG, 0, 120, 125, 2);
  SET_IS(e[7].sets[0], "s9", 0, SET_WARMUP, HAS_W | HAS_R, 5000, 12, 0);
  SET_IS(e[7].sets[1], "s10", 0, 0, HAS_W | HAS_R, 5000, 12, 0);
  CHECK(strcmp(P.template_.name, "Pebble test") == 0);
  CHECK(strcmp(P.template_.rids, "r-pt") == 0);
  CHECK(P.template_.id[0] == 0 && P.template_.n_entries == 2);
  CHECK(P.n_acked == 2);
  CHECK(strcmp(P.acked[0], "pb-1") == 0 && strcmp(P.acked[1], "pb-2") == 0);
  CHECK(P.n_discarded == 1 && strcmp(P.discarded[0], "w0") == 0);
  CHECK(P.n_others == 3);
}

TEST(plan_decode_asleep) {
  size_t n = load("plan-asleep.bin");
  CHECK(core_plan_decode(BUF, n, &P));
  CHECK(P.flags == (PLAN_HAS_TEMPLATE | PLAN_HAS_READY));
  CHECK(P.workout.n_entries == 0 && P.workout.id[0] == 0);
  CoreWorkout *t = &P.template_;
  CHECK(strcmp(t->name, "Pebble test") == 0 && strcmp(t->rids, "r-pt") == 0);
  CHECK(t->flags == 0 && t->rest_s == 90 && t->rest_state == REST_NONE);
  CHECK(t->n_entries == 2 && t->more_entries == 0);
  ENTRY_IS(t->entries[0], "0025", "Barbell Bench Press", MODE_REPS, EX_HAS_BEST, UNIT_KG, 0, 120, 125, 12);
  CHECK(t->entries[0].more_sets == 1);  // 13 in the routine
  SET_IS(t->entries[0].sets[0], "", 0, SET_WARMUP, HAS_W | HAS_R, 2000, 10, 0);
  SET_IS(t->entries[0].sets[11], "", 0, 0, HAS_W | HAS_R, 4000, 10, 0);
  ENTRY_IS(t->entries[1], "0001", "3/4 Sit-Up", MODE_REPS, EX_BODYWEIGHT, UNIT_KG, 0, 0, 125, 2);
  CHECK(P.n_others == 3 && P.more_others == 0);
  CHECK(strcmp(P.others[0].name, "Pull day") == 0 && P.others[0].folder[0] == 0 && strcmp(P.others[0].rids, "r-a") == 0);
  CHECK(strcmp(P.others[1].name, "Leg day") == 0 && strcmp(P.others[1].folder, "Strength") == 0 && strcmp(P.others[1].rids, "r-b") == 0);
  CHECK(strcmp(P.others[2].name, "Hips and back") == 0 && strcmp(P.others[2].folder, "Mobility") == 0);
  CHECK(P.others[2].flags == 0);
  CHECK(P.n_acked == 0 && P.n_discarded == 0);
}

TEST(plan_decode_paused) {
  size_t n = load("plan-paused.bin");
  CHECK(core_plan_decode(BUF, n, &P));
  CHECK(P.workout.rest_state == REST_PAUSED);
  CHECK(P.workout.phone_rest_left_s == 40);
  CHECK(P.workout.phone_rest_end_ms == 0 && P.workout.phone_rest_total_s == 0);
  CHECK(P.workout.rest_at_ms == 1800000060000ull);
  n = load("plan-null.bin");
  CHECK(n == 16);
  CHECK(core_plan_decode(BUF, n, &P));
  CHECK(P.flags == PLAN_NO_SNAPSHOT && P.pair == 7);
}

TEST(plan_decode_rejects) {
  size_t n = load("plan-active.bin");
  memset(&P, 0x55, sizeof P);
  CHECK(!core_plan_decode(BUF, 3, &P));         // short
  CHECK(!core_plan_decode(BUF, 3, NULL));
  CHECK(!core_plan_decode(BUF, n - 1, &P));     // cut
  CHECK(!core_plan_decode(BUF, n - 1, NULL));
  BUF[0] = 2; reseal(n);                        // version 2
  CHECK(!core_plan_decode(BUF, n, &P));
  CHECK(!core_plan_decode(BUF, n, NULL));
  n = load("plan-active.bin");
  BUF[200] ^= 0x10;                             // one byte flipped
  CHECK(!core_plan_decode(BUF, n, &P));
  CHECK(!core_plan_decode(BUF, n, NULL));
  n = load("plan-active.bin");
  CHECK(BUF[51] == 8);                          // the workout's n_entries
  BUF[51] = 25; reseal(n);
  CHECK(!core_plan_decode(BUF, n, &P));
  CHECK(!core_plan_decode(BUF, n, NULL));
  n = load("plan-active.bin");
  BUF[n] = 0; reseal(n + 1);                    // a byte too many
  CHECK(!core_plan_decode(BUF, n + 1, &P));
  uint8_t *raw = (uint8_t *)&P;                 // a failed decode leaves the plan as it was
  CHECK(raw[0] == 0x55 && raw[sizeof P / 2] == 0x55 && raw[sizeof P - 1] == 0x55);
}

TEST(decode_template_only) {
  size_t n = load("plan-active.bin");
  static CoreWorkout T;
  memset(&T, 0x55, sizeof T);
  CHECK(core_plan_decode_template(BUF, n, &T));
  CHECK(strcmp(T.name, "Pebble test") == 0 && strcmp(T.rids, "r-pt") == 0);
  CHECK(T.n_entries == 2 && T.entries[0].n_sets == 12);
  n = load("plan-null.bin");
  memset(&T, 0x55, sizeof T);
  CHECK(!core_plan_decode_template(BUF, n, &T));  // no template in it
  CHECK(((uint8_t *)&T)[0] == 0x55);
  n = load("plan-active.bin");
  BUF[300] ^= 1;
  CHECK(!core_plan_decode_template(BUF, n, &T));
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);  // a crash still shows the results before it
  RUN(set_index_first_open);
  RUN(set_index_skips_skipped);
  RUN(skip_follows_sid_after_reorder);
  RUN(next_same_exercise_then_rest);
  RUN(next_per_side_no_rest);
  RUN(next_superset_turn);
  RUN(next_after_last_is_finish);
  RUN(next_tail_superset_wraps_to_earlier);
  RUN(next_separated_equal_groups_are_separate);
  RUN(out_of_range_rows);
  RUN(picked_skipped_row_wins);
  RUN(next_passed_side_row_moves_on);
  RUN(pass_follows_exercise_after_reorder);
  RUN(fnv_known_values);
  RUN(next_wraps_to_earlier_open);
  RUN(cardio_entry_is_visited);
  RUN(skip_refused_when_full);
  RUN(tick_plain);
  RUN(tick_per_side_both);
  RUN(tick_keeps_zero_weight);
  RUN(tick_sets_row_at);
  RUN(set_event_copies_identity);
  RUN(set_event_has_follows_screen);
  RUN(outbox_ids);
  RUN(start_from_clears_rows);
  RUN(step_on_grid_kg_and_lb);
  RUN(fmt_weight_cases);
  RUN(summary_mixed_units);
  RUN(summary_skips_warmups);
  RUN(summary_counts_cut_sets);
  RUN(beats_best_cases);
  RUN(hr_drops_outliers_and_rounds);
  RUN(summary_huge_volume_no_overflow);
  RUN(plan_decode_active);
  RUN(plan_decode_asleep);
  RUN(plan_decode_paused);
  RUN(plan_decode_rejects);
  RUN(decode_template_only);
  printf("%d failed\n", failures);
  return failures;
}

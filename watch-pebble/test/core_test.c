// Host tests for core.c. Run by scripts/test-c.sh; the exit code is the number of failed checks.
#include <stdio.h>
#include <string.h>

#include "core.h"
#include "fake_persist.h"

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

// The set screen names the superset member whose turn comes next (Task 8).
TEST(partner_in_superset) {
  make(4, 1);
  W.entries[1].group = 1;
  W.entries[2].group = 1;
  W.entries[3].group = 1;
  CHECK(core_partner(&W, 1) == 2);
  CHECK(core_partner(&W, 2) == 3);
  CHECK(core_partner(&W, 3) == 1);  // the last member's turn goes back to the first
}

TEST(partner_none_outside_group) {
  make(4, 1);
  W.entries[0].group = 1;
  W.entries[1].group = 2;
  W.entries[2].group = 1;
  CHECK(core_partner(&W, 0) == -1);  // group 1 alone here: entry 2 is another run
  CHECK(core_partner(&W, 1) == -1);
  CHECK(core_partner(&W, 3) == -1);  // no group
  CHECK(core_partner(&W, -1) == -1 && core_partner(&W, 4) == -1);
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

// --- Task 2 review fixes ------------------------------------------------------------------------

TEST(step_extremes_no_overflow) {
  CHECK(core_step_weight(INT32_MAX, 250, UNIT_KG, -1) == 2147483500);
  CHECK(core_step_weight(INT32_MAX, 250, UNIT_KG, 1) == INT32_MAX);
  CHECK(core_step_reps(999, INT32_MAX) == 999);
  CHECK(core_step_reps(5, INT32_MIN) == 0);
}

TEST(side_reps_sum_wide) {
  make(1, 1);
  CoreSet *s = &W.entries[0].sets[0];
  s->flags = SET_SIDES | SET_L_DONE;
  s->rl = 32000;
  s->wl = 1000;
  core_tick(&W, 0, 0, SIDE_R, 1000, 999, 0, HAS_W | HAS_R, 1000);
  CHECK(s->r == 32999);
}

TEST(side_tick_done_from_both_sides) {
  make(1, 1);
  CoreSet *s = &W.entries[0].sets[0];
  s->flags = SET_SIDES | SET_DONE;  // the phone's row says done, neither side is
  core_tick(&W, 0, 0, SIDE_L, 1000, 5, 0, HAS_W | HAS_R, 1000);
  CHECK(!(s->flags & SET_DONE));
  core_tick(&W, 0, 0, SIDE_R, 1000, 5, 0, HAS_W | HAS_R, 2000);
  CHECK(s->flags & SET_DONE);
}

TEST(summary_cut_counts_wide) {
  make(2, 1);
  W.more_entries = 300;
  W.entries[1].flags = EX_PHONE_ONLY;
  W.entries[0].more_sets = 300;
  CoreSummary m = core_summary(&W, 0, NULL);
  CHECK(m.cut_entries == 301);
  CHECK(m.cut_sets == 300);
}

TEST(set_event_values_the_page_takes) {
  make(3, 3);
  CoreEvent ev;
  core_make_set_event(&ev, &W, 2, 1, SIDE_NONE, -5, -3, 0, HAS_W | HAS_R, 10, 0, 0, 0);
  CHECK(ev.ei == 2 && ev.si == 1);
  CHECK(strcmp(ev.ex_id, "ex2") == 0);
  CHECK(ev.w == 0 && ev.r == 0);
  core_make_set_event(&ev, &W, 2, 1, SIDE_NONE, 0, 0, -1, HAS_SEC, 10, 0, 0, 0);
  CHECK(ev.sec == 0);
  core_make_set_event(&ev, &W, 2, 1, SIDE_NONE, 0, 70000, 0, HAS_R, 10, 0, 131, 0);
  CHECK(ev.r == 32767);
  CHECK(!(ev.has & HAS_HR));
  core_make_set_event(&ev, &W, 2, 1, SIDE_NONE, 0, 5, 0, HAS_R, 10, 0, 0, 141);
  CHECK(!(ev.has & HAS_HR));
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
  CHECK(strcmp(e[0].last, "55x8, 57.5x6") == 0);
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
  const CoreSet *lunge = &P.workout.entries[1].sets[0];  // its sides differ: a swap shows
  CHECK(lunge->wl == 2000 && lunge->rl == 10 && lunge->wr == 2250 && lunge->rr == 8);
  n = load("plan-null.bin");
  CHECK(n == 17);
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
  BUF[0] = 3; reseal(n);                        // version 3, before the cut counts were widened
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

// --- Task 4 review fixes

TEST(decode_rejects_embedded_nul) {
  // a "no snapshot" plan with one acked id, "a?b", then "a\0b"
  static const uint8_t bytes[] = { 4, PLAN_NO_SNAPSHOT, 7, 0, 0, 0, 0x0f, 0, 0, 0, 0, 1, 3, 'a', '?', 'b', 0, 0, 0, 0, 0 };
  size_t n = sizeof bytes;
  memcpy(BUF, bytes, n);
  reseal(n);
  CHECK(core_plan_decode(BUF, n, &P));
  CHECK(P.n_acked == 1 && strcmp(P.acked[0], "a?b") == 0);
  BUF[14] = 0;
  reseal(n);
  static CorePlan before;
  memset(&P, 0x55, sizeof P);
  before = P;
  CHECK(!core_plan_decode(BUF, n, &P));
  CHECK(memcmp(&P, &before, sizeof P) == 0);
  CoreWorkout t;
  memset(&t, 0x55, sizeof t);
  CHECK(!core_plan_decode_template(BUF, n, &t));
}

TEST(decode_cut_counts_wide) {
  size_t n = load("plan-active.bin");
  CHECK(BUF[51] == 8);
  BUF[52] = 0x2c; BUF[53] = 0x01;  // 300 exercises left out
  reseal(n);
  CHECK(core_plan_decode(BUF, n, &P));
  CHECK(P.workout.more_entries == 300);
}

// --- Task 5: what the watch keeps -----------------------------------------------------------------

static const CorePersist *FP = &FAKE_PERSIST;
static CoreOutboxHeader H;

static void ob_new(void) {
  fake_reset();
  memset(&H, 0, sizeof H);
  strcpy(H.prefix, "pb");
  H.pair = 7;
}

static int add_ev(int type, const char *wid, const char *sid, int ei, int si, int side, uint32_t at) {
  CoreEvent ev;
  memset(&ev, 0, sizeof ev);
  ev.type = (uint8_t)type;
  strcpy(ev.wid, wid);
  if (sid) strcpy(ev.sid, sid);
  snprintf(ev.ex_id, sizeof ev.ex_id, "ex%d", ei);
  ev.ei = (uint8_t)ei;
  ev.si = (uint8_t)si;
  ev.side = (uint8_t)side;
  ev.at = at;
  ev.has = HAS_R;
  ev.r = 5;
  return core_outbox_append(FP, &H, &ev);
}
static int add_set(int ei, int si) { return add_ev(EV_SET_DONE, "w1", NULL, ei, si, SIDE_NONE, 100); }

static CoreEvent EVR;
static CoreEvent *ev_at(uint32_t pos) {
  memset(&EVR, 0, sizeof EVR);
  if (fake_read(KEY_EVENTS + pos % CORE_OUTBOX_MAX, &EVR, sizeof EVR) != (int)sizeof EVR) EVR.type = 0;
  return &EVR;
}
static void mark_confirmed(uint32_t pos) {
  CoreEvent e = *ev_at(pos);
  e.confirmed = 1;
  fake_write(KEY_EVENTS + pos % CORE_OUTBOX_MAX, &e, sizeof e);
}
static bool same_header(const CoreOutboxHeader *a, const CoreOutboxHeader *b) {
  return a->first == b->first && a->sent == b->sent && a->end == b->end && a->seq == b->seq &&
         a->pair == b->pair && strcmp(a->prefix, b->prefix) == 0;
}

// A plan whose workout `wid` has n entries ex0.. of `sets` open rows.
static void plan_with(const char *wid, int n, int sets) {
  memset(&P, 0, sizeof P);
  P.flags = PLAN_HAS_WORKOUT;
  P.pair = 7;
  strcpy(P.workout.id, wid);
  P.workout.n_entries = (uint8_t)n;
  for (int i = 0; i < n; i++) {
    snprintf(P.workout.entries[i].ex_id, CORE_EXID_LEN, "ex%d", i);
    P.workout.entries[i].n_sets = (uint8_t)sets;
  }
}

TEST(append_full_refuses_set_keeps_finish) {
  ob_new();
  int n = 0;
  while (add_set(0, 0) == OB_OK) n++;
  CHECK(n == 596);
  CHECK(add_set(0, 0) == OB_FULL);
  CHECK(add_ev(EV_START, "w2", NULL, 0, 0, 0, 1) == OB_FULL);
  CHECK(add_ev(EV_FINISH, "w1", NULL, 0, 0, 0, 1) == OB_OK);  // the last slots
  CHECK(add_ev(EV_DISCARD, "w1", NULL, 0, 0, 0, 1) == OB_OK);
  CHECK(H.end - H.first == 598 && H.sent == 0);
  ob_new();
  for (int i = 0; i < 591; i++) add_set(0, 0);
  CHECK(add_ev(EV_START, "w2", NULL, 0, 0, 0, 1) == OB_OK);  // a start leaves room for finishes
  CHECK(add_ev(EV_START, "w3", NULL, 0, 0, 0, 1) == OB_FULL);
}

TEST(append_reclaims_confirmed_first) {
  ob_new();
  for (int i = 0; i < 500; i++) add_set(0, 0);
  CHECK(core_outbox_settle(FP, &H, 500));
  for (uint32_t i = 0; i < 10; i++) mark_confirmed(i);
  CHECK(add_set(0, 0) == OB_OK);
  CHECK(H.first == 10 && H.sent == 500 && H.end == 501);
  CoreOutboxHeader d;
  CHECK(core_outbox_load(FP, &d));
  CHECK(same_header(&d, &H));
  for (int i = 0; i < 100; i++) CHECK(add_set(0, 0) == OB_OK);  // short of room, accepted ones give way
  CHECK(H.end == 601 && H.end - H.first <= 551);
  CHECK(H.first <= H.sent);
}

TEST(append_never_drops_live_start) {
  ob_new();
  CHECK(add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1) == OB_OK);
  for (int i = 0; i < 595; i++) add_set(0, 0);
  CHECK(core_outbox_settle(FP, &H, 596));
  CHECK(add_set(0, 0) == OB_FULL);  // the unconfirmed start holds the front
  CHECK(H.first == 0);
  CHECK(ev_at(0)->type == EV_START);
  CHECK(add_ev(EV_FINISH, "watch-pb-1", NULL, 0, 0, 0, 1) == OB_OK);
}

TEST(append_failed_write_changes_nothing) {
  ob_new();
  add_set(0, 0);
  add_set(0, 1);
  CoreOutboxHeader before = H, d;
  CoreEvent ev;
  memset(&ev, 0, sizeof ev);
  ev.type = EV_SET_DONE;
  fake_fail_once = fake_writes + 1;  // the event's own value
  CHECK(core_outbox_append(FP, &H, &ev) == OB_FAIL);
  CHECK(same_header(&H, &before));
  CHECK(core_outbox_load(FP, &d) && same_header(&d, &before));
  fake_fail_once = fake_writes + 2;  // the header after it
  CHECK(core_outbox_append(FP, &H, &ev) == OB_FAIL);
  CHECK(same_header(&H, &before));
  CHECK(core_outbox_load(FP, &d) && same_header(&d, &before));
  CHECK(add_set(0, 2) == OB_OK);
  CHECK(H.end == 3 && H.seq == 3);
}

TEST(append_after_failed_header_keeps_old_event) {
  ob_new();
  for (int i = 0; i < 596; i++) add_ev(EV_SET_DONE, "w1", NULL, 0, 0, 0, (uint32_t)i + 1);
  for (int i = 0; i < 4; i++) add_ev(EV_FINISH, "w1", NULL, 0, 0, 0, 1000);
  CHECK(H.end == 600);
  CHECK(core_outbox_settle(FP, &H, 600));
  for (uint32_t i = 0; i < 10; i++) mark_confirmed(i);
  // the next event goes into slot 0, still position 0's while the header on disk names it
  fake_fail_once = fake_writes + 1;  // the header that would free it
  CHECK(add_set(0, 0) == OB_FAIL);
  CoreOutboxHeader d;
  CHECK(core_outbox_load(FP, &d) && d.first == 0);
  CHECK(ev_at(0)->at == 1 && ev_at(0)->type == EV_SET_DONE);  // intact
  fake_fail_once = fake_writes + 2;  // header written, the event's value fails
  CHECK(add_set(0, 0) == OB_FAIL);
  CHECK(core_outbox_load(FP, &d) && d.first == H.first && d.first == 1);  // memory follows what is on disk: the one slot
  CHECK(d.end == 600 && H.end == 600);
  CHECK(add_set(0, 0) == OB_OK);
  CHECK(core_outbox_load(FP, &d) && d.end == 601 && same_header(&d, &H));
}

TEST(counts_row_once_and_lifecycle) {
  ob_new();
  int us, uo, ac;
  add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1);
  add_ev(EV_SET_DONE, "watch-pb-1", NULL, 1, 0, SIDE_L, 2);
  add_ev(EV_SET_DONE, "watch-pb-1", NULL, 1, 0, SIDE_R, 3);
  add_ev(EV_SET_DONE, "watch-pb-1", NULL, 0, 0, SIDE_NONE, 4);
  add_ev(EV_SET_DONE, "watch-pb-1", "p0-0", 0, 0, SIDE_NONE, 5);  // the same row again, by its id now
  core_outbox_counts(FP, &H, &us, &uo, &ac);
  CHECK(us == 2 && uo == 1 && ac == 0);
  core_outbox_settle(FP, &H, 2);
  core_outbox_counts(FP, &H, &us, &uo, &ac);
  CHECK(us == 2 && uo == 0 && ac == 2);
  core_outbox_settle(FP, &H, 3);
  core_outbox_counts(FP, &H, &us, &uo, &ac);
  CHECK(us == 0 && uo == 0 && ac == 5);
  for (uint32_t i = 0; i < 5; i++) mark_confirmed(i);
  core_outbox_counts(FP, &H, &us, &uo, &ac);
  CHECK(ac == 0);
  add_ev(EV_FINISH, "watch-pb-1", NULL, 0, 0, 0, 6);
  core_outbox_counts(FP, &H, &us, &uo, &ac);
  CHECK(us == 0 && uo == 1);
}

TEST(confirm_by_acked_persists) {
  ob_new();
  memset(&S, 0, sizeof S);
  S.wid_hash = core_fnv("w1");
  add_ev(EV_SET_DONE, "w1", NULL, 0, 0, 0, 100);  // pb-1: not shown yet
  add_ev(EV_SET_DONE, "w1", NULL, 0, 1, 0, 100);  // pb-2
  core_outbox_settle(FP, &H, 2);
  plan_with("w1", 1, 2);
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-2");
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(ev_at(1)->confirmed == 1 && ev_at(0)->confirmed == 0);
  CHECK(H.first == 0);
  P.n_acked = 0;  // the id has left the 80
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 0);
  CHECK(ev_at(1)->confirmed == 1);
  CHECK(core_overlay(&P, FP, &H, &S, NULL, NULL) == LIVE_PHONE);
  CHECK(P.workout.entries[0].sets[0].flags & SET_DONE);    // re-applied
  CHECK(!(P.workout.entries[0].sets[1].flags & SET_DONE)); // confirmed: the phone's row stands
}

TEST(confirm_by_side_stamp) {
  ob_new();
  memset(&S, 0, sizeof S);
  S.wid_hash = core_fnv("w1");
  add_ev(EV_SET_DONE, "w1", NULL, 0, 0, SIDE_L, 4);
  add_ev(EV_SET_DONE, "w1", NULL, 0, 0, SIDE_R, 4);
  add_ev(EV_SET_DONE, "w1", NULL, 0, 1, SIDE_NONE, 4);
  add_ev(EV_SET_DONE, "w1", NULL, 0, 1, SIDE_NONE, 9);  // later than the phone's stamp
  core_outbox_settle(FP, &H, 4);
  plan_with("w1", 1, 2);
  P.workout.entries[0].sets[0].flags = SET_SIDES | SET_R_DONE;
  P.workout.entries[0].sets[0].at = 5000;
  P.workout.entries[0].sets[1].flags = SET_DONE;
  P.workout.entries[0].sets[1].at = 5000;
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 2);
  CHECK(ev_at(0)->confirmed == 0);  // the left side is not done there
  CHECK(ev_at(1)->confirmed == 1);
  CHECK(ev_at(2)->confirmed == 1);
  CHECK(ev_at(3)->confirmed == 0);  // newer than the phone's
  P.workout.entries[0].sets[1].at = 0;  // done there with no stamp: the phone's stands
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(ev_at(3)->confirmed == 1);
}

TEST(confirm_not_by_order) {
  ob_new();
  memset(&S, 0, sizeof S);
  S.wid_hash = core_fnv("watch-pb-1");
  add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1);
  add_ev(EV_SET_DONE, "watch-pb-1", NULL, 0, 0, 0, 2);  // pb-2
  core_outbox_settle(FP, &H, 2);
  plan_with("w2", 1, 1);
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-2");
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(ev_at(0)->confirmed == 0 && ev_at(1)->confirmed == 1);
  CHECK(H.first == 0);
  plan_with("w3", 1, 1);  // an old workout of the watch's, not live and not the phone's: let go
  add_ev(EV_SET_DONE, "old", NULL, 0, 0, 0, 3);
  core_outbox_settle(FP, &H, 1);
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(ev_at(2)->confirmed == 1);
}

TEST(confirm_unsent_by_acked_keeps_it_queued) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_ev(EV_SET_DONE, "w1", NULL, 0, 0, 0, 1);    // pb-1: the page applied it, its ACK was lost
  add_ev(EV_SET_DONE, "old", NULL, 0, 0, 0, 1);   // pb-2: no evidence
  plan_with("w1", 1, 1);
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-1");
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(ev_at(0)->confirmed == 1 && ev_at(1)->confirmed == 0);  // unsent "old" is not let go by the no-running-workout rule
  CHECK(H.first == 0 && H.sent == 0 && H.end == 2);  // still to be sent
}

TEST(confirm_ignores_other_pairing) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_ev(EV_SET_DONE, "old", NULL, 0, 0, 0, 1);
  core_outbox_settle(FP, &H, 1);
  plan_with("w1", 1, 1);
  P.pair = 9;
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-1");
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 0);
  CHECK(ev_at(0)->confirmed == 0);
}

TEST(adoption_of_unsent_start) {
  ob_new();
  memset(&S, 0, sizeof S);
  core_session_for(&S, "watch-pb-1");
  add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1);  // its ACK lost: still unsent here
  plan_with("watch-pb-1", 1, 2);
  strcpy(P.workout.entries[0].sets[1].sid, "p0-1");
  CHECK(core_skip(&S, core_fnv("ex0#0#1")));
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(S.adopted == core_fnv("watch-pb-1"));
  CHECK(ev_at(0)->confirmed == 1 && H.sent == 0);
  CHECK(core_is_skipped(&S, core_fnv("p0-1")));
  static CoreSession L;
  CHECK(core_session_load(FP, &L) && L.adopted == S.adopted && core_is_skipped(&L, core_fnv("p0-1")));  // saved
}

TEST(adoption_saved_before_start_marked) {
  ob_new();
  memset(&S, 0, sizeof S);
  core_session_for(&S, "watch-pb-1");
  add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1);
  core_outbox_settle(FP, &H, 1);
  plan_with("watch-pb-1", 1, 2);
  strcpy(P.workout.entries[0].sets[1].sid, "p0-1");
  CHECK(core_skip(&S, core_fnv("ex0#0#1")));
  fake_fail_once = fake_writes + 1;  // the session
  core_outbox_confirm(FP, &H, &P, &S);
  CHECK(ev_at(0)->confirmed == 0);  // not let go before the session that moved its keys is stored
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(ev_at(0)->confirmed == 1);
  static CoreSession L;
  CHECK(core_session_load(FP, &L) && core_is_skipped(&L, core_fnv("p0-1")));
}

TEST(note_ends_from_outbox) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_ev(EV_START, "A", NULL, 0, 0, 0, 1);
  add_ev(EV_FINISH, "A", NULL, 0, 0, 0, 2);
  add_ev(EV_DISCARD, "B", NULL, 0, 0, 0, 3);
  CHECK(core_note_ends(&S, FP, &H));
  CHECK(core_is_ended(&S, NULL, "A") && core_is_ended(&S, NULL, "B"));
  CHECK(!core_note_ends(&S, FP, &H));  // nothing new
}

TEST(finish_kept_ended_after_confirm) {
  ob_new();
  memset(&S, 0, sizeof S);
  core_session_for(&S, "A");
  add_ev(EV_FINISH, "A", NULL, 0, 0, 0, 2);  // its ring entry never got saved
  core_outbox_settle(FP, &H, 1);
  plan_with("A", 1, 1);  // the phone refused it as stale but took the id
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-1");
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(core_is_ended(&S, NULL, "A"));
  static CoreSession L;
  CHECK(core_session_load(FP, &L) && core_is_ended(&L, NULL, "A"));
  plan_with("A", 1, 1);
  CHECK(core_overlay(&P, FP, &H, &S, NULL, NULL) == LIVE_NONE);
}

TEST(overlay_other_pairing_unused) {
  ob_new();
  memset(&S, 0, sizeof S);
  plan_with("w1", 1, 1);
  P.flags |= PLAN_HAS_TEMPLATE;
  P.template_.n_entries = 1;
  P.n_others = 1;
  P.pair = 9;
  CHECK(core_overlay(&P, FP, &H, &S, NULL, NULL) == LIVE_NONE);
  CHECK(P.workout.n_entries == 0 && !(P.flags & (PLAN_HAS_WORKOUT | PLAN_HAS_TEMPLATE)) && P.n_others == 0);
  CHECK(P.pair == 9);
}

TEST(replay_side_keeps_phone_side) {
  ob_new();
  memset(&S, 0, sizeof S);
  plan_with("w1", 1, 1);
  CoreSet *s = &P.workout.entries[0].sets[0];
  s->flags = SET_SIDES | SET_L_DONE;  // the phone did L, with no stamp
  s->wl = 6500; s->rl = 7;
  add_ev(EV_SET_DONE, "w1", NULL, 0, 0, SIDE_R, 1);  // the watch: R, then L
  add_ev(EV_SET_DONE, "w1", NULL, 0, 0, SIDE_L, 2);
  CHECK(core_overlay(&P, FP, &H, &S, NULL, NULL) == LIVE_PHONE);
  CHECK(s->wl == 6500 && s->rl == 7);  // the phone's L stands, not the watch's 5
  CHECK(s->rr == 5 && (s->flags & SET_DONE));
}

TEST(own_store_needs_the_pointer_gone) {
  size_t n = load("plan-asleep.bin");
  static uint8_t OUT[CORE_PLAN_MAX];
  fake_reset();
  CHECK(core_own_store(FP, BUF, n, "watch-pb-1"));
  fake_fail_once = fake_writes + 1;  // the pointer's removal
  BUF[20] ^= 1;
  CHECK(!core_own_store(FP, BUF, n, "watch-pb-2"));
  BUF[20] ^= 1;
  CHECK(core_own_load(FP, "watch-pb-1", OUT, sizeof OUT) == n && memcmp(OUT, BUF, n) == 0);
}

TEST(own_running_names_open_start) {
  ob_new();
  memset(&S, 0, sizeof S);
  plan_with("w1", 1, 1);
  char wid[CORE_WID_LEN];
  CHECK(!core_own_running(FP, &H, &P, &S, wid) && wid[0] == 0);
  add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1);
  CHECK(core_own_running(FP, &H, &P, &S, wid) && strcmp(wid, "watch-pb-1") == 0);
  add_ev(EV_FINISH, "watch-pb-1", NULL, 0, 0, 0, 2);
  CHECK(!core_own_running(FP, &H, &P, &S, wid));
}

TEST(full_ring_frees_one_slot_first) {
  ob_new();
  for (int i = 0; i < 596; i++) add_ev(EV_SET_DONE, "w1", NULL, 0, 0, 0, (uint32_t)i + 1);
  for (int i = 0; i < 4; i++) add_ev(EV_FINISH, "w1", NULL, 0, 0, 0, 1000);
  CHECK(core_outbox_settle(FP, &H, 600));
  fake_fail_once = fake_writes + 2;  // the event, after the header that frees its slot
  CHECK(add_set(0, 0) == OB_FAIL);
  CoreOutboxHeader d;
  CHECK(core_outbox_load(FP, &d) && d.first == 1 && H.first == 1);  // only the slot it needed
  CHECK(ev_at(1)->at == 2);
  CHECK(add_set(0, 0) == OB_OK);
  CHECK(H.first >= 50 && H.end == 601);
}

// --- Task 10b (Doug 2026-12-24: "Always drop them"): a re-pair drops what the watch had not sent.

TEST(repair_drops_unsent_events) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_set(0, 0);
  add_set(0, 1);
  add_set(0, 2);
  core_outbox_settle(FP, &H, 1);  // one accepted, two unsent
  CHECK(core_pair_heard(FP, &H, &S, 7) == PAIR_SAME);  // the same pairing changes nothing
  CHECK(H.pair == 7 && H.sent == 1 && H.end == 3);
  CHECK(core_pair_heard(FP, &H, &S, 9) == PAIR_ADOPTED);
  CHECK(H.pair == 9 && H.first == 3 && H.sent == 3 && H.end == 3);
  int us, uo, acc;
  core_outbox_counts(FP, &H, &us, &uo, &acc);
  CHECK(us == 0 && uo == 0 && acc == 0);
  CoreOutboxHeader d;
  CHECK(core_outbox_load(FP, &d) && d.pair == 9 && d.first == 3 && d.sent == 3 && d.end == 3);
  CHECK(add_set(1, 0) == OB_OK);  // logging goes on under the new pairing, the numbering too
  CHECK(H.end == 4 && strcmp(ev_at(3)->id, "pb-4") == 0);
  core_outbox_counts(FP, &H, &us, &uo, &acc);
  CHECK(us == 1);
}

// An unsent Finish whose ring entry never got saved, and a rest running: the ring and the cleared rest
// are saved before the header lets the events go (Codex brief R1, R2), at every write cut.
TEST(repair_saves_the_ended_ring_first) {
  for (int cut = 1; cut <= 4; cut++) {
    ob_new();
    memset(&S, 0, sizeof S);
    add_set(0, 0);
    add_ev(EV_FINISH, "w1", NULL, 0, 0, 0, 2);
    S.rest_end = 5000;
    S.rest_total = 90;
    S.wakeup_id = 3;
    CHECK(core_session_save(FP, &S));
    fake_cut_at = fake_writes + cut;
    int r = core_pair_heard(FP, &H, &S, 9);
    fake_cut_at = 0;
    if (cut == 1) CHECK(r == PAIR_FAIL && S.rest_end == 5000 && S.wakeup_id == 3 && !core_is_ended(&S, NULL, "w1"));  // memory as it was
    CoreOutboxHeader d;
    CoreSession ls;
    CHECK(core_outbox_load(FP, &d) && core_session_load(FP, &ls));
    if (d.pair == 9) {  // adopted: the events are gone, so the ring and the cleared rest were stored first
      CHECK(r == PAIR_ADOPTED && core_is_ended(&ls, NULL, "w1") && ls.rest_end == 0 && ls.wakeup_id == -1);
    } else {  // not adopted: the events are all still there
      CHECK(r == PAIR_FAIL && d.pair == 7 && d.sent == 0 && d.end == 2);
    }
  }
}

TEST(repair_refuses_an_unreadable_event) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_set(0, 0);
  add_ev(EV_FINISH, "w1", NULL, 0, 0, 0, 2);
  int writes = fake_writes;
  fake_read_fail_key = (int)(KEY_EVENTS + 1 % CORE_OUTBOX_MAX);  // the Finish does not read
  CHECK(core_pair_heard(FP, &H, &S, 9) == PAIR_FAIL);
  CHECK(fake_writes == writes && H.pair == 7 && H.sent == 0 && H.end == 2);
  CHECK(core_pair_heard(FP, &H, &S, 9) == PAIR_ADOPTED);  // read again later: it goes
}

// A session saved by an older build with the pairing question open loads without it.
TEST(session_prompt_byte_ignored_on_load) {
  ob_new();
  memset(&S, 0, sizeof S);
  S.prompt = 1;
  CHECK(core_session_save(FP, &S));
  CoreSession ls;
  CHECK(core_session_load(FP, &ls) && ls.prompt == 0);
}

static CoreWorkout OWN_T;
static bool own_from_global(const char *wid, CoreWorkout *out, void *ctx) {
  (void)wid; (void)ctx;
  *out = OWN_T;
  return true;
}

TEST(end_event_ends_only_its_workout) {
  plan_with("B", 1, 1);
  memset(&S, 0, sizeof S);
  CoreEvent ev;
  memset(&ev, 0, sizeof ev);
  ev.type = EV_DISCARD;
  strcpy(ev.wid, "A");
  CHECK(core_apply_event(&P, LIVE_PHONE, &ev, &S, NULL, NULL) == LIVE_PHONE);
  ev.type = EV_FINISH;
  CHECK(core_apply_event(&P, LIVE_PHONE, &ev, &S, NULL, NULL) == LIVE_PHONE);
  strcpy(ev.wid, "B");
  CHECK(core_apply_event(&P, LIVE_PHONE, &ev, &S, NULL, NULL) == LIVE_OVER);
  CHECK(core_apply_event(&P, LIVE_NONE, &ev, &S, NULL, NULL) == LIVE_NONE);
}

TEST(ended_workout_not_revived) {
  memset(&S, 0, sizeof S);
  core_mark_finished(&S, "A");
  ob_new();
  plan_with("A", 1, 1);
  CHECK(core_is_ended(&S, &P, "A"));
  CHECK(core_overlay(&P, FP, &H, &S, NULL, NULL) == LIVE_NONE);
  CHECK(P.workout.n_entries == 0);
  plan_with("C", 1, 1);
  P.n_discarded = 1;
  strcpy(P.discarded[0], "C");
  CHECK(core_overlay(&P, FP, &H, &S, NULL, NULL) == LIVE_NONE);
  memset(&OWN_T, 0, sizeof OWN_T);
  OWN_T.n_entries = 1;
  OWN_T.entries[0].n_sets = 1;
  add_ev(EV_START, "A", NULL, 0, 0, 0, 1);  // its start still in the outbox
  plan_with("w9", 1, 1);
  CHECK(core_overlay(&P, FP, &H, &S, own_from_global, NULL) == LIVE_PHONE);
  CHECK(strcmp(P.workout.id, "w9") == 0);
  add_ev(EV_START, "D", NULL, 0, 0, 0, 2);  // a start not ended is rebuilt
  CHECK(core_overlay(&P, FP, &H, &S, own_from_global, NULL) == LIVE_OWN);
  CHECK(strcmp(P.workout.id, "D") == 0);
  core_mark_finished(&S, "A");  // already there: not twice
  const char *more[] = { "x1", "x2", "x3", "x4" };
  for (int i = 0; i < 4; i++) core_mark_finished(&S, more[i]);
  CHECK(core_is_ended(&S, NULL, "A"));
  core_mark_finished(&S, "x5");
  CHECK(!core_is_ended(&S, NULL, "A"));  // a ring of five
  CHECK(core_is_ended(&S, NULL, "x1") && core_is_ended(&S, NULL, "x5"));
}

TEST(session_one_value_roundtrip) {
  fake_reset();
  memset(&S, 0, sizeof S);
  S.wid_hash = 11; S.adopted = 12; S.batch = 13; S.pair = 14; S.sel_row = 15;
  S.n_skips = 2; S.skips[0] = 21; S.skips[1] = 22; S.rest_end = 31; S.rest_total = 90;
  S.rest_changed_ms = 1800000000123ull; S.rest_gen = 5; S.wakeup_id = -1; S.hr_sum = 999; S.hr_n = 9;
  core_mark_finished(&S, "A");
  int before = fake_writes;
  CHECK(core_session_save(FP, &S));
  CHECK(fake_writes == before + 1);
  static CoreSession L;
  memset(&L, 0x55, sizeof L);
  CHECK(core_session_load(FP, &L));
  CHECK(memcmp(&L, &S, sizeof S) == 0);
  FAKE[KEY_SESSION].data[0] ^= 0xff;  // another layout
  CHECK(!core_session_load(FP, &L));
  fake_reset();
  CHECK(!core_session_load(FP, &L));
}

TEST(session_for_other_workout_starts_over) {
  memset(&S, 0, sizeof S);
  core_session_for(&S, "A");
  CHECK(S.wid_hash == core_fnv("A"));
  core_skip(&S, 77);
  S.sel_row = 5; S.rest_end = 100; S.rest_total = 90; S.rest_left = 30; S.rest_paused = 1; S.edit_reps = 1;
  S.hr_sum = 500; S.hr_n = 4; S.hr_max = 150; S.batch = 9; S.pair = 7; S.rest_gen = 3; S.adopted = 44;
  core_mark_finished(&S, "Z");
  core_session_for(&S, "A");  // the same workout: kept
  CHECK(S.n_skips == 1 && S.sel_row == 5 && S.hr_n == 4);
  core_session_for(&S, "B");
  CHECK(S.wid_hash == core_fnv("B"));
  CHECK(S.n_skips == 0 && S.sel_row == 0 && S.rest_end == 0 && S.rest_total == 0 && S.rest_left == 0);
  CHECK(S.rest_paused == 0 && S.edit_reps == 0 && S.hr_sum == 0 && S.hr_n == 0 && S.hr_max == 0);
  CHECK(S.batch == 9 && S.pair == 7 && S.rest_gen == 3 && S.adopted == 44);
  CHECK(core_is_ended(&S, NULL, "Z"));
  core_session_for(&S, "");
  CHECK(S.wid_hash == 0);
}

TEST(adopt_keys_moves_skips_to_sids) {
  make(2, 2);
  CHECK(core_skip(&S, core_row_key(&W, 0, 1)));
  S.sel_row = core_row_key(&W, 1, 0);
  CHECK(core_pass_entry(&S, &W, 1));
  // the phone's copy: the same rows, with ids
  strcpy(W.entries[0].sets[0].sid, "p0-0"); strcpy(W.entries[0].sets[1].sid, "p0-1");
  strcpy(W.entries[1].sets[0].sid, "p1-0"); strcpy(W.entries[1].sets[1].sid, "p1-1");
  core_adopt_keys(&S, &W);
  CHECK(core_is_skipped(&S, core_fnv("p0-1")));
  CHECK(!core_is_skipped(&S, core_fnv("ex0#0#1")));
  CHECK(S.sel_row == core_fnv("p1-0"));
  CHECK(core_is_passed(&S, &W, 1));  // passes do not depend on set ids
  CHECK(core_set_index(&W, &S, 0, -1) == 0);
  CHECK(S.n_skips == 2);
}

TEST(own_store_tied_to_wid) {
  size_t n = load("plan-asleep.bin");
  static uint8_t OUT[CORE_PLAN_MAX];
  fake_reset();
  CHECK(core_own_store(FP, BUF, n, "watch-pb-1"));
  CHECK(core_own_load(FP, "watch-pb-1", OUT, sizeof OUT) == n && memcmp(OUT, BUF, n) == 0);
  CHECK(core_own_load(FP, "watch-pb-2", OUT, sizeof OUT) == 0);
  CHECK(core_own_load(FP, "", OUT, sizeof OUT) == 0);
  // a cut before the pointer: no template for anybody
  int k = fake_writes;
  CHECK(core_own_store(FP, BUF, n, "watch-pb-2"));
  int per_store = fake_writes - k;
  fake_reset();
  CHECK(core_own_store(FP, BUF, n, "watch-pb-1"));
  fake_cut_at = fake_writes + per_store;  // the last write, the pointer
  CHECK(!core_own_store(FP, BUF, n, "watch-pb-2"));
  CHECK(core_own_load(FP, "watch-pb-1", OUT, sizeof OUT) == 0);
  CHECK(core_own_load(FP, "watch-pb-2", OUT, sizeof OUT) == 0);
  // a picked template, claimed by the Start
  fake_reset();
  CHECK(core_own_store(FP, BUF, n, ""));
  CHECK(core_own_load(FP, "watch-pb-3", OUT, sizeof OUT) == 0);
  CHECK(core_own_claim(FP, "watch-pb-3"));
  CHECK(core_own_load(FP, "watch-pb-3", OUT, sizeof OUT) == n);
  CHECK(core_own_claim(FP, "watch-pb-3"));
  CHECK(!core_own_claim(FP, "watch-pb-4"));
  // the plan in use as the template
  fake_reset();
  CHECK(core_plan_store(FP, BUF, n, fake_there(KEY_PLAN_PTR)));
  CHECK(core_own_copy_active(FP, "watch-pb-5"));
  CHECK(core_own_load(FP, "watch-pb-5", OUT, sizeof OUT) == n && memcmp(OUT, BUF, n) == 0);
}

TEST(plan_store_ab_survives_cut) {
  static uint8_t P1[CORE_PLAN_MAX], P2[CORE_PLAN_MAX], OUT[CORE_PLAN_MAX];
  size_t n1 = load("plan-asleep.bin");
  memcpy(P1, BUF, n1);
  size_t n2 = load("plan-active.bin");
  memcpy(P2, BUF, n2);
  static FakeValue SAVED[FAKE_KEYS];
  fake_reset();
  CHECK(core_plan_load(FP, OUT, sizeof OUT) == 0);
  CHECK(core_plan_store(FP, P1, n1, fake_there(KEY_PLAN_PTR)));
  memcpy(SAVED, FAKE, sizeof FAKE);
  bool done = false;
  for (int k = 1; k < 100 && !done; k++) {
    memcpy(FAKE, SAVED, sizeof FAKE);
    fake_writes = 0;
    fake_cut_at = k;
    fake_fail_once = 0;
    done = core_plan_store(FP, P2, n2, fake_there(KEY_PLAN_PTR));
    fake_cut_at = 0;
    size_t n = core_plan_load(FP, OUT, sizeof OUT);
    CHECK((n == n1 && memcmp(OUT, P1, n1) == 0) || (n == n2 && memcmp(OUT, P2, n2) == 0));
    CHECK(done == (n == n2));
  }
  CHECK(done);
}

TEST(plan_store_writes_only_changed_values) {
  static uint8_t P3[CORE_PLAN_MAX], OUT[CORE_PLAN_MAX];
  fake_reset();
  size_t na = load("plan-active.bin");
  memcpy(P3, BUF, na);
  CHECK(core_plan_store(FP, BUF, na, fake_there(KEY_PLAN_PTR)));  // slot A
  size_t nb = load("plan-asleep.bin");
  CHECK(core_plan_store(FP, BUF, nb, fake_there(KEY_PLAN_PTR)));  // slot B
  CHECK(P3[51] == 8);
  // one set's flags: entry 0's second row of plan-active, found by its sid "s2"
  size_t at = 0;
  for (size_t i = 0; i + 3 < na; i++) if (P3[i] == 2 && P3[i + 1] == 's' && P3[i + 2] == '2' && P3[i + 3] == 0) { at = i; break; }
  CHECK(at > 0);
  P3[at + 3 + 8] |= SET_DONE;  // after the sid: 8 bytes of stamp, then the flags
  memcpy(BUF, P3, na);
  reseal(na);
  memcpy(P3, BUF, na);
  CHECK(core_plan_decode(P3, na, &P));
  CHECK(P.workout.entries[0].sets[1].flags & SET_DONE);
  int before = fake_writes;
  CHECK(core_plan_store(FP, P3, na, fake_there(KEY_PLAN_PTR)));
  CHECK(fake_writes - before <= 3);
  CHECK(core_plan_load(FP, OUT, sizeof OUT) == na && memcmp(OUT, P3, na) == 0);
}

TEST(transition_cases) {
  memset(&S, 0, sizeof S);
  plan_with("A", 1, 1);
  CHECK(core_plan_transition("A", &P, LIVE_PHONE, &S) == 0);
  CHECK(core_plan_transition("", &P, LIVE_PHONE, &S) == 0);
  CHECK(core_plan_transition("A", &P, LIVE_OWN, &S) == 0);   // own and unconfirmed: still ours
  CHECK(core_plan_transition("A", &P, LIVE_OVER, &S) == 2);  // its finish in the outbox
  memset(&P, 0, sizeof P);
  CHECK(core_plan_transition("A", &P, LIVE_NONE, &S) == 1);  // A → none
  plan_with("B", 1, 1);
  CHECK(core_plan_transition("A", &P, LIVE_PHONE, &S) == 1); // A → B
  core_mark_finished(&S, "A");
  CHECK(core_plan_transition("A", &P, LIVE_PHONE, &S) == 2); // finished here
  memset(&P, 0, sizeof P);
  CHECK(core_plan_transition("A", &P, LIVE_NONE, &S) == 2);
}


// --- Task 10

// the watch keeps the last five workouts it ended; a sixth pushes out the oldest
TEST(finished_ring_keeps_five) {
  memset(&S, 0, sizeof S);
  const char *ids[] = { "w-a", "w-b", "w-c", "w-d", "w-e", "w-f" };
  for (int i = 0; i < 5; i++) core_mark_finished(&S, ids[i]);
  for (int i = 0; i < 5; i++) CHECK(core_is_ended(&S, NULL, ids[i]));
  core_mark_finished(&S, "w-c");  // again: no second place taken
  core_mark_finished(&S, ids[5]);
  CHECK(!core_is_ended(&S, NULL, "w-a") && core_is_ended(&S, NULL, "w-b") && core_is_ended(&S, NULL, "w-f"));
}

// R11: the last set logged here is kept in the outbox header, in the write that appends its event
TEST(anchor_written_with_the_event) {
  make(3, 2);
  snprintf(W.id, sizeof W.id, "w1");
  snprintf(W.entries[1].sets[1].sid, sizeof W.entries[1].sets[1].sid, "s-9");
  CoreEvent ev;
  core_make_set_event(&ev, &W, 2, 1, SIDE_NONE, 0, 5, 0, HAS_R, 100, 0, 0, 0);
  CHECK(core_event_row_key(&ev) == core_row_key(&W, 2, 1));  // a row without the phone's id
  core_make_set_event(&ev, &W, 1, 1, SIDE_NONE, 0, 5, 0, HAS_R, 100, 0, 0, 0);
  CHECK(core_event_row_key(&ev) == core_row_key(&W, 1, 1) && core_event_row_key(&ev) == core_fnv("s-9"));
  ob_new();
  CHECK(H.last_wid == 0 && H.last_key == 0);
  CHECK(core_outbox_append(FP, &H, &ev) == OB_OK);
  CHECK(H.last_wid == core_fnv("w1") && H.last_key == core_fnv("s-9") && H.last_seq == H.seq);
  CoreOutboxHeader d;
  CHECK(core_outbox_load(FP, &d) && d.last_wid == H.last_wid && d.last_key == H.last_key);
  CHECK(add_ev(EV_FINISH, "w1", NULL, 0, 0, 0, 101) == OB_OK);  // an end, a start: the anchor stays
  CHECK(add_ev(EV_START, "w2", NULL, 0, 0, 0, 102) == OB_OK);
  CHECK(H.last_wid == core_fnv("w1") && H.last_key == core_fnv("s-9") && H.last_seq == H.seq - 2);
  CoreOutboxHeader was = H;  // the header write fails: header and anchor as they were, in memory and stored
  core_make_set_event(&ev, &W, 2, 1, SIDE_NONE, 0, 5, 0, HAS_R, 103, 0, 0, 0);
  fake_cut_at = fake_writes + 2;
  CHECK(core_outbox_append(FP, &H, &ev) == OB_FAIL);
  fake_cut_at = 0;
  CHECK(same_header(&H, &was) && H.last_key == was.last_key && H.last_wid == was.last_wid);
  CHECK(core_outbox_load(FP, &d) && d.last_key == was.last_key);
}

// R11 after the phone takes a watch-started workout: the anchor moves to the phone's set id, as the
// selection does, so a relaunch still finds the last set logged (review T10 R5).
TEST(anchor_moves_to_the_phones_set_id) {
  ob_new();
  memset(&S, 0, sizeof S);
  S.wid_hash = core_fnv("watch-pb-1");
  add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1);
  add_ev(EV_SET_DONE, "watch-pb-1", NULL, 1, 0, SIDE_NONE, 2);  // B1, before the phone had ids
  core_outbox_settle(FP, &H, 2);
  plan_with("watch-pb-1", 2, 2);
  CHECK(H.last_wid == core_fnv("watch-pb-1") && H.last_key == core_row_key(&P.workout, 1, 0));
  strcpy(P.workout.entries[0].sets[0].sid, "p0-0"); strcpy(P.workout.entries[0].sets[1].sid, "p0-1");
  strcpy(P.workout.entries[1].sets[0].sid, "p1-0"); strcpy(P.workout.entries[1].sets[1].sid, "p1-1");
  uint32_t place = H.last_key;
  fake_fail_key = KEY_OUTBOX;  // the anchor's move can't write: nothing is let go of (T10 r2 R5)
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == -1);
  CHECK(H.last_key == place && H.first == 0);
  core_outbox_confirm(FP, &H, &P, &S);
  CHECK(S.adopted == core_fnv("watch-pb-1"));
  CHECK(H.last_key == core_fnv("p1-0") && H.last_wid == core_fnv("watch-pb-1"));
  CoreOutboxHeader d;
  CHECK(core_outbox_load(FP, &d) && d.last_key == core_fnv("p1-0"));
}

// A plan pointer that reads but holds no valid plan is no plan (else every reconcile fails and no sync
// can bring a new one); a pointer that does not read changes nothing (T10 r2 R4).
static bool no_own(const char *wid, CoreWorkout *out, void *ctx) { (void)wid; (void)out; (void)ctx; return false; }
TEST(malformed_plan_pointer_is_no_plan) {
  static uint8_t B2[CORE_PLAN_MAX];
  ob_new();
  memset(&S, 0, sizeof S);
  int live;
  uint32_t bad[2] = { 5, 100 };  // no such slot
  CHECK(FP->write(KEY_PLAN_PTR, bad, sizeof bad));
  plan_with("w1", 1, 1);
  CHECK(core_reconcile(FP, &H, &S, &P, &live, B2, sizeof B2, no_own, NULL, true));
  CHECK(P.pair == 0 && !core_live_running(live));
  plan_with("w1", 1, 1);
  fake_read_fail_key = KEY_PLAN_PTR;  // there, not read: nothing changes
  CHECK(!core_reconcile(FP, &H, &S, &P, &live, B2, sizeof B2, no_own, NULL, true));
  CHECK(P.pair == 7 && strcmp(P.workout.id, "w1") == 0);
  size_t n = load("plan-asleep.bin");  // a good pointer whose plan values do not read: the same
  CHECK(core_plan_store(FP, BUF, n, fake_there(KEY_PLAN_PTR)));
  uint32_t ptr[2];
  CHECK(FP->read(KEY_PLAN_PTR, ptr, sizeof ptr) == (int)sizeof ptr);
  fake_read_fail_key = ptr[0] ? KEY_SLOT_B : KEY_SLOT_A;
  CHECK(!core_reconcile(FP, &H, &S, &P, &live, B2, sizeof B2, no_own, NULL, true));
  CHECK(P.pair == 7 && strcmp(P.workout.id, "w1") == 0);
  ptr[1] += 1;  // a pointer one byte longer than its plan: the last value reads short, a damaged
  CHECK(FP->write(KEY_PLAN_PTR, ptr, sizeof ptr));  // record, not a busy bus: no plan (T10 r3 R4)
  CHECK(core_reconcile(FP, &H, &S, &P, &live, B2, sizeof B2, no_own, NULL, true));
  CHECK(P.pair == 0 && !core_live_running(live));
}

// Task 10a: the stored plan's length, read by the rules core_reconcile reads its pointer by. The SDK
// cannot tell an absent key from an unreadable one, so the caller says whether the key exists.
TEST(plan_len_read_rules) {
  ob_new();
  uint32_t len = 99;
  CHECK(core_plan_len(FP, false, &len) == 0);  // no pointer
  size_t n = load("plan-asleep.bin");
  CHECK(core_plan_store(FP, BUF, n, false));
  CHECK(core_plan_len(FP, true, &len) == 1 && len == n);
  fake_read_fail_key = KEY_PLAN_PTR;  // there, not read: defer
  CHECK(core_plan_len(FP, true, &len) == -1);
  fake_read_fail_key = KEY_PLAN_PTR;  // a failed read of a key that is not there: no pointer
  CHECK(core_plan_len(FP, false, &len) == 0);
  uint32_t bad[][2] = { { 2, 100 }, { 0, 0 }, { 1, CORE_PLAN_MAX + 1 } };  // slot, length 0, over the cap
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    CHECK(FP->write(KEY_PLAN_PTR, bad[i], sizeof bad[i]));
    CHECK(core_plan_len(FP, true, &len) == 0);
  }
  uint32_t shorty = 0;  // a pointer of the wrong size
  CHECK(FP->write(KEY_PLAN_PTR, &shorty, sizeof shorty));
  CHECK(core_plan_len(FP, true, &len) == 0);
}

// A buffer smaller than the pointer's plan defers: nothing changes (it is not "no plan"); an absent
// or malformed pointer with no buffer at all is no plan, as before.
TEST(reconcile_cap_below_the_pointer_defers) {
  static uint8_t B2[CORE_PLAN_MAX];
  ob_new();
  memset(&S, 0, sizeof S);
  int live;
  size_t n = load("plan-asleep.bin");
  CHECK(core_plan_store(FP, BUF, n, false));
  plan_with("w1", 1, 1);
  CoreSession before = S;
  int writes = fake_writes;
  CHECK(!core_reconcile(FP, &H, &S, &P, &live, B2, n - 1, no_own, NULL, true));
  CHECK(P.pair == 7 && strcmp(P.workout.id, "w1") == 0);
  CHECK(memcmp(&S, &before, sizeof S) == 0 && fake_writes == writes);
  CHECK(core_reconcile(FP, &H, &S, &P, &live, B2, n, no_own, NULL, true));  // sized right: read
  uint32_t big[2] = { 0, CORE_PLAN_MAX + 1 };  // malformed, no buffer: no plan
  CHECK(FP->write(KEY_PLAN_PTR, big, sizeof big));
  plan_with("w1", 1, 1);
  CHECK(core_reconcile(FP, &H, &S, &P, &live, NULL, 0, no_own, NULL, true));
  CHECK(P.pair == 0 && !core_live_running(live));
  CHECK(FP->remove(KEY_PLAN_PTR));  // absent, no buffer: no plan
  plan_with("w1", 1, 1);
  CHECK(core_reconcile(FP, &H, &S, &P, &live, NULL, 0, no_own, NULL, false));
  CHECK(P.pair == 0 && !core_live_running(live));
}

// A pointer that exists but does not read: storing a plan writes nothing, since the slot it would
// pick may be the one in use. A key that is not there: slot A, as before.
TEST(plan_store_refuses_an_unreadable_pointer) {
  ob_new();
  size_t n = load("plan-asleep.bin");
  CHECK(core_plan_store(FP, BUF, n, false));
  uint32_t ptr[2], after[2];
  CHECK(FP->read(KEY_PLAN_PTR, ptr, sizeof ptr) == (int)sizeof ptr);
  int writes = fake_writes;
  fake_read_fail_key = KEY_PLAN_PTR;
  CHECK(!core_plan_store(FP, BUF, n, true));
  CHECK(fake_writes == writes);
  CHECK(FP->read(KEY_PLAN_PTR, after, sizeof after) == (int)sizeof after && memcmp(ptr, after, sizeof ptr) == 0);
  fake_read_fail_key = KEY_PLAN_PTR;
  CHECK(!core_plan_install(FP, BUF, n, &P, true));  // install passes it on
  CHECK(fake_writes == writes);
  CHECK(FP->remove(KEY_PLAN_PTR));
  CHECK(core_plan_store(FP, BUF, n, false));
  CHECK(FP->read(KEY_PLAN_PTR, after, sizeof after) == (int)sizeof after && after[0] == 0);
  CHECK(!core_plan_store(FP, BUF, 0, true) && !core_plan_store(FP, BUF, CORE_SLOT_VALUES * 256 + 1, true));  // lengths a slot can't hold
}

// Another pairing: the old one's anchor goes, on both paths (review T10 R5).
TEST(new_pairing_drops_the_anchor) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_set(0, 0);
  core_outbox_settle(FP, &H, 1);
  CHECK(H.last_key != 0);
  CHECK(core_pair_heard(FP, &H, &S, 9) == PAIR_ADOPTED);
  CoreOutboxHeader d;
  CHECK(H.last_wid == 0 && H.last_key == 0 && H.last_seq == 0);
  CHECK(core_outbox_load(FP, &d) && d.last_wid == 0 && d.last_key == 0 && d.last_seq == 0);
  ob_new();
  memset(&S, 0, sizeof S);
  add_set(0, 0);
  add_set(0, 1);
  core_outbox_settle(FP, &H, 1);
  CHECK(core_pair_heard(FP, &H, &S, 9) == PAIR_ADOPTED);  // with events unsent too (Task 10b)
  CHECK(H.last_wid == 0 && H.last_key == 0 && H.last_seq == 0);
  CHECK(core_outbox_load(FP, &d) && d.last_wid == 0 && d.last_key == 0 && d.last_seq == 0);
}

// a header stored before the anchor existed (32 bytes) still loads, with no anchor
TEST(outbox_header_old_size_loads) {
  ob_new();
  CHECK(add_set(0, 0) == OB_OK && add_set(0, 1) == OB_OK);
  CHECK(CORE_OUTBOX_HEADER_V1 == 32 && sizeof(CoreOutboxHeader) == 44);
  CHECK(fake_write(KEY_OUTBOX, &H, CORE_OUTBOX_HEADER_V1));
  CoreOutboxHeader d;
  memset(&d, 0xff, sizeof d);
  CHECK(core_outbox_load(FP, &d) && same_header(&d, &H) && d.last_wid == 0 && d.last_key == 0 && d.last_seq == 0);
  CHECK(!fake_write(KEY_OUTBOX, &H, 36) || !core_outbox_load(FP, &d));  // any other size is not a header
}

// a session saved before sel_seq (208 bytes after its layout byte) still loads, with sel_seq 0
TEST(session_old_size_loads) {
  fake_reset();
  CHECK(CORE_SESSION_V1 == 208 && sizeof(CoreSession) == 216);  // 8-aligned (a uint64), as on ARM EABI
  CoreSession ss;
  memset(&ss, 0, sizeof ss);
  ss.sel_row = 77;
  ss.n_skips = 1;
  ss.skips[0] = 5;
  ss.sel_seq = 9;
  uint8_t buf[1 + sizeof ss];
  buf[0] = 1;
  memcpy(buf + 1, &ss, sizeof ss);
  CHECK(fake_write(KEY_SESSION, buf, 1 + CORE_SESSION_V1));
  CoreSession d;
  memset(&d, 0xff, sizeof d);
  CHECK(core_session_load(FP, &d) && d.sel_row == 77 && d.skips[0] == 5 && d.sel_seq == 0);
  CHECK(core_session_save(FP, &ss) && core_session_load(FP, &d) && d.sel_seq == 9);
  CHECK(fake_write(KEY_SESSION, buf, 100) && !core_session_load(FP, &d));
}

// --- Task 6: the exchange ---------------------------------------------------------------------------

static CoreLink LK;
static uint8_t ASM[CORE_PLAN_MAX];

static CoreMsg msg(uint32_t batch) {
  CoreMsg m;
  memset(&m, 0, sizeof m);
  m.has = MSG_BATCH;
  m.batch = batch;
  return m;
}
static int m_link(uint32_t batch, int link, uint32_t pair) {
  CoreMsg m = msg(batch);
  m.has |= MSG_LINK | MSG_PAIR;
  m.link = link;
  m.pair = pair;
  return core_link_on_message(&LK, &m);
}
static int m_part(uint32_t batch, int part, int parts, const uint8_t *b, size_t n) {
  CoreMsg m = msg(batch);
  m.has |= MSG_PART | MSG_PARTS | MSG_PLAN;
  m.part = part;
  m.parts = parts;
  m.plan = b;
  m.plan_len = n;
  return core_link_on_message(&LK, &m);
}
static int m_ack(uint32_t batch, const char *csv) {
  CoreMsg m = msg(batch);
  m.has |= MSG_ACK;
  m.ack = csv;
  return core_link_on_message(&LK, &m);
}
static int m_picked(uint32_t batch) {
  CoreMsg m = msg(batch);
  m.has |= MSG_PICKED;
  m.picked = 0;
  return core_link_on_message(&LK, &m);
}

static void link_new(void) {
  ob_new();
  memset(&S, 0, sizeof S);
  memset(&LK, 0, sizeof LK);
  LK.buf = ASM;
}

// A sync begun and answered with BUF[0..n) in one part.
static int assembled(size_t n, bool pick) {
  CHECK(pick ? core_link_begin_pick(&LK, &S, FP, &H, 100) : core_link_begin(&LK, &S, FP, &H, 100));
  CHECK(m_link(LK.batch, LINK_OK, 7) == LK_STATUS);
  return m_part(LK.batch, 0, 1, BUF, n);
}

TEST(link_begin_numbers_and_records) {
  link_new();
  for (int i = 0; i < 25; i++) CHECK(add_set(0, 0) == OB_OK);
  CHECK(core_outbox_settle(FP, &H, 2));
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  CHECK(LK.active && LK.batch == 1 && LK.kind == XCH_SYNC && LK.pair == 7 && LK.buf == ASM);
  CHECK(LK.sent_from == 2 && LK.sent_n == CORE_BATCH_MAX);
  CHECK(strcmp(LK.sent_ids[0], "pb-3") == 0 && strcmp(LK.sent_ids[CORE_BATCH_MAX - 1], "pb-m") == 0);  // 22 in base 36
  static CoreSession L;
  CHECK(core_session_load(FP, &L) && L.batch == 1);  // saved before anything is sent
  CHECK(!core_link_expired(&LK, 129) && core_link_expired(&LK, 130));
  CHECK(core_link_begin(&LK, &S, FP, &H, 200) && LK.batch == 2 && !LK.linked);
  core_link_cancel(&LK);
  CHECK(!LK.active && !core_link_expired(&LK, 1000));
}

TEST(link_begin_refused) {
  link_new();
  CHECK(add_set(0, 0) == OB_OK);
  fake_fail_once = fake_writes + 1;  // the session with the new number
  CHECK(!core_link_begin(&LK, &S, FP, &H, 100));
  CHECK(S.batch == 0 && !LK.active);
}

TEST(link_other_exchange_ignored) {
  link_new();
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  uint32_t b = LK.batch;
  CHECK(m_link(b + 1, LINK_OK, 7) == 0 && m_link(0, LINK_OK, 7) == 0 && !LK.linked);
  CoreMsg none;
  memset(&none, 0, sizeof none);
  none.has = MSG_LINK;  // no exchange number at all
  none.link = LINK_OK;
  CHECK(core_link_on_message(&LK, &none) == 0 && !LK.linked);
  CHECK(m_link(b, LINK_OK, 7) == LK_STATUS && LK.linked && LK.link == LINK_OK && LK.link_pair == 7);
  CHECK(m_link(b, LINK_AWAY, 7) == 0 && LK.link == LINK_OK);  // a status again: the first stands
}

TEST(link_status_that_ends) {
  link_new();
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  CHECK(m_link(LK.batch, LINK_AWAY, 0) == (LK_STATUS | LK_FAILED | LK_DONE) && !LK.active);
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  CHECK(m_link(LK.batch, LINK_UNPAIRED, 0) == (LK_STATUS | LK_DONE) && LK.link == LINK_UNPAIRED && !LK.active);
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  CHECK(m_link(LK.batch, LINK_OK, 9) == (LK_STATUS | LK_DONE) && LK.link_pair == 9 && !LK.active);  // nothing was posted
}

TEST(link_parts_assemble) {
  size_t n = load("plan-active.bin");
  link_new();
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  uint32_t b = LK.batch;
  CHECK(m_link(b, LINK_OK, 7) == LK_STATUS);
  CHECK(m_part(b, 0, 2, BUF, 700) == 0);
  CHECK(m_part(b, 0, 2, BUF, 700) == 0 && LK.next == 1 && LK.len == 700);  // again: ignored
  CHECK(m_part(b, 1, 2, BUF + 700, n - 700) == LK_PLAN_READY);
  CHECK(LK.len == n && memcmp(ASM, BUF, n) == 0 && LK.active);
  CHECK(core_link_plan_use(&LK, &H) == USE_INSTALL);
}

TEST(link_parts_refused) {
  static uint8_t BIG[CORE_PART_MAX + 1];
  const struct { int part, parts; size_t len; } bad[] = {
    { 1, 2, 10 }, { 0, CORE_PARTS_MAX + 1, 10 }, { 0, 0, 10 }, { 0, 2, CORE_PART_MAX + 1 }, { 0, 2, 0 }, { -1, 2, 10 },
  };
  for (int i = 0; i < (int)(sizeof bad / sizeof bad[0]); i++) {
    link_new();
    CHECK(core_link_begin(&LK, &S, FP, &H, 100));
    CHECK(m_link(LK.batch, LINK_OK, 7) == LK_STATUS);
    CHECK(m_part(LK.batch, bad[i].part, bad[i].parts, BIG, bad[i].len) == (LK_FAILED | LK_DONE));
    CHECK(!LK.active);
  }
  link_new();  // before the status
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  CHECK(m_part(LK.batch, 0, 1, BIG, 10) == (LK_FAILED | LK_DONE));
  link_new();  // the count changing midway
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_part(LK.batch, 0, 3, BIG, 10) == 0);
  CHECK(m_part(LK.batch, 1, 4, BIG, 10) == (LK_FAILED | LK_DONE));
  link_new();  // a gap
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_part(LK.batch, 0, 3, BIG, 10) == 0);
  CHECK(m_part(LK.batch, 2, 3, BIG, 10) == (LK_FAILED | LK_DONE));
  link_new();  // nowhere to put it
  LK.buf = NULL;
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_part(LK.batch, 0, 1, BIG, 10) == (LK_FAILED | LK_DONE));
  link_new();  // a sync answered as a pick, a pick as a sync
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_picked(LK.batch) == (LK_FAILED | LK_DONE));
  CHECK(core_link_begin_pick(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_ack(LK.batch, "") == (LK_FAILED | LK_DONE));
}

TEST(link_plan_use_cases) {
  size_t n = load("plan-active.bin");
  link_new();
  CHECK(assembled(n, false) == LK_PLAN_READY && core_link_plan_use(&LK, &H) == USE_INSTALL);
  BUF[1] |= PLAN_DEBUG;
  reseal(n);
  link_new();
  CHECK(assembled(n, false) == LK_PLAN_READY && core_link_plan_use(&LK, &H) == USE_DEBUG);
  n = load("plan-active.bin");
  BUF[2] = 9;  // another pairing
  reseal(n);
  link_new();
  CHECK(assembled(n, false) == LK_PLAN_READY && core_link_plan_use(&LK, &H) == USE_BAD);
  n = load("plan-active.bin");
  BUF[20] ^= 1;  // the checksum no longer holds
  link_new();
  CHECK(assembled(n, false) == LK_PLAN_READY && core_link_plan_use(&LK, &H) == USE_BAD);
  n = load("plan-null.bin");
  link_new();
  CHECK(assembled(n, false) == LK_PLAN_READY && core_link_plan_use(&LK, &H) == USE_KEEP);
  link_new();
  CHECK(assembled(n, true) == (LK_PLAN_READY | LK_DONE) && core_link_plan_use(&LK, &H) == USE_BAD);  // a pick needs a template
  n = load("plan-asleep.bin");
  link_new();
  CHECK(assembled(n, true) == (LK_PLAN_READY | LK_DONE) && core_link_plan_use(&LK, &H) == USE_TEMPLATE);
  link_new();
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_part(LK.batch, 0, 2, BUF, 300) == 0);
  CHECK(core_link_plan_use(&LK, &H) == USE_BAD);  // not all there
}

TEST(link_settle_prefix) {
  const struct { const char *csv; int n; } cases[] = {
    { "pb-1,pb-3", 1 }, { "", 0 }, { "pb-1,pb-2,pb-3,pb-9", 3 }, { "pb-10", 0 }, { "pb-1,pb-2", 2 }, { "pb-1,", 1 }, { "pb-2", 0 },
  };
  size_t n = load("plan-active.bin");
  for (int i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
    link_new();
    for (int k = 0; k < 3; k++) add_set(0, 0);
    CHECK(assembled(n, false) == LK_PLAN_READY);
    LK.plan_ok = true;
    CHECK(core_link_settle(&LK, &H, cases[i].csv) == cases[i].n);
    CHECK(!LK.active);
    CHECK(core_link_settle(&LK, &H, "pb-1") == 0);  // over
  }
  for (int i = 0; i < 3; i++) {  // the plan not taken; the pairing moved on; what was sent dealt with
    link_new();
    for (int k = 0; k < 3; k++) add_set(0, 0);
    CHECK(assembled(n, false) == LK_PLAN_READY);
    LK.plan_ok = i != 0;
    CoreOutboxHeader h = H;
    if (i == 1) h.pair = 9;
    if (i == 2) h.sent = h.end;
    CHECK(core_link_settle(&LK, &h, "pb-1") == 0);
  }
}

TEST(link_pick_answers) {
  size_t n = load("plan-asleep.bin");
  link_new();
  CHECK(core_link_begin_pick(&LK, &S, FP, &H, 100) && LK.kind == XCH_PICK && LK.sent_n == 0 && LK.pair == 7);
  CHECK(m_link(LK.batch, LINK_OK, 7) == LK_STATUS);
  CHECK(m_part(LK.batch, 0, 1, BUF, n) == (LK_PLAN_READY | LK_DONE));
  CHECK(m_ack(LK.batch, "") == 0);  // over
  CHECK(core_link_begin_pick(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_picked(LK.batch) == (LK_PICK_MISSING | LK_DONE) && !LK.active);
  CHECK(core_link_begin_pick(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_part(LK.batch, 0, 2, BUF, 300) == 0);
  core_link_cancel(&LK);  // Back
  CHECK(m_part(LK.batch, 1, 2, BUF + 300, n - 300) == 0 && LK.next == 1);
}

TEST(pick_take_template_only) {
  ob_new();
  memset(&S, 0, sizeof S);
  plan_with("w1", 1, 1);
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-1");
  size_t n = load("plan-other.bin");
  static CoreWorkout T;
  CHECK(core_plan_decode_template(BUF, n, &T) && T.name[0]);
  CHECK(core_pick_take(FP, &H, &S, &P, BUF, n));
  CHECK(strcmp(P.workout.id, "w1") == 0 && P.n_acked == 1 && strcmp(P.acked[0], "pb-1") == 0);
  CHECK(strcmp(P.template_.name, T.name) == 0);
  static uint8_t OUT[CORE_PLAN_MAX];
  CHECK(core_own_load(FP, "", OUT, sizeof OUT) == n && memcmp(OUT, BUF, n) == 0);
  size_t nn = load("plan-null.bin");  // no template in it
  CHECK(!core_pick_take(FP, &H, &S, &P, BUF, nn));
  CHECK(strcmp(P.template_.name, T.name) == 0);
}

TEST(pick_refused_while_own_runs) {
  ob_new();
  memset(&S, 0, sizeof S);
  CHECK(add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1) == OB_OK);
  plan_with("watch-pb-1", 1, 1);  // as the overlay leaves it: the own workout in the plan's place
  strcpy(P.template_.name, "Today");
  size_t n = load("plan-other.bin");
  CHECK(!core_pick_take(FP, &H, &S, &P, BUF, n));
  CHECK(strcmp(P.template_.name, "Today") == 0);
}

TEST(own_running_after_overlay) {
  ob_new();
  memset(&S, 0, sizeof S);
  CHECK(add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1) == OB_OK);
  plan_with("watch-pb-1", 1, 1);  // the overlay put the own workout in the plan's place
  char wid[CORE_WID_LEN];
  CHECK(core_own_running(FP, &H, &P, &S, wid) && strcmp(wid, "watch-pb-1") == 0);
}

TEST(plan_install_keeps_plan_on_failure) {
  size_t n = load("plan-active.bin");
  fake_reset();
  plan_with("w0", 1, 1);
  BUF[20] ^= 1;
  CHECK(!core_plan_install(FP, BUF, n, &P, fake_there(KEY_PLAN_PTR)));
  CHECK(strcmp(P.workout.id, "w0") == 0 && fake_writes == 0);  // checked before anything is written
  BUF[20] ^= 1;
  fake_cut_at = 1;
  CHECK(!core_plan_install(FP, BUF, n, &P, fake_there(KEY_PLAN_PTR)));
  CHECK(strcmp(P.workout.id, "w0") == 0);
  fake_cut_at = 0;
  CHECK(core_plan_install(FP, BUF, n, &P, fake_there(KEY_PLAN_PTR)));
  CHECK(strcmp(P.workout.id, "w1") == 0);
  static uint8_t OUT[CORE_PLAN_MAX];
  CHECK(core_plan_load(FP, OUT, sizeof OUT) == n);
}


TEST(link_last_part_again_after_buffer_freed) {
  size_t n = load("plan-active.bin");
  link_new();
  CHECK(add_set(0, 0) == OB_OK);  // pb-1
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_part(LK.batch, 0, 2, BUF, 700) == 0);
  CHECK(m_part(LK.batch, 1, 2, BUF + 700, n - 700) == LK_PLAN_READY);
  LK.buf = NULL;  // the app took the plan and freed the buffer
  LK.plan_ok = true;
  CHECK(m_part(LK.batch, 1, 2, BUF + 700, n - 700) == 0 && LK.active);  // sent again: ignored
  CHECK(m_part(LK.batch, 0, 2, BUF, 700) == 0 && LK.active);
  CHECK(m_ack(LK.batch, "pb-1") == LK_ACK);
  CHECK(core_link_settle(&LK, &H, "pb-1") == 1);
}

TEST(link_part_past_the_count_fails) {
  size_t n = load("plan-active.bin");
  link_new();
  CHECK(core_link_begin(&LK, &S, FP, &H, 100));
  m_link(LK.batch, LINK_OK, 7);
  CHECK(m_part(LK.batch, 0, 1, BUF, n) == LK_PLAN_READY);
  CHECK(m_part(LK.batch, 1, 1, BUF, 10) == (LK_FAILED | LK_DONE));  // no part 1 of 1: nothing written
  CHECK(LK.len == n);
}

TEST(link_use_and_settle_follow_pairing) {
  size_t n = load("plan-active.bin");
  {
    link_new();
    for (int k = 0; k < 2; k++) add_set(0, 0);
    CHECK(assembled(n, false) == LK_PLAN_READY);
    CHECK(core_link_plan_use(&LK, &H) == USE_INSTALL);
    H.pair = 9;  // the watch took another pairing meanwhile
    CHECK(core_link_plan_use(&LK, &H) == USE_BAD);
    LK.plan_ok = true;
    CHECK(core_link_settle(&LK, &H, "pb-1,pb-2") == 0);
  }
  n = load("plan-asleep.bin");
  link_new();
  CHECK(assembled(n, true) == (LK_PLAN_READY | LK_DONE));
  H.pair = 9;
  CHECK(core_link_plan_use(&LK, &H) == USE_BAD);
}

TEST(events_ms_in_range) {
  plan_with("w1", 1, 1);
  CoreEvent ev;
  core_make_set_event(&ev, &P.workout, 0, 0, SIDE_NONE, 100, 5, 0, HAS_W | HAS_R, 1800000000u, 1000, 0, 0);
  CHECK(ev.ms == 999);
  core_make_start_event(&ev, "w1", "r-a", 1800000000u, 65535);
  CHECK(ev.ms == 999);
  core_make_end_event(&ev, EV_FINISH, "w1", 1800000000u, 1000);
  CHECK(ev.ms == 999);
}

TEST(decode_refuses_replay_marks) {
  size_t n = load("plan-active.bin");
  size_t at = 0;
  for (size_t i = 0; i + 3 < n; i++)
    if (BUF[i] == 2 && BUF[i + 1] == 's' && BUF[i + 2] == '1') { at = i + 3 + 8; break; }  // set s1: sid, u64 at, flags
  CHECK(at > 0 && core_plan_decode(BUF, n, &P));
  BUF[at] |= SET_MINE;
  reseal(n);
  CHECK(!core_plan_decode(BUF, n, &P));
}

TEST(confirm_says_when_a_write_failed) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_ev(EV_SET_DONE, "w1", NULL, 0, 0, 0, 1);  // pb-1
  plan_with("w1", 1, 1);
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-1");
  fake_fail_key = KEY_EVENTS + 0;  // marking it
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == -1);
  CHECK(ev_at(0)->confirmed == 0);
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
}

TEST(confirm_saves_ring_before_letting_go) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_ev(EV_FINISH, "A", NULL, 0, 0, 0, 1);  // pb-1
  core_outbox_settle(FP, &H, 1);
  fake_fail_key = KEY_SESSION;
  CHECK(core_note_ends(&S, FP, &H) && !core_session_save(FP, &S));  // launch noted it; the save failed
  plan_with("B", 1, 1);
  P.n_acked = 1;
  strcpy(P.acked[0], "pb-1");
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 1);
  CHECK(H.first == 1);  // let go of
  static CoreSession L;
  CHECK(core_session_load(FP, &L) && core_is_ended(&L, NULL, "A"));  // only after the ring was stored
}

TEST(discarded_start_goes_to_ring) {
  ob_new();
  memset(&S, 0, sizeof S);
  add_ev(EV_START, "watch-pb-1", NULL, 0, 0, 0, 1);
  memset(&P, 0, sizeof P);
  P.pair = 7;
  P.n_discarded = 1;
  strcpy(P.discarded[0], "watch-pb-1");
  CHECK(core_outbox_confirm(FP, &H, &P, &S) >= 0);
  CHECK(core_is_ended(&S, NULL, "watch-pb-1"));
  static CoreSession L;
  CHECK(core_session_load(FP, &L) && core_is_ended(&L, NULL, "watch-pb-1"));
}

static int add_side(int side, uint32_t at, int r) {
  CoreEvent ev;
  memset(&ev, 0, sizeof ev);
  ev.type = EV_SET_DONE;
  strcpy(ev.wid, "w1");
  strcpy(ev.ex_id, "ex0");
  ev.side = (uint8_t)side;
  ev.at = at;
  ev.has = HAS_R;
  ev.r = (int16_t)r;
  return core_outbox_append(FP, &H, &ev);
}

TEST(replay_same_side_twice_follows_the_last) {
  ob_new();
  memset(&S, 0, sizeof S);
  plan_with("w1", 1, 1);
  CoreSet *s = &P.workout.entries[0].sets[0];
  s->flags = SET_SIDES | SET_R_DONE;  // the phone did R at 300 s; L open
  s->rr = 9;
  s->at = 300000;
  CHECK(add_side(SIDE_L, 100, 5) == OB_OK);
  CHECK(add_side(SIDE_L, 200, 7) == OB_OK);  // the watch's L again, edited
  CHECK(core_overlay(&P, FP, &H, &S, NULL, NULL) == LIVE_PHONE);
  CHECK(s->rl == 7 && s->rr == 9 && (s->flags & SET_DONE) && s->at == 300000);
}

TEST(side_event_on_plain_row_is_no_evidence) {
  ob_new();
  memset(&S, 0, sizeof S);
  CHECK(add_side(SIDE_L, 100, 5) == OB_OK);
  core_outbox_settle(FP, &H, 1);
  plan_with("w1", 1, 1);
  P.workout.entries[0].sets[0].flags = SET_DONE;  // a plain row now, done, no stamp
  CHECK(core_outbox_confirm(FP, &H, &P, &S) == 0);  // the overlay would not apply it either
  CHECK(ev_at(0)->confirmed == 0);
}

// review T8 R10 ruling: the phone keeps no seconds per side, so a timed per-side row keeps the
// seconds held on the row itself, on the tick and on replay alike.
TEST(side_tick_keeps_seconds) {
  CoreWorkout W;
  memset(&W, 0, sizeof W);
  W.n_entries = 1;
  W.entries[0].mode = MODE_TIME;
  W.entries[0].n_sets = 1;
  W.entries[0].sets[0].flags = SET_SIDES;
  W.entries[0].sets[0].sec = 30;
  core_tick(&W, 0, 0, SIDE_L, 0, 0, 42, HAS_SEC, 1000);
  CHECK(W.entries[0].sets[0].sec == 42 && (W.entries[0].sets[0].flags & SET_L_DONE));
}


// --- Rest (Task 9): the session's rest, the phone's followed by its stamp, the end once.

#define NOW 1800000000u
#define NOW_MS ((uint64_t)NOW * 1000)
// Workout "w-1" running on the watch, its session; the phone's rest as the plan carries it.
static void rest_setup(void) {
  make(2, 3);
  snprintf(W.id, sizeof W.id, "w-1");
  S.wid_hash = core_fnv("w-1");
  S.rest_gen = 5;
  S.wakeup_id = 77;
}
static void phone_rest(int state, uint64_t end_ms, uint16_t left, uint64_t at_ms) {
  W.rest_state = (uint8_t)state;
  W.phone_rest_end_ms = end_ms;
  W.phone_rest_total_s = 90;
  W.phone_rest_left_s = left;
  W.rest_at_ms = at_ms;
}

TEST(echo_of_own_rest_not_followed) {
  rest_setup();
  uint64_t tick = NOW_MS - 2000;
  core_rest_set(&S, tick + 90000, 90, tick);  // the watch's own rest, from its tick
  CHECK(core_rest_running(&S) && S.rest_end == NOW + 88 && S.rest_changed_ms == tick && S.rest_gen == 6);
  CHECK(S.wakeup_id == -1);
  phone_rest(REST_RUNNING, tick + 90500, 0, tick);  // the phone's rest for that tick, stamped with it
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_NONE);
  CHECK(S.rest_end == NOW + 88 && S.rest_gen == 6);
}

TEST(skip_then_old_phone_rest_not_followed) {
  rest_setup();
  uint64_t tick = NOW_MS - 5000;
  core_rest_set(&S, tick + 90000, 90, tick);
  core_rest_clear(&S, NOW_MS - 1000);  // Skip on the watch
  CHECK(!core_rest_running(&S) && S.rest_changed_ms == NOW_MS - 1000);
  phone_rest(REST_RUNNING, tick + 90000, 0, tick);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_NONE);
  CHECK(!core_rest_running(&S));
}

TEST(newer_phone_change_followed) {
  rest_setup();
  uint64_t tick = NOW_MS - 20000;
  core_rest_set(&S, tick + 90000, 90, tick);
  phone_rest(REST_RUNNING, NOW_MS + 120000, 0, NOW_MS - 10000);  // moved on the phone since
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_RUN);
  CHECK(S.rest_end == NOW + 120 && S.rest_total == 90 && S.rest_changed_ms == NOW_MS - 10000);
  CHECK(S.rest_gen == 7 && S.wakeup_id == -1);
}

TEST(paused_phone_rest_followed) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 60000, 90, NOW_MS - 30000);
  phone_rest(REST_PAUSED, 0, 42, NOW_MS - 1000);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_PAUSE);
  CHECK(core_rest_paused(&S) && !core_rest_running(&S) && S.rest_left == 42);
  CHECK(S.rest_changed_ms == NOW_MS - 1000 && S.rest_gen == 7);
  // resumed on the phone: running again
  phone_rest(REST_RUNNING, NOW_MS + 42000, 0, NOW_MS + 500);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 1000) == FOLLOW_RUN);
  CHECK(core_rest_running(&S) && !core_rest_paused(&S) && S.rest_end == NOW + 42);
}

TEST(phone_ended_rest_ends_ours) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 60000, 90, NOW_MS - 30000);
  phone_rest(REST_NONE, 0, 0, NOW_MS - 1000);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_END);
  CHECK(!core_rest_running(&S) && !core_rest_paused(&S) && S.rest_changed_ms == NOW_MS - 1000);
  // none on either side, a newer stamp: taken, nothing to end
  phone_rest(REST_NONE, 0, 0, NOW_MS);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_NONE);
  CHECK(S.rest_changed_ms == NOW_MS);
}

TEST(no_restAt_only_when_none) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 60000, 90, NOW_MS - 30000);
  phone_rest(REST_RUNNING, NOW_MS + 30000, 0, 0);  // an older phone: no restAt
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_NONE);
  CHECK(S.rest_end == NOW + 60);
  core_rest_clear(&S, 0);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_RUN);
  CHECK(S.rest_end == NOW + 30);
}

TEST(switch_clears_stamp) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 60000, 90, NOW_MS - 30000);
  int32_t gen = (int32_t)S.rest_gen;
  S.wakeup_id = 12;
  core_session_for(&S, "w-2");
  CHECK(!core_rest_running(&S) && S.rest_changed_ms == 0 && S.rest_end == 0);
  CHECK((int32_t)S.rest_gen == gen && S.wakeup_id == 12);  // the app cancels that alarm
}

TEST(stale_cookie_ignored) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 10000, 90, NOW_MS - 30000);
  int32_t gen = (int32_t)S.rest_gen;
  CHECK(!core_rest_expire(&S, &W, LIVE_OWN, gen - 1, NOW + 20));
  CHECK(core_rest_running(&S));
}

TEST(expiry_consumes_once) {
  for (int order = 0; order < 2; order++) {  // the timer first, then the wakeup; and the other way
    rest_setup();
    core_rest_set(&S, NOW_MS + 10000, 90, NOW_MS - 30000);
    int32_t gen = (int32_t)S.rest_gen;
    CHECK(!core_rest_expire(&S, &W, LIVE_OWN, gen, NOW + 9));  // not due yet
    CHECK(core_rest_expire(&S, &W, LIVE_OWN, gen, NOW + 10 + order));
    CHECK(!core_rest_running(&S) && (int32_t)S.rest_gen == gen + 1 && S.wakeup_id == -1);
    CHECK(S.rest_changed_ms == NOW_MS - 30000);  // an end is not a change of the owner's
    CHECK(!core_rest_expire(&S, &W, LIVE_OWN, gen, NOW + 11));
    CHECK(!core_rest_expire(&S, &W, LIVE_OWN, gen + 1, NOW + 11));
  }
}

TEST(expired_phone_rest_not_followed) {
  rest_setup();
  phone_rest(REST_RUNNING, NOW_MS - 1, 0, NOW_MS - 50000);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_NONE);
  CHECK(!core_rest_running(&S) && S.rest_changed_ms == 0);
}

TEST(expire_ignores_other_workout) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 10000, 90, NOW_MS - 30000);
  int32_t gen = (int32_t)S.rest_gen;
  CHECK(!core_rest_expire(&S, &W, LIVE_OVER, gen, NOW + 20));  // finished, the same id
  CHECK(!core_rest_expire(&S, &W, LIVE_NONE, gen, NOW + 20));
  snprintf(W.id, sizeof W.id, "w-2");
  CHECK(!core_rest_expire(&S, &W, LIVE_PHONE, gen, NOW + 20));
  CHECK(!core_rest_owned(&S, &W, LIVE_PHONE));
  snprintf(W.id, sizeof W.id, "w-1");
  CHECK(core_rest_owned(&S, &W, LIVE_PHONE));
}

TEST(restore_after_rest_end_goes_to_set) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 10000, 90, NOW_MS - 30000);
  CHECK(!core_resume_in_rest(&S, &W, LIVE_OWN, NOW + 10));
  CHECK(!core_resume_in_rest(&S, &W, LIVE_OVER, NOW));
}

TEST(restore_during_rest_stays) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 10000, 90, NOW_MS - 30000);
  CHECK(core_resume_in_rest(&S, &W, LIVE_OWN, NOW + 9));
  phone_rest(REST_PAUSED, 0, 30, NOW_MS);
  core_rest_follow(&W, LIVE_OWN, &S, NOW_MS);
  CHECK(core_resume_in_rest(&S, &W, LIVE_OWN, NOW + 500));  // paused: no end
}

TEST(rest_end_rounds_up) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 30300, 30, NOW_MS);
  CHECK(S.rest_end == NOW + 31);  // never early
  core_rest_set(&S, NOW_MS + 30000, 30, NOW_MS);
  CHECK(S.rest_end == NOW + 30);
  core_rest_clear(&S, 0);
  phone_rest(REST_RUNNING, NOW_MS + 300, 0, NOW_MS + 10);  // 300 ms ahead: still a rest
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_RUN);
  CHECK(S.rest_end == NOW + 1);
}

TEST(rest_plus_minus_15) {
  rest_setup();
  core_rest_set(&S, NOW_MS + 40000, 40, NOW_MS);
  uint32_t gen = S.rest_gen;
  CHECK(!core_rest_add(&S, 15, NOW, NOW_MS + 1));
  CHECK(S.rest_end == NOW + 55 && S.rest_gen == gen + 1 && S.rest_changed_ms == NOW_MS + 1 && S.rest_total == 55);
  CHECK(!core_rest_add(&S, -15, NOW + 24, NOW_MS + 24000));
  CHECK(S.rest_end == NOW + 40);
  CHECK(!core_rest_add(&S, -15, NOW + 24, NOW_MS + 24000));  // 16 s left: down to 1
  CHECK(S.rest_end == NOW + 25);
  core_rest_set(&S, NOW_MS + 40000, 40, NOW_MS + 25000);
  CHECK(core_rest_add(&S, -15, NOW + 25, NOW_MS + 25002));  // exactly 15 s left: a skip
  CHECK(!core_rest_running(&S) && S.rest_changed_ms == NOW_MS + 25002);
  CHECK(!core_rest_add(&S, 15, NOW + 25, NOW_MS + 25003));  // no rest: nothing
  CHECK(!core_rest_running(&S) && S.rest_changed_ms == NOW_MS + 25002);
}

TEST(same_snapshot_twice_followed_once) {
  rest_setup();
  phone_rest(REST_RUNNING, NOW_MS + 60000, 0, NOW_MS - 1000);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_RUN);
  uint32_t gen = S.rest_gen;
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 15000) == FOLLOW_NONE);
  CHECK(S.rest_gen == gen);
}

TEST(follow_needs_its_workout_running) {
  rest_setup();
  phone_rest(REST_RUNNING, NOW_MS + 60000, 0, NOW_MS - 1000);
  CHECK(core_rest_follow(&W, LIVE_OVER, &S, NOW_MS) == FOLLOW_NONE);  // a Finish replayed, same id
  snprintf(W.id, sizeof W.id, "w-2");
  CHECK(core_rest_follow(&W, LIVE_PHONE, &S, NOW_MS) == FOLLOW_NONE);
  CHECK(!core_rest_running(&S) && S.rest_changed_ms == 0);
}

// A phone whose clock runs ahead: once its rest is followed, the watch's own changes still count as
// newer, or each plan would bring the same phone rest back over them (emulator run, Task 9).
TEST(own_change_after_a_phone_stamp_ahead_stays_newer) {
  rest_setup();
  phone_rest(REST_RUNNING, NOW_MS + 120000, 0, NOW_MS + 60000);  // stamped a minute ahead of us
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS) == FOLLOW_RUN);
  CHECK(!core_rest_add(&S, 15, NOW, NOW_MS + 1000));
  CHECK(S.rest_changed_ms > NOW_MS + 60000);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 2000) == FOLLOW_NONE);
  core_rest_clear(&S, NOW_MS + 3000);  // Skip
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 4000) == FOLLOW_NONE && !core_rest_running(&S));
  core_rest_set(&S, NOW_MS + 90000, 90, NOW_MS + 5000);  // a set's own rest
  CHECK(S.rest_changed_ms > NOW_MS + 60000);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 6000) == FOLLOW_NONE && S.rest_end == NOW + 90);
  phone_rest(REST_PAUSED, 0, 30, S.rest_changed_ms + 1);  // a genuine phone change after it: followed
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 7000) == FOLLOW_PAUSE);
}

// A restAt more than 5 minutes past the watch's clock: the two clocks disagree, so its order cannot be
// trusted; it is not followed at all and its stamp is never taken (review T9 N1, round 2: under the
// older phone's rule a Skip would be undone by the same snapshot again).
TEST(phone_stamp_far_ahead_counts_as_none) {
  rest_setup();
  uint64_t far = NOW_MS + 30ull * 86400000;
  core_rest_set(&S, NOW_MS + 90000, 90, NOW_MS);  // the watch's own
  phone_rest(REST_PAUSED, 0, 30, far);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 1000) == FOLLOW_NONE);
  CHECK(core_rest_running(&S) && S.rest_changed_ms == NOW_MS);
  core_rest_clear(&S, NOW_MS + 2000);  // a Skip; the same running phone rest again: still not taken
  phone_rest(REST_RUNNING, NOW_MS + 60000, 0, far);
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 3000) == FOLLOW_NONE);
  CHECK(!core_rest_running(&S) && S.rest_changed_ms == NOW_MS + 2000);
  phone_rest(REST_PAUSED, 0, 30, NOW_MS + 4000);  // the phone's clock put right: its next change counts
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 5000) == FOLLOW_PAUSE);
  phone_rest(REST_PAUSED, 0, 20, NOW_MS + 5000 + CORE_REST_AHEAD_MS);  // exactly at the bound: trusted
  CHECK(core_rest_follow(&W, LIVE_OWN, &S, NOW_MS + 5000) == FOLLOW_PAUSE && S.rest_left == 20);
}

TEST(rest_after_rules) {
  make(3, 2);
  W.rest_s = 90;
  W.entries[0].rest_s = 60;
  CHECK(core_rest_after(&W, 0, 0, true) == 60);   // the finished exercise's own
  CHECK(core_rest_after(&W, 1, 2, true) == 90);   // else the workout's
  CHECK(core_rest_after(&W, 0, 1, false) == 0);   // core_next says none (a side, a superset turn)
  CHECK(core_rest_after(&W, 1, 3, true) == 0);    // nothing follows: Finish
  W.rest_s = 0;
  CHECK(core_rest_after(&W, 1, 2, true) == 0);    // the phone's timer Off, no exercise rest
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);  // a crash still shows the results before it
  RUN(set_index_first_open);
  RUN(echo_of_own_rest_not_followed);
  RUN(skip_then_old_phone_rest_not_followed);
  RUN(newer_phone_change_followed);
  RUN(paused_phone_rest_followed);
  RUN(phone_ended_rest_ends_ours);
  RUN(no_restAt_only_when_none);
  RUN(switch_clears_stamp);
  RUN(stale_cookie_ignored);
  RUN(expiry_consumes_once);
  RUN(expired_phone_rest_not_followed);
  RUN(expire_ignores_other_workout);
  RUN(restore_after_rest_end_goes_to_set);
  RUN(restore_during_rest_stays);
  RUN(rest_end_rounds_up);
  RUN(rest_plus_minus_15);
  RUN(same_snapshot_twice_followed_once);
  RUN(follow_needs_its_workout_running);
  RUN(rest_after_rules);
  RUN(own_change_after_a_phone_stamp_ahead_stays_newer);
  RUN(phone_stamp_far_ahead_counts_as_none);
  RUN(set_index_skips_skipped);
  RUN(skip_follows_sid_after_reorder);
  RUN(next_same_exercise_then_rest);
  RUN(next_per_side_no_rest);
  RUN(next_superset_turn);
  RUN(partner_in_superset);
  RUN(partner_none_outside_group);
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
  RUN(step_extremes_no_overflow);
  RUN(side_reps_sum_wide);
  RUN(side_tick_done_from_both_sides);
  RUN(summary_cut_counts_wide);
  RUN(set_event_values_the_page_takes);
  RUN(plan_decode_active);
  RUN(plan_decode_asleep);
  RUN(plan_decode_paused);
  RUN(plan_decode_rejects);
  RUN(decode_template_only);
  RUN(decode_rejects_embedded_nul);
  RUN(decode_cut_counts_wide);
  RUN(append_full_refuses_set_keeps_finish);
  RUN(append_reclaims_confirmed_first);
  RUN(append_never_drops_live_start);
  RUN(append_failed_write_changes_nothing);
  RUN(append_after_failed_header_keeps_old_event);
  RUN(counts_row_once_and_lifecycle);
  RUN(confirm_by_acked_persists);
  RUN(confirm_by_side_stamp);
  RUN(confirm_not_by_order);
  RUN(confirm_unsent_by_acked_keeps_it_queued);
  RUN(confirm_ignores_other_pairing);
  RUN(adoption_of_unsent_start);
  RUN(adoption_saved_before_start_marked);
  RUN(note_ends_from_outbox);
  RUN(finish_kept_ended_after_confirm);
  RUN(overlay_other_pairing_unused);
  RUN(replay_side_keeps_phone_side);
  RUN(own_store_needs_the_pointer_gone);
  RUN(own_running_names_open_start);
  RUN(full_ring_frees_one_slot_first);
  RUN(repair_drops_unsent_events);
  RUN(repair_saves_the_ended_ring_first);
  RUN(repair_refuses_an_unreadable_event);
  RUN(session_prompt_byte_ignored_on_load);
  RUN(end_event_ends_only_its_workout);
  RUN(ended_workout_not_revived);
  RUN(session_one_value_roundtrip);
  RUN(session_for_other_workout_starts_over);
  RUN(adopt_keys_moves_skips_to_sids);
  RUN(own_store_tied_to_wid);
  RUN(plan_store_ab_survives_cut);
  RUN(plan_store_writes_only_changed_values);
  RUN(transition_cases);
  RUN(finished_ring_keeps_five);
  RUN(anchor_written_with_the_event);
  RUN(outbox_header_old_size_loads);
  RUN(anchor_moves_to_the_phones_set_id);
  RUN(new_pairing_drops_the_anchor);
  RUN(malformed_plan_pointer_is_no_plan);
  RUN(plan_len_read_rules);
  RUN(reconcile_cap_below_the_pointer_defers);
  RUN(plan_store_refuses_an_unreadable_pointer);
  RUN(session_old_size_loads);
  RUN(link_begin_numbers_and_records);
  RUN(link_begin_refused);
  RUN(link_other_exchange_ignored);
  RUN(link_status_that_ends);
  RUN(link_parts_assemble);
  RUN(link_parts_refused);
  RUN(link_plan_use_cases);
  RUN(link_settle_prefix);
  RUN(link_pick_answers);
  RUN(pick_take_template_only);
  RUN(pick_refused_while_own_runs);
  RUN(own_running_after_overlay);
  RUN(plan_install_keeps_plan_on_failure);
  RUN(link_last_part_again_after_buffer_freed);
  RUN(link_part_past_the_count_fails);
  RUN(link_use_and_settle_follow_pairing);
  RUN(events_ms_in_range);
  RUN(decode_refuses_replay_marks);
  RUN(confirm_says_when_a_write_failed);
  RUN(confirm_saves_ring_before_letting_go);
  RUN(discarded_start_goes_to_ring);
  RUN(replay_same_side_twice_follows_the_last);
  RUN(side_event_on_plain_row_is_no_evidence);
  RUN(side_tick_keeps_seconds);
  printf("%d failed\n", failures);
  return failures;
}

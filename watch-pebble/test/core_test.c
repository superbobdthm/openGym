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
  printf("%d failed\n", failures);
  return failures;
}

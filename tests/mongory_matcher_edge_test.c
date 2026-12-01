#include <math.h>
#include <stdio.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include <unity.h>
#include <mongory-core.h>
#include "../src/foundations/config_private.h"
#include "../src/matchers/composite_matcher.h"
#include "../src/matchers/matcher_traversable.h"
#include "test_helper.h"

static mongory_memory_pool *g_pool = NULL;
static mongory_regex_func g_saved_regex_func = NULL;

void setUp(void) {
  mongory_init();
  g_saved_regex_func = mongory_internal_regex_adapter.match_func;
  g_pool = mongory_memory_pool_new();
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);
  mongory_max_nodes_set(MONGORY_DEFAULT_MAX_NODES);
}

void tearDown(void) {
  mongory_regex_func_set(g_saved_regex_func);
  mongory_matcher_trace_result_colorful_set(false);
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);
  mongory_max_nodes_set(MONGORY_DEFAULT_MAX_NODES);
  if (g_pool) {
    g_pool->free(g_pool);
    g_pool = NULL;
  }
  mongory_cleanup();
}

// ============================================================================
// 1. explain, trace, print_trace, colorful, dotted keys & $nor
// ============================================================================

#if !defined(_WIN32)
static void capture_stdout_begin(int *saved_fd, FILE **tmp_out) {
  fflush(stdout);
  *saved_fd = dup(fileno(stdout));
  *tmp_out = tmpfile();
  if (*tmp_out && *saved_fd >= 0) {
    dup2(fileno(*tmp_out), fileno(stdout));
  }
}

static void capture_stdout_end(int saved_fd, FILE *tmp_out, char *buf, size_t buf_size) {
  buf[0] = '\0';
  fflush(stdout);
  if (saved_fd >= 0) {
    dup2(saved_fd, fileno(stdout));
    close(saved_fd);
  }
  if (tmp_out) {
    rewind(tmp_out);
    size_t n = fread(buf, 1, buf_size - 1, tmp_out);
    buf[n] = '\0';
    fclose(tmp_out);
  }
}
#endif

void test_explain_trace_print_dotted_keys_and_nor(void) {
  mongory_memory_pool *pool = g_pool;

  mongory_value *cond = MG_TABLE_WRAP(pool, 5,
    "user.age", MG_TABLE_WRAP(pool, 1, "$gte", mongory_value_wrap_i(pool, 18)),
    "user.name", mongory_value_wrap_s(pool, "Alice"),
    "meta\\.key", mongory_value_wrap_b(pool, true),
    "tags", MG_TABLE_WRAP(pool, 2, "$size", mongory_value_wrap_i(pool, 2), "$elemMatch", MG_TABLE_WRAP(pool, 1, "$eq", mongory_value_wrap_s(pool, "go"))),
    "$nor", MG_ARRAY_WRAP(pool, 2,
      MG_TABLE_WRAP(pool, 1, "banned", mongory_value_wrap_b(pool, true)),
      MG_TABLE_WRAP(pool, 1, "role", mongory_value_wrap_s(pool, "guest"))
    )
  );
  mongory_matcher *m = mongory_matcher_new(pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(m);

#if !defined(_WIN32)
  int saved_fd = -1;
  FILE *tmp_out = NULL;
  char explain_buf[2048];
  capture_stdout_begin(&saved_fd, &tmp_out);
  mongory_matcher_explain(m, pool);
  capture_stdout_end(saved_fd, tmp_out, explain_buf, sizeof(explain_buf));
  TEST_ASSERT_NULL(pool->error);
  TEST_ASSERT_NOT_NULL(strstr(explain_buf, "And:"));
  TEST_ASSERT_NOT_NULL(strstr(explain_buf, "Field:"));
#else
  mongory_matcher_explain(m, pool);
  TEST_ASSERT_NULL(pool->error);
#endif

  mongory_memory_pool *rec_pool = mongory_memory_pool_new();
  mongory_value *pass_rec = MG_TABLE_WRAP(rec_pool, 5,
    "user", MG_TABLE_WRAP(rec_pool, 2, "age", mongory_value_wrap_i(rec_pool, 25), "name", mongory_value_wrap_s(rec_pool, "Alice")),
    "meta.key", mongory_value_wrap_b(rec_pool, true),
    "tags", MG_ARRAY_WRAP(rec_pool, 2, mongory_value_wrap_s(rec_pool, "go"), mongory_value_wrap_s(rec_pool, "c")),
    "banned", mongory_value_wrap_b(rec_pool, false),
    "role", mongory_value_wrap_s(rec_pool, "admin")
  );
  mongory_value *fail_rec = MG_TABLE_WRAP(rec_pool, 2,
    "user", MG_TABLE_WRAP(rec_pool, 1, "age", mongory_value_wrap_i(rec_pool, 10)),
    "banned", mongory_value_wrap_b(rec_pool, true)
  );

  mongory_matcher_trace_result_colorful_set(false);
  TEST_ASSERT_TRUE(mongory_matcher_trace(m, pass_rec));
  TEST_ASSERT_FALSE(mongory_matcher_trace(m, fail_rec));

  mongory_matcher_trace_result_colorful_set(true);
  TEST_ASSERT_TRUE(mongory_matcher_trace(m, pass_rec));
  TEST_ASSERT_FALSE(mongory_matcher_trace(m, fail_rec));

  mongory_matcher_enable_trace(m, rec_pool);
  TEST_ASSERT_TRUE(mongory_matcher_match(m, pass_rec));
#if !defined(_WIN32)
  saved_fd = -1;
  tmp_out = NULL;
  char trace_buf[4096];
  capture_stdout_begin(&saved_fd, &tmp_out);
  mongory_matcher_print_trace(m);
  capture_stdout_end(saved_fd, tmp_out, trace_buf, sizeof(trace_buf));
  TEST_ASSERT_NOT_NULL(strstr(trace_buf, "And:"));
  TEST_ASSERT_NOT_NULL(strstr(trace_buf, "Matched"));
#else
  mongory_matcher_print_trace(m);
#endif
  mongory_matcher_disable_trace(m);

  TEST_ASSERT_FALSE(mongory_matcher_match(NULL, pass_rec));
  TEST_ASSERT_NULL(mongory_matcher_explain_tree(NULL, pool));
  pool->error = NULL;
  TEST_ASSERT_NULL(mongory_matcher_trace_tree(NULL, pass_rec));
  rec_pool->error = NULL;
  TEST_ASSERT_FALSE(mongory_matcher_trace(NULL, pass_rec));
  rec_pool->error = NULL;
  mongory_matcher_enable_trace(NULL, pool);
  pool->error = NULL;
  mongory_matcher_disable_trace(NULL);
  mongory_matcher_print_trace(NULL);
  TEST_ASSERT_FALSE(mongory_matcher_leaf_traverse(NULL, NULL));
  TEST_ASSERT_FALSE(mongory_matcher_composite_traverse(NULL, NULL));
  TEST_ASSERT_FALSE(mongory_matcher_value_traverse(NULL, NULL));

  mongory_value *collide = MG_TABLE_WRAP(pool, 2,
    "a.b", mongory_value_wrap_i(pool, 1),
    "a", MG_TABLE_WRAP(pool, 1, "b", MG_TABLE_WRAP(pool, 1, "$gt", mongory_value_wrap_i(pool, 0)))
  );
  mongory_matcher *cm = mongory_matcher_new(pool, collide, NULL);
  TEST_ASSERT_NOT_NULL(cm);
  TEST_ASSERT_TRUE(mongory_matcher_match(cm, MG_TABLE_WRAP(rec_pool, 1, "a", MG_TABLE_WRAP(rec_pool, 1, "b", mongory_value_wrap_i(rec_pool, 1)))));
  TEST_ASSERT_FALSE(mongory_matcher_match(cm, MG_TABLE_WRAP(rec_pool, 1, "a", MG_TABLE_WRAP(rec_pool, 1, "b", mongory_value_wrap_i(rec_pool, 2)))));

  mongory_max_depth_set(2);
  mongory_value *too_deep = MG_TABLE_WRAP(pool, 1, "a.b.c.d", mongory_value_wrap_i(pool, 1));
  TEST_ASSERT_NULL(mongory_matcher_new(pool, too_deep, NULL));
  TEST_ASSERT_NOT_NULL(pool->error);
  TEST_ASSERT_EQUAL_INT(MONGORY_ERROR_LIMIT_EXCEEDED, pool->error->type);
  pool->error = NULL;
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);

  rec_pool->free(rec_pool);
}

// ============================================================================
// 2. Lazy implicit array build error propagation
// ============================================================================

void test_lazy_implicit_array_build_error_propagation(void) {
  mongory_memory_pool *pool = g_pool;
  mongory_value *cond = MG_TABLE_WRAP(pool, 1, "tags", MG_TABLE_WRAP(pool, 1, "x", mongory_value_wrap_i(pool, 1)));
  mongory_matcher *m = mongory_matcher_new(pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(m);

  mongory_max_nodes_set(1);
  mongory_memory_pool *rec_pool = mongory_memory_pool_new();
  mongory_value *arr_rec = MG_TABLE_WRAP(rec_pool, 1,
    "tags", MG_ARRAY_WRAP(rec_pool, 1, MG_TABLE_WRAP(rec_pool, 1, "x", mongory_value_wrap_i(rec_pool, 1)))
  );
  TEST_ASSERT_FALSE(mongory_matcher_match(m, arr_rec));
  TEST_ASSERT_NOT_NULL(rec_pool->error);
  rec_pool->free(rec_pool);
}

// ============================================================================
// 3. Composite invalid argument types, depth limit & node limit
// ============================================================================

void test_composite_invalid_args_and_safety_limits(void) {
  mongory_memory_pool *pool = g_pool;

  mongory_value *not_arr = mongory_value_wrap_i(pool, 1);
  TEST_ASSERT_NULL(mongory_matcher_and_new(pool, not_arr, NULL));
  pool->error = NULL;
  TEST_ASSERT_NULL(mongory_matcher_or_new(pool, not_arr, NULL));
  pool->error = NULL;
  TEST_ASSERT_NULL(mongory_matcher_nor_new(pool, not_arr, NULL));
  pool->error = NULL;
  TEST_ASSERT_NULL(mongory_matcher_elem_match_new(pool, not_arr, NULL));
  pool->error = NULL;
  TEST_ASSERT_NULL(mongory_matcher_every_new(pool, not_arr, NULL));
  pool->error = NULL;

  mongory_value *bad_elem_arr = MG_ARRAY_WRAP(pool, 1, mongory_value_wrap_i(pool, 99));
  TEST_ASSERT_NULL(mongory_matcher_and_new(pool, bad_elem_arr, NULL));
  pool->error = NULL;
  TEST_ASSERT_NULL(mongory_matcher_or_new(pool, bad_elem_arr, NULL));
  pool->error = NULL;
  TEST_ASSERT_NULL(mongory_matcher_nor_new(pool, bad_elem_arr, NULL));
  pool->error = NULL;

  mongory_value *deep_and = MG_TABLE_WRAP(pool, 1, "$and", MG_ARRAY_WRAP(pool, 1, MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1))));
  mongory_value *deep_or = MG_TABLE_WRAP(pool, 1, "$or", MG_ARRAY_WRAP(pool, 1, MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1))));
  mongory_value *deep_nor = MG_TABLE_WRAP(pool, 1, "$nor", MG_ARRAY_WRAP(pool, 1, MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1))));
  mongory_value *deep_em = MG_TABLE_WRAP(pool, 1, "$elemMatch", MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1)));
  mongory_value *deep_ev = MG_TABLE_WRAP(pool, 1, "$every", MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1)));
  mongory_value *deep_not = MG_TABLE_WRAP(pool, 1, "$not", MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1)));
  mongory_value *deep_sz = MG_TABLE_WRAP(pool, 1, "$size", MG_TABLE_WRAP(pool, 1, "$gt", mongory_value_wrap_i(pool, 1)));
  mongory_value *cases[] = {deep_and, deep_or, deep_nor, deep_em, deep_ev, deep_not, deep_sz};

  mongory_max_depth_set(1);
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    TEST_ASSERT_NULL(mongory_matcher_new(pool, cases[i], NULL));
    TEST_ASSERT_NOT_NULL(pool->error);
    pool->error = NULL;
  }
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);

  mongory_max_nodes_set(1);
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    TEST_ASSERT_NULL(mongory_matcher_new(pool, cases[i], NULL));
    TEST_ASSERT_NOT_NULL(pool->error);
    pool->error = NULL;
  }
  mongory_max_nodes_set(MONGORY_DEFAULT_MAX_NODES);
}

// ============================================================================
// 4. Large mixed hash $in matching (bool, null, NaN, int > 2^53, double, str, table)
// ============================================================================

void test_large_mixed_hash_in_matching(void) {
  mongory_memory_pool *pool = g_pool;

  mongory_value *t1 = MG_TABLE_WRAP(pool, 2, "a", mongory_value_wrap_i(pool, 1), "b", mongory_value_wrap_i(pool, 2));
  mongory_value *t1_eq = MG_TABLE_WRAP(pool, 2, "a", mongory_value_wrap_i(pool, 1), "b", mongory_value_wrap_i(pool, 2));
  mongory_value *t2 = MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1));

  mongory_array *full_in = mongory_array_new(pool);
  for (int i = 0; i < 16; i++) {
    char buf[16];
    snprintf(buf, sizeof(buf), "k_%d", i);
    full_in->push(full_in, mongory_value_wrap_s(pool, buf));
    full_in->push(full_in, mongory_value_wrap_d(pool, (double)i + 0.5));
  }
  full_in->push(full_in, mongory_value_wrap_b(pool, false));
  full_in->push(full_in, mongory_value_wrap_b(pool, true));
  full_in->push(full_in, mongory_value_wrap_n(pool, NULL));
  full_in->push(full_in, mongory_value_wrap_d(pool, NAN));
  full_in->push(full_in, mongory_value_wrap_i(pool, (int64_t)9007199254740993LL));
  full_in->push(full_in, t1);

  mongory_matcher *in_m = mongory_matcher_new(pool, MG_TABLE_WRAP(pool, 1, "$in", mongory_value_wrap_a(pool, full_in)), NULL);
  TEST_ASSERT_NOT_NULL(in_m);
  TEST_ASSERT_TRUE(mongory_matcher_match(in_m, mongory_value_wrap_b(pool, false)));
  TEST_ASSERT_TRUE(mongory_matcher_match(in_m, mongory_value_wrap_b(pool, true)));
  TEST_ASSERT_TRUE(mongory_matcher_match(in_m, mongory_value_wrap_n(pool, NULL)));
  TEST_ASSERT_FALSE(mongory_matcher_match(in_m, mongory_value_wrap_d(pool, NAN)));
  TEST_ASSERT_TRUE(mongory_matcher_match(in_m, mongory_value_wrap_d(pool, 3.5)));
  TEST_ASSERT_FALSE(mongory_matcher_match(in_m, mongory_value_wrap_d(pool, 99.5)));
  TEST_ASSERT_TRUE(mongory_matcher_match(in_m, mongory_value_wrap_s(pool, "k_5")));
  TEST_ASSERT_FALSE(mongory_matcher_match(in_m, mongory_value_wrap_s(pool, "missing")));
  TEST_ASSERT_TRUE(mongory_matcher_match(in_m, mongory_value_wrap_i(pool, (int64_t)9007199254740993LL)));
  TEST_ASSERT_FALSE(mongory_matcher_match(in_m, mongory_value_wrap_i(pool, (int64_t)9007199254740992LL)));
  TEST_ASSERT_TRUE(mongory_matcher_match(in_m, t1_eq));
  TEST_ASSERT_FALSE(mongory_matcher_match(in_m, t2));
}

// ============================================================================
// 5. Native MONGORY_TYPE_REGEX condition (scalar + implicit array) & traverse short-circuit
// ============================================================================

static bool prefix_regex_match(mongory_memory_pool *pool, mongory_value *pattern, mongory_value *value) {
  (void)pool;
  if (!pattern || !value || value->type != MONGORY_TYPE_STRING || !value->data.s) {
    return false;
  }
  const char *pat = (const char *)pattern->data.regex;
  if (!pat) {
    return false;
  }
  return strncmp(value->data.s, pat, strlen(pat)) == 0;
}

typedef struct stop_at_level_ctx {
  int stop_level;
  int visited;
} stop_at_level_ctx;

static bool stop_at_level_cb(mongory_matcher *matcher, mongory_matcher_traverse_context *ctx) {
  (void)matcher;
  stop_at_level_ctx *st = (stop_at_level_ctx *)ctx->acc;
  st->visited++;
  return ctx->level < st->stop_level;
}

void test_native_regex_value_and_implicit_array_and_traverse_abort(void) {
  mongory_memory_pool *pool = g_pool;
  mongory_regex_func_set(prefix_regex_match);

  mongory_value *rx = mongory_value_wrap_regex(pool, (void *)"Al");
  mongory_value *cond = MG_TABLE_WRAP(pool, 1, "name", rx);
  mongory_matcher *m = mongory_matcher_new(pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(m);

  // Scalar path (value_matcher MONGORY_TYPE_REGEX)
  TEST_ASSERT_TRUE(mongory_matcher_match(m, MG_TABLE_WRAP(pool, 1, "name", mongory_value_wrap_s(pool, "Alice"))));
  TEST_ASSERT_FALSE(mongory_matcher_match(m, MG_TABLE_WRAP(pool, 1, "name", mongory_value_wrap_s(pool, "Bob"))));

  // Implicit array path (implicit_array_matcher MONGORY_TYPE_REGEX)
  TEST_ASSERT_TRUE(mongory_matcher_match(m, MG_TABLE_WRAP(pool, 1, "name",
    MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_s(pool, "Bob"), mongory_value_wrap_s(pool, "Alice")))));
  TEST_ASSERT_FALSE(mongory_matcher_match(m, MG_TABLE_WRAP(pool, 1, "name",
    MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_s(pool, "Bob"), mongory_value_wrap_s(pool, "Charlie")))));

  // Traverse callback returning false at level 0, 1, 2 (composite + value short-circuit)
  mongory_value *nested = MG_TABLE_WRAP(pool, 1,
    "$and", MG_ARRAY_WRAP(pool, 2,
      MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1)),
      MG_TABLE_WRAP(pool, 1, "b", MG_TABLE_WRAP(pool, 1, "$gt", mongory_value_wrap_i(pool, 2)))
    )
  );
  mongory_matcher *nm = mongory_matcher_new(pool, nested, NULL);
  TEST_ASSERT_NOT_NULL(nm);

  for (int stop_lvl = 0; stop_lvl <= 2; stop_lvl++) {
    stop_at_level_ctx st = {.stop_level = stop_lvl, .visited = 0};
    mongory_matcher_traverse_context tctx = {.level = 0, .acc = &st, .callback = stop_at_level_cb};
    TEST_ASSERT_FALSE(nm->traverse(nm, &tctx));
    TEST_ASSERT_TRUE(st.visited > 0);
  }
}

void test_pool_reset_reuse_zero_initializes_matchers(void) {
  mongory_memory_pool *pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(pool);
  mongory_regex_func_set(prefix_regex_match);

  // Fill arena memory with non-zero bytes so uninitialized fields after reset would blow up.
  void *dirty = MG_ALLOC(pool, 1024);
  TEST_ASSERT_NOT_NULL(dirty);
  memset(dirty, 0xAA, 1024);

  pool->reset(pool);

  mongory_value *cond = MG_TABLE_WRAP(pool, 1,
    "$or", MG_ARRAY_WRAP(pool, 3,
      MG_TABLE_WRAP(pool, 1, "tags", MG_TABLE_WRAP(pool, 1, "$size", mongory_value_wrap_i(pool, 2))),
      MG_TABLE_WRAP(pool, 1, "tags", MG_TABLE_WRAP(pool, 1, "$not", MG_TABLE_WRAP(pool, 1, "$size", mongory_value_wrap_i(pool, 0)))),
      MG_TABLE_WRAP(pool, 1, "name", MG_TABLE_WRAP(pool, 1, "$regex", mongory_value_wrap_s(pool, "Al")))
    )
  );
  mongory_matcher *m = mongory_matcher_new(pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(m);

  mongory_value *arr_doc = MG_TABLE_WRAP(pool, 2,
    "tags", MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_s(pool, "a"), mongory_value_wrap_s(pool, "b")),
    "name", mongory_value_wrap_s(pool, "Alice")
  );
  TEST_ASSERT_TRUE(mongory_matcher_match(m, arr_doc));

  mongory_memory_pool *tmp = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(tmp);
  TEST_ASSERT_NOT_NULL(mongory_matcher_explain_tree(m, tmp));
  TEST_ASSERT_TRUE(mongory_matcher_trace(m, arr_doc));
  TEST_ASSERT_NULL(pool->error);
  TEST_ASSERT_NULL(tmp->error);
  tmp->free(tmp);
  pool->free(pool);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_explain_trace_print_dotted_keys_and_nor);
  RUN_TEST(test_lazy_implicit_array_build_error_propagation);
  RUN_TEST(test_composite_invalid_args_and_safety_limits);
  RUN_TEST(test_large_mixed_hash_in_matching);
  RUN_TEST(test_native_regex_value_and_implicit_array_and_traverse_abort);
  RUN_TEST(test_pool_reset_reuse_zero_initializes_matchers);
  return UNITY_END();
}

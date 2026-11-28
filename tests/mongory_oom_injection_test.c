#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>
#include <mongory-core.h>
#include "../src/foundations/array_private.h"
#include "../src/foundations/config_private.h"
#include "../src/foundations/string_buffer.h"
#include "../src/matchers/external_matcher.h"
#include "../src/matchers/implicit_array_matcher.h"
#include "test_helper.h"

void setUp(void) {
  mongory_init();
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);
  mongory_max_nodes_set(MONGORY_DEFAULT_MAX_NODES);
}

void tearDown(void) {
  mongory_regex_options_func_set(NULL);
  mongory_custom_matcher_build_func_set(NULL);
  mongory_custom_matcher_match_func_set(NULL);
  mongory_global_malloc_set(NULL);
  mongory_global_free_set(NULL);
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);
  mongory_max_nodes_set(MONGORY_DEFAULT_MAX_NODES);
  mongory_cleanup();
}

// ============================================================================
// Fail-After-N OOM Pool Helper (SQLite-style fault injection)
// ============================================================================

typedef struct oom_pool_state {
  mongory_memory_pool *inner;
  size_t remaining;
  bool triggered;
} oom_pool_state;

static void *oom_pool_alloc(mongory_memory_pool *pool, size_t size) {
  oom_pool_state *st = (oom_pool_state *)pool->ctx;
  if (st->remaining == 0) {
    st->triggered = true;
    return NULL;
  }
  st->remaining--;
  return st->inner->alloc(st->inner, size);
}

static void oom_pool_noop_trace(mongory_memory_pool *pool, void *ptr, size_t size) {
  (void)pool;
  (void)ptr;
  (void)size;
}

static void oom_pool_noop_reset(mongory_memory_pool *pool) { (void)pool; }
static void oom_pool_noop_free(mongory_memory_pool *pool) { (void)pool; }

static void oom_pool_init(mongory_memory_pool *out, oom_pool_state *st, mongory_memory_pool *inner, size_t limit) {
  st->inner = inner;
  st->remaining = limit;
  st->triggered = false;
  out->alloc = oom_pool_alloc;
  out->trace = oom_pool_noop_trace;
  out->reset = oom_pool_noop_reset;
  out->free = oom_pool_noop_free;
  out->ctx = st;
  out->error = NULL;
}

static bool dummy_regex_opt_match(mongory_memory_pool *pool, mongory_value *pat, const char *opt, mongory_value *val) {
  (void)pool;
  (void)pat;
  (void)opt;
  return val && val->type == MONGORY_TYPE_STRING && val->data.s != NULL;
}

static bool dummy_custom_match(void *ext, mongory_value *val) {
  (void)ext;
  return val != NULL;
}

static mongory_matcher_custom_context *dummy_custom_build(char *key, mongory_value *cond, void *ext_ctx) {
  static mongory_matcher_custom_context ctx;
  (void)key;
  (void)cond;
  (void)ext_ctx;
  ctx.name = "DummyCustom";
  ctx.external_matcher = (void *)&ctx;
  return &ctx;
}

// ============================================================================
// 1. Matcher compile & explain_tree OOM sweep
// ============================================================================

void test_oom_compile_and_explain_tree(void) {
  mongory_memory_pool *cond_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(cond_pool);

  // Build a rich condition exercising dotted keys, leaf collision, $and, $or, $nor, $not,
  // $size, $elemMatch, $every, $exists, $present, and 20-element hash $in.
  mongory_array *big_in = mongory_array_new(cond_pool);
  for (int i = 0; i < 20; i++) {
    big_in->push(big_in, mongory_value_wrap_i(cond_pool, i));
  }
  mongory_value *cond = MG_TABLE_WRAP(cond_pool, 8,
    "a.b", mongory_value_wrap_i(cond_pool, 1),
    "a", MG_TABLE_WRAP(cond_pool, 1, "c", MG_TABLE_WRAP(cond_pool, 1, "$gt", mongory_value_wrap_i(cond_pool, 0))),
    "n", MG_TABLE_WRAP(cond_pool, 1, "$in", mongory_value_wrap_a(cond_pool, big_in)),
    "tags", MG_TABLE_WRAP(cond_pool, 2, "$size", mongory_value_wrap_i(cond_pool, 1), "$every", MG_TABLE_WRAP(cond_pool, 1, "$exists", mongory_value_wrap_b(cond_pool, true))),
    "flag", MG_TABLE_WRAP(cond_pool, 1, "$present", mongory_value_wrap_b(cond_pool, true)),
    "$or", MG_ARRAY_WRAP(cond_pool, 2,
      MG_TABLE_WRAP(cond_pool, 1, "x", mongory_value_wrap_i(cond_pool, 1)),
      MG_TABLE_WRAP(cond_pool, 1, "y", MG_TABLE_WRAP(cond_pool, 1, "$not", mongory_value_wrap_i(cond_pool, 2)))
    ),
    "$nor", MG_ARRAY_WRAP(cond_pool, 1, MG_TABLE_WRAP(cond_pool, 1, "z", mongory_value_wrap_b(cond_pool, true))),
    "$and", MG_ARRAY_WRAP(cond_pool, 1, MG_TABLE_WRAP(cond_pool, 1, "k.v", mongory_value_wrap_s(cond_pool, "ok")))
  );

  bool compiled = false;
  for (size_t limit = 0; limit < 2000; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);

    mongory_matcher *m = mongory_matcher_new(&oom, cond, NULL);
    if (m != NULL) {
      TEST_ASSERT_NULL(oom.error);
      compiled = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    TEST_ASSERT_NOT_NULL(oom.error);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(compiled);

  mongory_matcher *clean = mongory_matcher_new(cond_pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(clean);

  bool explained = false;
  for (size_t limit = 0; limit < 1000; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);

    mongory_value *tree = mongory_matcher_explain_tree(clean, &oom);
    if (tree != NULL) {
      explained = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(explained);

  cond_pool->free(cond_pool);
}

// ============================================================================
// 2. Foundations (table rehash, array resize, string_buffer grow) OOM sweep
// ============================================================================

void test_oom_foundations_table_array_string_buffer(void) {
  bool foundations_ok = false;
  for (size_t limit = 0; limit < 120; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);

    mongory_table *tbl = mongory_table_new(&oom);
    bool ok = (tbl != NULL);
    for (int i = 0; ok && i < 20; i++) {
      char k[16];
      snprintf(k, sizeof(k), "key_%d", i);
      mongory_value *v = mongory_value_wrap_i(&oom, i);
      ok = (v != NULL) && tbl->set(tbl, k, v);
    }
    mongory_array *arr = ok ? mongory_array_new(&oom) : NULL;
    ok = ok && (arr != NULL);
    for (int i = 0; ok && i < 20; i++) {
      mongory_value *v = mongory_value_wrap_i(&oom, i);
      ok = (v != NULL) && arr->push(arr, v);
    }
    mongory_string_buffer *sb = ok ? mongory_string_buffer_new(&oom) : NULL;
    if (sb) {
      mongory_string_buffer_append(sb, "0123456789abcdef0123456789abcdef");
      ok = (oom.error == NULL);
    } else {
      ok = false;
    }
    if (ok) {
      foundations_ok = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(foundations_ok);
}

// ============================================================================
// 3. Hash $in/$nin, regex+$options, custom matcher & implicit array OOM sweep
// ============================================================================

void test_oom_hash_in_regex_custom_and_implicit_array(void) {
  mongory_memory_pool *base = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(base);

  mongory_array *mixed_in = mongory_array_new(base);
  for (int i = 0; i < 8; i++) {
    char buf[16];
    snprintf(buf, sizeof(buf), "str_%d", i);
    mixed_in->push(mixed_in, mongory_value_wrap_s(base, buf));
    mixed_in->push(mixed_in, mongory_value_wrap_d(base, (double)i + 0.5));
  }
  mixed_in->push(mixed_in, mongory_value_wrap_b(base, true));
  mixed_in->push(mixed_in, MG_TABLE_WRAP(base, 1, "k", mongory_value_wrap_i(base, 1)));
  mongory_value *in_cond = MG_TABLE_WRAP(base, 2,
    "f1", MG_TABLE_WRAP(base, 1, "$in", mongory_value_wrap_a(base, mixed_in)),
    "f2", MG_TABLE_WRAP(base, 1, "$nin", mongory_value_wrap_a(base, mixed_in))
  );
  bool in_ok = false;
  for (size_t limit = 0; limit < 500; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);
    if (mongory_matcher_new(&oom, in_cond, NULL) != NULL) {
      in_ok = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(in_ok);

  mongory_regex_options_func_set(dummy_regex_opt_match);
  mongory_custom_matcher_build_func_set(dummy_custom_build);
  mongory_custom_matcher_match_func_set(dummy_custom_match);
  mongory_value *rx_cond = mongory_value_wrap_s(base, "^abc");
  mongory_value *rx_opt = mongory_value_wrap_s(base, "im");
  bool rx_ok = false;
  for (size_t limit = 0; limit < 50; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);
    mongory_matcher *rm = mongory_matcher_regex_with_options_new(&oom, rx_cond, rx_opt, NULL);
    mongory_matcher *cm = rm ? mongory_matcher_custom_new(&oom, "$myop", rx_cond, NULL) : NULL;
    if (rm && cm) {
      TEST_ASSERT_TRUE(mongory_matcher_match(rm, mongory_value_wrap_s(base, "abc")));
      TEST_ASSERT_TRUE(mongory_matcher_match(cm, mongory_value_wrap_i(base, 1)));
      rx_ok = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(rx_ok);
  TEST_ASSERT_NULL(mongory_matcher_custom_new(base, NULL, rx_cond, NULL));
  base->error = NULL;

  mongory_value *ia_tbl = MG_TABLE_WRAP(base, 3,
    "$size", mongory_value_wrap_i(base, 2),
    "$elemMatch", MG_TABLE_WRAP(base, 1, "x", mongory_value_wrap_i(base, 1)),
    "y", MG_TABLE_WRAP(base, 1, "$gt", mongory_value_wrap_i(base, 0))
  );
  mongory_value *ia_arr = MG_ARRAY_WRAP(base, 2, mongory_value_wrap_i(base, 1), mongory_value_wrap_i(base, 2));
  bool ia_ok = false;
  for (size_t limit = 0; limit < 300; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);
    if (mongory_matcher_implicit_array_new(&oom, ia_tbl, NULL) &&
        mongory_matcher_implicit_array_new(&oom, ia_arr, NULL)) {
      ia_ok = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(ia_ok);
  TEST_ASSERT_NULL(mongory_matcher_implicit_array_new(base, NULL, NULL));
  base->error = NULL;

  base->free(base);
}

// ============================================================================
// 4. trace_tree & value to_str OOM sweep
// ============================================================================

void test_oom_trace_tree_and_value_stringify(void) {
  mongory_memory_pool *base = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(base);

  mongory_value *tr_cond = MG_TABLE_WRAP(base, 2,
    "a", mongory_value_wrap_i(base, 1),
    "b", MG_TABLE_WRAP(base, 1, "$gte", mongory_value_wrap_i(base, 10))
  );
  mongory_matcher *tr_m = mongory_matcher_new(base, tr_cond, NULL);
  TEST_ASSERT_NOT_NULL(tr_m);
  bool tr_ok = false;
  for (size_t limit = 0; limit < 200; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);
    mongory_value *rec = MG_TABLE_WRAP(base, 2, "a", mongory_value_wrap_i(base, 1), "b", mongory_value_wrap_i(base, 20));
    rec->pool = &oom;
    if (mongory_matcher_trace_tree(tr_m, rec) != NULL) {
      tr_ok = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(tr_ok);

  mongory_value *ia_arr = MG_ARRAY_WRAP(base, 2, mongory_value_wrap_i(base, 1), mongory_value_wrap_i(base, 2));
  bool str_ok = false;
  for (size_t limit = 0; limit < 80; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    mongory_memory_pool oom;
    oom_pool_state st;
    oom_pool_init(&oom, &st, inner, limit);
    char *s1 = tr_cond->to_str(tr_cond, &oom);
    char *s2 = ia_arr->to_str(ia_arr, &oom);
    if (s1 && s2 && oom.error == NULL) {
      str_ok = true;
      inner->free(inner);
      break;
    }
    TEST_ASSERT_TRUE(st.triggered);
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(str_ok);

  base->free(base);
}

// ============================================================================
// 5. Global allocator hooks (mongory_global_malloc_set / mongory_global_free_set)
//    & pool / mongory_init OOM rollback with leak accounting
// ============================================================================

static size_t g_global_alloc_remaining = 0;
static size_t g_global_alloc_count = 0;
static size_t g_global_free_count = 0;

static void *counting_fail_malloc(size_t size) {
  if (g_global_alloc_remaining == 0) {
    return NULL;
  }
  g_global_alloc_remaining--;
  void *p = malloc(size); // Intentionally unzeroed to verify zero-init guarantee
  if (p) {
    memset(p, 0xA5, size);
    g_global_alloc_count++;
  }
  return p;
}

static void counting_free(void *ptr) {
  if (ptr) {
    g_global_free_count++;
    free(ptr);
  }
}

void test_global_allocator_hooks_and_pool_init_oom(void) {
  // Clean up default pool before swapping global allocator
  mongory_cleanup();

  mongory_global_malloc_set(counting_fail_malloc);
  mongory_global_free_set(counting_free);

  // 1. Sweep mongory_memory_pool_new() + grow + trace OOM from 0..10
  bool pool_full_ok = false;
  for (size_t limit = 0; limit < 12; limit++) {
    g_global_alloc_remaining = limit;
    g_global_alloc_count = 0;
    g_global_free_count = 0;

    mongory_memory_pool *p = mongory_memory_pool_new();
    if (p) {
      // Force chunk growth (initial chunk is 2048 bytes)
      void *big = p->alloc(p, 4096);
      // Exercise pool->trace() under custom allocator
      void *ext = counting_fail_malloc(32);
      if (ext) {
        p->trace(p, ext, 32);
        if (p->error != NULL) {
          // trace node allocation failed; caller still owns ext
          counting_free(ext);
        }
      }
      bool ok = (big != NULL && ext != NULL && p->error == NULL);
      p->free(p);
      TEST_ASSERT_EQUAL_UINT(g_global_alloc_count, g_global_free_count);
      if (ok) {
        pool_full_ok = true;
        break;
      }
    } else {
      TEST_ASSERT_EQUAL_UINT(g_global_alloc_count, g_global_free_count);
    }
  }
  TEST_ASSERT_TRUE(pool_full_ok);

  // 2. Sweep mongory_init() OOM from 0..10 (covers pool init & matcher mapping init failures)
  bool init_ok = false;
  for (size_t limit = 0; limit < 15; limit++) {
    g_global_alloc_remaining = limit;
    g_global_alloc_count = 0;
    g_global_free_count = 0;

    mongory_init();
    bool has_eq = (mongory_matcher_build_func_get("$eq") != NULL);
    mongory_cleanup();
    TEST_ASSERT_EQUAL_UINT(g_global_alloc_count, g_global_free_count);
    if (has_eq) {
      init_ok = true;
      break;
    }
  }
  TEST_ASSERT_TRUE(init_ok);

  // Restore defaults via NULL
  mongory_global_malloc_set(NULL);
  mongory_global_free_set(NULL);
  mongory_init();
  TEST_ASSERT_NOT_NULL(mongory_matcher_build_func_get("$eq"));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_oom_compile_and_explain_tree);
  RUN_TEST(test_oom_foundations_table_array_string_buffer);
  RUN_TEST(test_oom_hash_in_regex_custom_and_implicit_array);
  RUN_TEST(test_oom_trace_tree_and_value_stringify);
  RUN_TEST(test_global_allocator_hooks_and_pool_init_oom);
  return UNITY_END();
}

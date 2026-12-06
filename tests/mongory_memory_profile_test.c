#include "test_helper.h"
#include <mongory-core.h>
#include <stdio.h>
#include <stdlib.h>
#include <unity.h>

static size_t g_malloc_calls = 0;
static size_t g_free_calls = 0;

static void *counting_malloc(size_t size) {
  g_malloc_calls++;
  return malloc(size);
}

static void counting_free(void *ptr) {
  if (ptr != NULL) {
    g_free_calls++;
  }
  free(ptr);
}

static bool dummy_regex_opt_match(mongory_memory_pool *pool, mongory_value *pat, const char *opt, mongory_value *val) {
  (void)pool;
  (void)pat;
  (void)opt;
  return val != NULL && val->type == MONGORY_TYPE_STRING && val->data.s != NULL;
}

void setUp(void) {
  g_malloc_calls = 0;
  g_free_calls = 0;
}

void tearDown(void) {
  mongory_regex_options_func_set(NULL);
  mongory_global_malloc_set(NULL);
  mongory_global_free_set(NULL);
}

static mongory_matcher *compile_profiled(mongory_memory_pool *cond_pool, const char *json,
                                         mongory_memory_pool *prof_pool, mongory_profile_pool_state *st) {
  mongory_value *cond = json_string_to_mongory_value(cond_pool, json);
  TEST_ASSERT_NOT_NULL(cond);
  mongory_memory_pool *inner = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(inner);
  mongory_profile_pool_init(prof_pool, st, inner);
  mongory_matcher *matcher = mongory_matcher_new(prof_pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(matcher);
  TEST_ASSERT_NULL(prof_pool->error);
  return matcher;
}

void test_compile_footprint_simple_queries(void) {
  mongory_memory_pool *cond_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(cond_pool);

  mongory_memory_pool prof_pool;
  mongory_profile_pool_state st;

  mongory_matcher *m2 = compile_profiled(
      cond_pool, "{\"age\":{\"$gte\":18},\"status\":\"active\"}", &prof_pool, &st);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(640, st.aligned_bytes);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(16, st.alloc_count);
  m2->pool->free(m2->pool);

  mongory_matcher *m3 = compile_profiled(
      cond_pool, "{\"age\":{\"$gte\":18},\"status\":\"active\",\"role\":\"admin\"}", &prof_pool, &st);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(880, st.aligned_bytes);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(20, st.alloc_count);
  m3->pool->free(m3->pool);

  cond_pool->free(cond_pool);
}

void test_compile_footprint_composite_queries(void) {
  mongory_memory_pool *cond_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(cond_pool);

  mongory_memory_pool prof_pool;
  mongory_profile_pool_state st;

  mongory_matcher *or_m = compile_profiled(
      cond_pool, "{\"$or\":[{\"age\":{\"$lt\":18}},{\"status\":\"banned\"},{\"role\":\"guest\"}]}",
      &prof_pool, &st);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(1024, st.aligned_bytes);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(24, st.alloc_count);
  or_m->pool->free(or_m->pool);

  mongory_matcher *nested_m = compile_profiled(
      cond_pool, "{\"$and\":[{\"age\":{\"$gte\":18}},{\"$or\":[{\"status\":\"active\"},{\"vip\":true}]}]}",
      &prof_pool, &st);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(1024, st.aligned_bytes);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(24, st.alloc_count);
  nested_m->pool->free(nested_m->pool);

  cond_pool->free(cond_pool);
}

static void assert_match_zero_alloc(const char *cond_json, const char *hit_json, const char *miss_json, bool warmup) {
  mongory_memory_pool *data_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(data_pool);

  mongory_memory_pool prof_pool;
  mongory_profile_pool_state st;
  mongory_matcher *matcher = compile_profiled(data_pool, cond_json, &prof_pool, &st);

  mongory_value *hit_doc = json_string_to_mongory_value(data_pool, hit_json);
  mongory_value *miss_doc = json_string_to_mongory_value(data_pool, miss_json);
  TEST_ASSERT_NOT_NULL(hit_doc);
  TEST_ASSERT_NOT_NULL(miss_doc);

  if (warmup) {
    TEST_ASSERT_TRUE(mongory_matcher_match(matcher, hit_doc));
  }

  mongory_profile_pool_reset_stats(&st);
  TEST_ASSERT_TRUE(mongory_matcher_match(matcher, hit_doc));
  TEST_ASSERT_FALSE(mongory_matcher_match(matcher, miss_doc));
  TEST_ASSERT_EQUAL_UINT_MESSAGE(0, st.alloc_count, cond_json);
  TEST_ASSERT_EQUAL_UINT_MESSAGE(0, st.aligned_bytes, cond_json);

  matcher->pool->free(matcher->pool);
  data_pool->free(data_pool);
}

void test_match_hot_path_zero_alloc(void) {
  assert_match_zero_alloc(
      "{\"age\":{\"$gte\":18},\"status\":\"active\"}",
      "{\"age\":25,\"status\":\"active\"}",
      "{\"age\":15,\"status\":\"active\"}",
      false);

  assert_match_zero_alloc(
      "{\"$or\":[{\"age\":{\"$lt\":18}},{\"status\":\"banned\"}]}",
      "{\"age\":30,\"status\":\"banned\"}",
      "{\"age\":30,\"status\":\"active\"}",
      false);

  assert_match_zero_alloc(
      "{\"$and\":[{\"age\":{\"$gte\":18}},{\"$or\":[{\"status\":\"active\"},{\"vip\":true}]}]}",
      "{\"age\":20,\"status\":\"pending\",\"vip\":true}",
      "{\"age\":20,\"status\":\"pending\",\"vip\":false}",
      false);

  assert_match_zero_alloc(
      "{\"role\":{\"$in\":[\"admin\",\"editor\",\"owner\",\"mod\"]}}",
      "{\"role\":\"editor\"}",
      "{\"role\":\"guest\"}",
      false);

  /* $elemMatch and $every lazily compile their inner matcher on first match,
   * then stay zero-allocation on all subsequent matches. */
  assert_match_zero_alloc(
      "{\"items\":{\"$elemMatch\":{\"qty\":{\"$gt\":2},\"ok\":true}}}",
      "{\"items\":[{\"qty\":1,\"ok\":true},{\"qty\":3,\"ok\":true}]}",
      "{\"items\":[{\"qty\":1,\"ok\":true},{\"qty\":5,\"ok\":false}]}",
      true);

  assert_match_zero_alloc(
      "{\"scores\":{\"$every\":{\"$gte\":60}}}",
      "{\"scores\":[70,80,90]}",
      "{\"scores\":[70,50,90]}",
      true);

  /* Dotted-key traversal */
  assert_match_zero_alloc(
      "{\"user.profile.tier\":\"gold\"}",
      "{\"user\":{\"profile\":{\"tier\":\"gold\"}}}",
      "{\"user\":{\"profile\":{\"tier\":\"silver\"}}}",
      false);

  /* Negation lifting ($ne + $nin + $gt) */
  assert_match_zero_alloc(
      "{\"age\":{\"$ne\":0,\"$nin\":[1,2],\"$gt\":5}}",
      "{\"age\":10}",
      "{\"age\":3}",
      false);

  /* Implicit array element matching (lazily compiles implicit_array_matcher on first array encounter) */
  assert_match_zero_alloc(
      "{\"tags\":\"b\"}",
      "{\"tags\":[\"a\",\"b\",\"c\"]}",
      "{\"tags\":[\"a\",\"c\",\"d\"]}",
      true);

  /* Remaining core operators: $nor, $not, $exists, $present, $size */
  assert_match_zero_alloc(
      "{\"$nor\":[{\"age\":{\"$lt\":18}},{\"banned\":true}]}",
      "{\"age\":25,\"banned\":false}",
      "{\"age\":25,\"banned\":true}",
      false);

  assert_match_zero_alloc(
      "{\"status\":{\"$not\":{\"$eq\":\"deleted\"}}}",
      "{\"status\":\"active\"}",
      "{\"status\":\"deleted\"}",
      false);

  assert_match_zero_alloc(
      "{\"email\":{\"$exists\":true},\"nickname\":{\"$present\":true}}",
      "{\"email\":\"a@b.c\",\"nickname\":\"neo\"}",
      "{\"email\":\"a@b.c\",\"nickname\":\"\"}",
      false);

  /* $size lazily builds its inner length matcher on first match */
  assert_match_zero_alloc(
      "{\"tags\":{\"$size\":2}}",
      "{\"tags\":[\"x\",\"y\"]}",
      "{\"tags\":[\"x\"]}",
      true);
}

void test_compile_footprint_negation_lifting_and_regex_options(void) {
  mongory_memory_pool *cond_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(cond_pool);

  mongory_memory_pool prof_pool;
  mongory_profile_pool_state st;

  mongory_matcher *neg_m = compile_profiled(
      cond_pool, "{\"age\":{\"$ne\":0,\"$nin\":[1,2],\"$gt\":5}}", &prof_pool, &st);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(1280, st.aligned_bytes);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(32, st.alloc_count);
  neg_m->pool->free(neg_m->pool);

  mongory_regex_options_func_set(dummy_regex_opt_match);
  mongory_matcher *re_m = compile_profiled(
      cond_pool, "{\"name\":{\"$regex\":\"^a\",\"$options\":\"i\"}}", &prof_pool, &st);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(512, st.aligned_bytes);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(12, st.alloc_count);
  re_m->pool->free(re_m->pool);

  cond_pool->free(cond_pool);
}

void test_compile_footprint_large_in_hash_set(void) {
  mongory_memory_pool *cond_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(cond_pool);

  mongory_array *arr = mongory_array_new(cond_pool);
  TEST_ASSERT_NOT_NULL(arr);
  for (int i = 0; i < 500; i++) {
    arr->push(arr, mongory_value_wrap_i(cond_pool, i * 2));
  }
  mongory_table *op_tbl = mongory_table_new(cond_pool);
  op_tbl->set(op_tbl, "$in", mongory_value_wrap_a(cond_pool, arr));
  mongory_table *root_tbl = mongory_table_new(cond_pool);
  root_tbl->set(root_tbl, "code", mongory_value_wrap_t(cond_pool, op_tbl));
  mongory_value *cond = mongory_value_wrap_t(cond_pool, root_tbl);

  mongory_memory_pool *inner = mongory_memory_pool_new();
  mongory_memory_pool prof_pool;
  mongory_profile_pool_state st;
  mongory_profile_pool_init(&prof_pool, &st, inner);

  mongory_matcher *matcher = mongory_matcher_new(&prof_pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(matcher);
  TEST_ASSERT_NULL(prof_pool.error);
  /* 500 ints in hash set: 1024 slots * 24 bytes (~24 KB) + matcher structs, well under 40 KB */
  TEST_ASSERT_LESS_OR_EQUAL_UINT(40960, st.aligned_bytes);
  TEST_ASSERT_LESS_OR_EQUAL_UINT(32, st.alloc_count);

  mongory_table *hit_tbl = mongory_table_new(cond_pool);
  hit_tbl->set(hit_tbl, "code", mongory_value_wrap_i(cond_pool, 742));
  mongory_table *miss_tbl = mongory_table_new(cond_pool);
  miss_tbl->set(miss_tbl, "code", mongory_value_wrap_i(cond_pool, 743));

  mongory_profile_pool_reset_stats(&st);
  TEST_ASSERT_TRUE(mongory_matcher_match(matcher, mongory_value_wrap_t(cond_pool, hit_tbl)));
  TEST_ASSERT_FALSE(mongory_matcher_match(matcher, mongory_value_wrap_t(cond_pool, miss_tbl)));
  TEST_ASSERT_EQUAL_UINT(0, st.alloc_count);
  TEST_ASSERT_EQUAL_UINT(0, st.aligned_bytes);

  matcher->pool->free(matcher->pool);
  cond_pool->free(cond_pool);
}

void test_global_heap_zero_leak_and_reset_stability(void) {
  mongory_global_malloc_set(counting_malloc);
  mongory_global_free_set(counting_free);

  mongory_memory_pool *cond_pool = mongory_memory_pool_new();
  mongory_memory_pool *scratch_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(cond_pool);
  TEST_ASSERT_NOT_NULL(scratch_pool);

  mongory_value *cond = json_string_to_mongory_value(
      cond_pool, "{\"age\":{\"$gte\":18},\"status\":\"active\"}");
  mongory_value *doc = json_string_to_mongory_value(
      cond_pool, "{\"age\":22,\"status\":\"active\"}");
  mongory_matcher *matcher = mongory_matcher_new(cond_pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(matcher);

  size_t baseline_mallocs = g_malloc_calls;
  for (int i = 0; i < 500; i++) {
    TEST_ASSERT_TRUE(mongory_matcher_match(matcher, doc));
    scratch_pool->reset(scratch_pool);
  }
  TEST_ASSERT_EQUAL_UINT(baseline_mallocs, g_malloc_calls);

  scratch_pool->free(scratch_pool);
  cond_pool->free(cond_pool);
  TEST_ASSERT_EQUAL_UINT(g_malloc_calls, g_free_calls);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_compile_footprint_simple_queries);
  RUN_TEST(test_compile_footprint_composite_queries);
  RUN_TEST(test_compile_footprint_negation_lifting_and_regex_options);
  RUN_TEST(test_compile_footprint_large_in_hash_set);
  RUN_TEST(test_match_hot_path_zero_alloc);
  RUN_TEST(test_global_heap_zero_leak_and_reset_stability);
  return UNITY_END();
}

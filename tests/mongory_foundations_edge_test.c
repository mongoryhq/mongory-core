#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>
#include <mongory-core.h>
#include "../src/foundations/array_private.h"
#include "../src/foundations/config_private.h"
#include "../src/foundations/string_buffer.h"
#include "../src/foundations/utils.h"
#include "../src/matchers/external_matcher.h"
#include "test_helper.h"

static mongory_memory_pool *g_pool = NULL;
static mongory_regex_stringify_func g_saved_regex_stringify = NULL;

void setUp(void) {
  mongory_init();
  g_saved_regex_stringify = mongory_internal_regex_adapter.stringify_func;
  g_pool = mongory_memory_pool_new();
}

void tearDown(void) {
  mongory_regex_stringify_func_set(g_saved_regex_stringify);
  mongory_value_converter_shallow_convert_set(NULL);
  if (g_pool) {
    g_pool->free(g_pool);
    g_pool = NULL;
  }
  mongory_cleanup();
}

// ============================================================================
// 1. error.c: mongory_error_type_to_string (all enum values + default)
// ============================================================================

void test_error_type_to_string_all_values(void) {
  TEST_ASSERT_EQUAL_STRING("No Error", mongory_error_type_to_string(MONGORY_ERROR_NONE));
  TEST_ASSERT_EQUAL_STRING("Memory Allocation Error", mongory_error_type_to_string(MONGORY_ERROR_MEMORY));
  TEST_ASSERT_EQUAL_STRING("Invalid Type Error", mongory_error_type_to_string(MONGORY_ERROR_INVALID_TYPE));
  TEST_ASSERT_EQUAL_STRING("Out of Bounds Error", mongory_error_type_to_string(MONGORY_ERROR_OUT_OF_BOUNDS));
  TEST_ASSERT_EQUAL_STRING("Unsupported Operation Error", mongory_error_type_to_string(MONGORY_ERROR_UNSUPPORTED_OPERATION));
  TEST_ASSERT_EQUAL_STRING("Invalid Argument Error", mongory_error_type_to_string(MONGORY_ERROR_INVALID_ARGUMENT));
  TEST_ASSERT_EQUAL_STRING("I/O Error", mongory_error_type_to_string(MONGORY_ERROR_IO));
  TEST_ASSERT_EQUAL_STRING("Parse Error", mongory_error_type_to_string(MONGORY_ERROR_PARSE));
  TEST_ASSERT_EQUAL_STRING("Limit Exceeded Error", mongory_error_type_to_string(MONGORY_ERROR_LIMIT_EXCEEDED));
  TEST_ASSERT_EQUAL_STRING("Unknown Error", mongory_error_type_to_string(MONGORY_ERROR_UNKNOWN));
  TEST_ASSERT_EQUAL_STRING("Unknown Error Type", mongory_error_type_to_string((mongory_error_type)123456));
}

// ============================================================================
// 2. utils.c: mongory_validate_pool, validation macros & error_set guards
// ============================================================================

void test_validate_pool_and_macros_edge_cases(void) {
  TEST_ASSERT_FALSE(mongory_validate_pool(NULL));

  mongory_memory_pool bad_pool = {0};
  TEST_ASSERT_FALSE(mongory_validate_pool(&bad_pool));
  TEST_ASSERT_EQUAL_PTR(&MONGORY_ALLOC_ERROR, bad_pool.error);
  TEST_ASSERT_FALSE(mongory_validate_pool(&bad_pool));

  mongory_memory_pool *pool = g_pool;
  TEST_ASSERT_TRUE(mongory_validate_pool(pool));
  TEST_ASSERT_NULL(mongory_string_cpy(NULL, "abc"));
  TEST_ASSERT_NULL(mongory_string_cpy(pool, NULL));
  TEST_ASSERT_NULL(mongory_string_cpyf(NULL, "%s", "abc"));
  TEST_ASSERT_NULL(mongory_string_cpyf(pool, NULL));

  mongory_value *int_val = mongory_value_wrap_i(pool, 42);
  TEST_ASSERT_FALSE(MONGORY_VALIDATE_TABLE(pool, int_val));
  TEST_ASSERT_NOT_NULL(pool->error);
  pool->error = NULL;

  TEST_ASSERT_FALSE(MONGORY_VALIDATE_ARRAY(pool, int_val));
  TEST_ASSERT_NOT_NULL(pool->error);
  pool->error = NULL;

  TEST_ASSERT_FALSE(MONGORY_VALIDATE_STRING(pool, int_val));
  TEST_ASSERT_NOT_NULL(pool->error);
  pool->error = NULL;

  mongory_value *null_tbl = mongory_value_wrap_t(pool, NULL);
  TEST_ASSERT_FALSE(MONGORY_VALIDATE_TABLE(pool, null_tbl));
  TEST_ASSERT_NOT_NULL(pool->error);
  pool->error = NULL;

  mongory_value *null_arr = mongory_value_wrap_a(pool, NULL);
  TEST_ASSERT_FALSE(MONGORY_VALIDATE_ARRAY(pool, null_arr));
  TEST_ASSERT_NOT_NULL(pool->error);
  pool->error = NULL;

  mongory_value *null_str = mongory_value_wrap_s(pool, NULL);
  TEST_ASSERT_FALSE(MONGORY_VALIDATE_STRING(pool, null_str));
  TEST_ASSERT_NOT_NULL(pool->error);
  pool->error = NULL;

  mongory_error_set(NULL, MONGORY_ERROR_INVALID_ARGUMENT, "ignored");
  mongory_memory_pool no_alloc = {0};
  mongory_error_set(&no_alloc, MONGORY_ERROR_INVALID_ARGUMENT, "fallback");
  TEST_ASSERT_EQUAL_PTR(&MONGORY_ALLOC_ERROR, no_alloc.error);
}

// ============================================================================
// 3. config.c: regex stringify, matcher registry & shallow converter
// ============================================================================

static char *custom_regex_stringify(mongory_memory_pool *pool, mongory_value *value) {
  return mongory_string_cpyf(pool, "/%s/", value && value->data.regex ? (char *)value->data.regex : "");
}

static mongory_value *test_shallow_convert(mongory_memory_pool *pool, void *external_ptr) {
  int *num = (int *)external_ptr;
  return mongory_value_wrap_i(pool, num ? *num : 0);
}

void test_config_regex_stringify_and_shallow_convert(void) {
  mongory_memory_pool *pool = g_pool;

  mongory_matcher_register(NULL, NULL);
  TEST_ASSERT_NULL(mongory_matcher_build_func_get(NULL));

  mongory_value *rx_val = mongory_value_wrap_regex(pool, (void *)"^foo");
  TEST_ASSERT_NOT_NULL(rx_val);
  TEST_ASSERT_EQUAL_STRING("//", rx_val->to_str(rx_val, pool));

  mongory_matcher *rx_m = mongory_matcher_regex_new(pool, rx_val, NULL);
  TEST_ASSERT_NOT_NULL(rx_m);
  TEST_ASSERT_FALSE(mongory_matcher_match(rx_m, mongory_value_wrap_s(pool, "foobar")));

  mongory_regex_stringify_func_set(custom_regex_stringify);
  TEST_ASSERT_EQUAL_STRING("/^foo/", rx_val->to_str(rx_val, pool));

  mongory_value *dbl_val = mongory_value_wrap_d(pool, 3.25);
  char *dbl_str = dbl_val->to_str(dbl_val, pool);
  TEST_ASSERT_NOT_NULL(dbl_str);
  TEST_ASSERT_TRUE(strstr(dbl_str, "3.25") != NULL);

  int dummy = 77;
  mongory_value *ptr_val = mongory_value_wrap_ptr(pool, &dummy);
  TEST_ASSERT_NOT_NULL(ptr_val->to_str(ptr_val, pool));

  mongory_value *null_ptr_val = mongory_value_wrap_ptr(pool, NULL);
  TEST_ASSERT_NULL(null_ptr_val->to_str(null_ptr_val, pool));
  pool->error = NULL;

  mongory_value *null_val = mongory_value_wrap_n(pool, NULL);
  TEST_ASSERT_EQUAL_STRING("null", null_val->to_str(null_val, pool));

  mongory_value_converter_shallow_convert_set(test_shallow_convert);
  mongory_value *cond = MG_TABLE_WRAP(pool, 1, "score", MG_TABLE_WRAP(pool, 1, "$gte", mongory_value_wrap_i(pool, 50)));
  mongory_matcher *m = mongory_matcher_new(pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(m);

  mongory_memory_pool *rec_pool = mongory_memory_pool_new();
  mongory_value *rec = MG_TABLE_WRAP(rec_pool, 1, "score", mongory_value_wrap_ptr(rec_pool, &dummy));
  TEST_ASSERT_TRUE(mongory_matcher_match(m, rec));

  mongory_value *ptr_no_pool = mongory_value_wrap_ptr(rec_pool, &dummy);
  ptr_no_pool->pool = NULL;
  mongory_value *rec2 = MG_TABLE_WRAP(rec_pool, 1, "score", ptr_no_pool);
  rec2->pool = NULL;
  TEST_ASSERT_TRUE(mongory_matcher_match(m, rec2));
  rec_pool->free(rec_pool);
}

// ============================================================================
// 4. memory_pool, table, array & string_buffer NULL/limit guards
// ============================================================================

void test_foundations_null_and_limit_guards(void) {
  mongory_memory_pool *pool = g_pool;

  void *ext = malloc(64);
  TEST_ASSERT_NOT_NULL(ext);
  pool->trace(pool, ext, 64);
  pool->trace(pool, NULL, 0);

  mongory_memory_pool custom = {0};
  mongory_memory_pool_set_limits(&custom, 1024, 2048);
  TEST_ASSERT_EQUAL_UINT(0, mongory_memory_pool_total_bytes(&custom));
  TEST_ASSERT_EQUAL_UINT(0, mongory_memory_pool_total_bytes(NULL));

  mongory_table *t = mongory_table_new(pool);
  TEST_ASSERT_NOT_NULL(t);
  TEST_ASSERT_NULL(t->get(NULL, "a"));
  TEST_ASSERT_NULL(t->get(t, NULL));
  TEST_ASSERT_FALSE(t->set(NULL, "a", mongory_value_wrap_i(pool, 1)));
  TEST_ASSERT_FALSE(t->del(NULL, "a"));
  TEST_ASSERT_FALSE(t->del(t, NULL));
  TEST_ASSERT_FALSE(t->del(t, "missing"));
  TEST_ASSERT_FALSE(t->each(NULL, NULL, NULL));
  TEST_ASSERT_FALSE(t->each(t, NULL, NULL));

  mongory_table *t2 = mongory_table_new(pool);
  t2->set(t2, "k1", mongory_value_wrap_i(pool, 1));
  TEST_ASSERT_NOT_NULL(mongory_table_merge(t, t2));
  TEST_ASSERT_NOT_NULL(t->get(t, "k1"));
  TEST_ASSERT_NULL(mongory_table_merge(NULL, t2));
  t2->pool->error = NULL;
  TEST_ASSERT_NULL(mongory_table_merge(t, NULL));
  pool->error = NULL;

  // Hash-bucket collision chain deletion (exercises prev->next unlinking)
  mongory_table *coll_tbl = mongory_table_new(pool);
  TEST_ASSERT_NOT_NULL(coll_tbl);
  for (int i = 0; i < 40; i++) {
    char key[16];
    snprintf(key, sizeof(key), "col_%d", i);
    TEST_ASSERT_TRUE(coll_tbl->set(coll_tbl, key, mongory_value_wrap_i(pool, i)));
  }
  // Delete in insertion order (oldest keys sit at tail/middle of collision chains)
  for (int i = 0; i < 40; i++) {
    char key[16];
    snprintf(key, sizeof(key), "col_%d", i);
    TEST_ASSERT_TRUE(coll_tbl->del(coll_tbl, key));
    TEST_ASSERT_NULL(coll_tbl->get(coll_tbl, key));
    TEST_ASSERT_FALSE(coll_tbl->del(coll_tbl, key));
  }
  TEST_ASSERT_EQUAL_UINT(0, coll_tbl->count);

  mongory_array *a = mongory_array_new(pool);
  TEST_ASSERT_NOT_NULL(a);
  TEST_ASSERT_FALSE(a->each(NULL, NULL, NULL));
  TEST_ASSERT_FALSE(a->push(NULL, NULL));
  TEST_ASSERT_NULL(a->get(NULL, 0));
  TEST_ASSERT_FALSE(a->set(NULL, 0, NULL));
  TEST_ASSERT_FALSE(mongory_array_resize(NULL, 10));
  TEST_ASSERT_NULL(mongory_array_new_with_capacity(pool, SIZE_MAX));
  pool->error = NULL;

  a->push(a, NULL);
  a->push(a, mongory_value_wrap_i(pool, 7));
  TEST_ASSERT_FALSE(mongory_array_includes(NULL, mongory_value_wrap_i(pool, 7)));
  TEST_ASSERT_FALSE(mongory_array_includes(a, NULL));
  TEST_ASSERT_TRUE(mongory_array_includes(a, mongory_value_wrap_i(pool, 7)));
  TEST_ASSERT_FALSE(mongory_array_includes(a, mongory_value_wrap_i(pool, 99)));

  TEST_ASSERT_NULL(mongory_string_buffer_cstr(NULL));
  mongory_string_buffer *sb = mongory_string_buffer_new(pool);
  TEST_ASSERT_NOT_NULL(sb);
  mongory_string_buffer_append(sb, "hello");
  mongory_string_buffer_append(sb, NULL);
  mongory_string_buffer_appendf(sb, " %d", 42);
  mongory_string_buffer_appendf(sb, NULL);
  TEST_ASSERT_EQUAL_STRING("hello 42", mongory_string_buffer_cstr(sb));
  mongory_string_buffer_clear(sb);
  TEST_ASSERT_EQUAL_STRING("", mongory_string_buffer_cstr(sb));
  mongory_string_buffer_clear(NULL);
}

// ============================================================================
// 5. value.c: compare edges, type helpers & unsupported values
// ============================================================================

void test_value_compare_and_type_helper_edges(void) {
  mongory_memory_pool *pool = g_pool;

  mongory_value *v_nan = mongory_value_wrap_d(pool, NAN);
  mongory_value *v_i = mongory_value_wrap_i(pool, 1);
  mongory_value *v_s = mongory_value_wrap_s(pool, "1");
  mongory_value *v_b = mongory_value_wrap_b(pool, true);
  mongory_value *v_u = mongory_value_wrap_u(pool, (void *)v_i);
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, v_nan->comp(v_nan, v_i));
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, v_i->comp(v_i, v_s));
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, v_b->comp(v_b, v_i));
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, v_u->comp(v_u, v_i));
  TEST_ASSERT_NOT_NULL(v_u->to_str(v_u, pool));

  mongory_value *a1 = MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_i(pool, 1), mongory_value_wrap_i(pool, 2));
  mongory_value *a2 = MG_ARRAY_WRAP(pool, 1, mongory_value_wrap_i(pool, 1));
  mongory_value *a3 = MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_i(pool, 1), mongory_value_wrap_i(pool, 3));
  mongory_value *a4 = MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_i(pool, 1), mongory_value_wrap_s(pool, "x"));
  TEST_ASSERT_NOT_EQUAL(0, a1->comp(a1, a2));
  TEST_ASSERT_NOT_EQUAL(0, a1->comp(a1, a3));
  TEST_ASSERT_NOT_EQUAL(0, a1->comp(a1, a4));
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, a1->comp(a1, v_i));

  // Array comparison with NULL / MONGORY_TYPE_NULL elements
  mongory_value *a_null_1 = MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_n(pool, NULL), mongory_value_wrap_i(pool, 1));
  mongory_value *a_null_2 = MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_n(pool, NULL), mongory_value_wrap_i(pool, 1));
  mongory_value *a_nonnull = MG_ARRAY_WRAP(pool, 2, mongory_value_wrap_i(pool, 1), mongory_value_wrap_i(pool, 1));
  TEST_ASSERT_EQUAL_INT(0, a_null_1->comp(a_null_1, a_null_2));
  TEST_ASSERT_TRUE(a_null_1->comp(a_null_1, a_nonnull) < 0);
  TEST_ASSERT_TRUE(a_nonnull->comp(a_nonnull, a_null_1) > 0);

  mongory_value *t1 = MG_TABLE_WRAP(pool, 2, "a", mongory_value_wrap_i(pool, 1), "b", mongory_value_wrap_i(pool, 2));
  mongory_value *t1_eq = MG_TABLE_WRAP(pool, 2, "a", mongory_value_wrap_i(pool, 1), "b", mongory_value_wrap_i(pool, 2));
  mongory_value *t2 = MG_TABLE_WRAP(pool, 1, "a", mongory_value_wrap_i(pool, 1));
  mongory_value *t3 = MG_TABLE_WRAP(pool, 2, "a", mongory_value_wrap_i(pool, 1), "c", mongory_value_wrap_i(pool, 2));
  mongory_value *t4 = MG_TABLE_WRAP(pool, 2, "a", mongory_value_wrap_i(pool, 1), "b", mongory_value_wrap_i(pool, 9));
  TEST_ASSERT_EQUAL_INT(0, t1->comp(t1, t1_eq));
  TEST_ASSERT_NOT_EQUAL(0, t1->comp(t1, t2));
  TEST_ASSERT_NOT_EQUAL(0, t1->comp(t1, t3));
  TEST_ASSERT_NOT_EQUAL(0, t1->comp(t1, t4));
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, t1->comp(t1, v_i));

  mongory_value *s_a = mongory_value_wrap_s(pool, "abc");
  mongory_value *s_b = mongory_value_wrap_s(pool, "abd");
  TEST_ASSERT_TRUE(s_a->comp(s_a, s_b) < 0);
  TEST_ASSERT_TRUE(s_b->comp(s_b, s_a) > 0);
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, s_a->comp(s_a, v_i));

  mongory_value *b_t = mongory_value_wrap_b(pool, true);
  mongory_value *b_f = mongory_value_wrap_b(pool, false);
  TEST_ASSERT_TRUE(b_t->comp(b_t, b_f) > 0);
  TEST_ASSERT_TRUE(b_f->comp(b_f, b_t) < 0);

  mongory_value *v_null = mongory_value_wrap_n(pool, NULL);
  TEST_ASSERT_EQUAL_INT(0, v_null->comp(v_null, mongory_value_wrap_n(pool, NULL)));
  TEST_ASSERT_EQUAL_INT(mongory_value_compare_fail, v_null->comp(v_null, v_i));

  TEST_ASSERT_EQUAL_STRING("NullValuePtr", mongory_type_to_string(NULL));
  TEST_ASSERT_NULL(mongory_value_extract(NULL));
  mongory_value fake_unknown = {0};
  fake_unknown.type = (mongory_type)99999;
  TEST_ASSERT_EQUAL_STRING("UnknownType", mongory_type_to_string(&fake_unknown));
  TEST_ASSERT_NULL(mongory_value_extract(&fake_unknown));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_error_type_to_string_all_values);
  RUN_TEST(test_validate_pool_and_macros_edge_cases);
  RUN_TEST(test_config_regex_stringify_and_shallow_convert);
  RUN_TEST(test_foundations_null_and_limit_guards);
  RUN_TEST(test_value_compare_and_type_helper_edges);
  return UNITY_END();
}

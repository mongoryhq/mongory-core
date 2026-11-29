#include "../src/matchers/base_matcher.h"
#include "../src/matchers/existence_matcher.h"
#include "mongory-core.h"
#include "test_helper.h"
#include "unity.h"

mongory_memory_pool *pool;
void setUp(void) {
  pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(pool);
}

void tearDown(void) {
  if (pool != NULL) {
    pool->free(pool);
    pool = NULL;
  }
}

void test_exists_matcher_true(void) {
  mongory_value *condition = mongory_value_wrap_b(pool, true);
  mongory_matcher *matcher = mongory_matcher_exists_new(pool, condition, NULL);
  TEST_ASSERT_NOT_NULL(matcher);
  TEST_ASSERT_NULL(pool->error);

  mongory_value *value = mongory_value_wrap_i(pool, 42);
  TEST_ASSERT_TRUE(matcher->match(matcher, value));

  value = NULL;
  TEST_ASSERT_FALSE(matcher->match(matcher, value));
}

void test_exists_matcher_false(void) {
  mongory_value *condition = mongory_value_wrap_b(pool, false);
  mongory_matcher *matcher = mongory_matcher_exists_new(pool, condition, NULL);
  TEST_ASSERT_NOT_NULL(matcher);
  TEST_ASSERT_NULL(pool->error);

  mongory_value *value = mongory_value_wrap_i(pool, 42);
  TEST_ASSERT_FALSE(matcher->match(matcher, value));

  value = NULL;
  TEST_ASSERT_TRUE(matcher->match(matcher, value));
}

void test_exists_matcher_invalid_condition(void) {
  mongory_value *condition = mongory_value_wrap_i(pool, 42);
  mongory_matcher *matcher = mongory_matcher_exists_new(pool, condition, NULL);
  TEST_ASSERT_NULL(matcher);
  TEST_ASSERT_NOT_NULL(pool->error);
  TEST_ASSERT_EQUAL(MONGORY_ERROR_INVALID_ARGUMENT, pool->error->type);
  TEST_ASSERT_EQUAL_STRING("$exists condition must be a boolean value.", pool->error->message);
}

void test_present_matcher_true(void) {
  mongory_value *condition = mongory_value_wrap_b(pool, true);
  mongory_matcher *matcher = mongory_matcher_present_new(pool, condition, NULL);
  TEST_ASSERT_NOT_NULL(matcher);
  TEST_ASSERT_NULL(pool->error);
  mongory_value *value = mongory_value_wrap_i(pool, 42);
  TEST_ASSERT_TRUE(matcher->match(matcher, value));

  value = NULL;
  TEST_ASSERT_FALSE(matcher->match(matcher, value));
}

void test_present_matcher_false(void) {
  mongory_value *condition = mongory_value_wrap_b(pool, false);
  mongory_matcher *matcher = mongory_matcher_present_new(pool, condition, NULL);
  TEST_ASSERT_NOT_NULL(matcher);
  TEST_ASSERT_NULL(pool->error);

  mongory_value *value = mongory_value_wrap_i(pool, 42);
  TEST_ASSERT_FALSE(matcher->match(matcher, value));

  value = NULL;
  TEST_ASSERT_TRUE(matcher->match(matcher, value));
}

void test_present_matcher_invalid_condition(void) {
  mongory_value *condition = mongory_value_wrap_i(pool, 42);
  mongory_matcher *matcher = mongory_matcher_present_new(pool, condition, NULL);
  TEST_ASSERT_NULL(matcher);
  TEST_ASSERT_NOT_NULL(pool->error);
  TEST_ASSERT_EQUAL(MONGORY_ERROR_INVALID_ARGUMENT, pool->error->type);
  TEST_ASSERT_EQUAL_STRING("$present condition must be a boolean value.", pool->error->message);
}

void test_nested_exists_false_missing_parents(void) {
  mongory_value *cond = json_string_to_mongory_value(pool, "{\"a.b.c\":{\"$exists\":false}}");
  TEST_ASSERT_NOT_NULL(cond);
  mongory_matcher *matcher = mongory_matcher_new(pool, cond, NULL);
  TEST_ASSERT_NOT_NULL(matcher);

  TEST_ASSERT_TRUE(mongory_matcher_match(matcher, json_string_to_mongory_value(pool, "{}")));
  TEST_ASSERT_TRUE(mongory_matcher_match(matcher, json_string_to_mongory_value(pool, "{\"a\":{}}")));
  TEST_ASSERT_TRUE(mongory_matcher_match(matcher, json_string_to_mongory_value(pool, "{\"a\":null}")));
  TEST_ASSERT_TRUE(mongory_matcher_match(matcher, json_string_to_mongory_value(pool, "{\"a\":123}")));
  TEST_ASSERT_TRUE(mongory_matcher_match(matcher, json_string_to_mongory_value(pool, "{\"a\":{\"b\":{}}}")));
  TEST_ASSERT_FALSE(mongory_matcher_match(matcher, json_string_to_mongory_value(pool, "{\"a\":{\"b\":{\"c\":null}}}")));
  TEST_ASSERT_FALSE(mongory_matcher_match(matcher, json_string_to_mongory_value(pool, "null")));

  mongory_value *siblings = json_string_to_mongory_value(pool, "{\"a.b.c\":{\"$exists\":false},\"a.b.d\":{\"$exists\":false}}");
  mongory_matcher *sm = mongory_matcher_new(pool, siblings, NULL);
  TEST_ASSERT_NOT_NULL(sm);
  TEST_ASSERT_TRUE(mongory_matcher_match(sm, json_string_to_mongory_value(pool, "{}")));
  TEST_ASSERT_FALSE(mongory_matcher_match(sm, json_string_to_mongory_value(pool, "{\"a\":{\"b\":{\"c\":1}}}")));

  mongory_value *em_cond = json_string_to_mongory_value(pool, "{\"items\":{\"$elemMatch\":{\"a.b\":{\"$exists\":false}}}}");
  mongory_matcher *em = mongory_matcher_new(pool, em_cond, NULL);
  TEST_ASSERT_NOT_NULL(em);
  TEST_ASSERT_FALSE(mongory_matcher_match(em, json_string_to_mongory_value(pool, "{\"items\":[null]}")));
  TEST_ASSERT_TRUE(mongory_matcher_match(em, json_string_to_mongory_value(pool, "{\"items\":[{}]}")));
}

int main(void) {
  UNITY_BEGIN();
  mongory_init();
  RUN_TEST(test_exists_matcher_true);
  RUN_TEST(test_exists_matcher_false);
  RUN_TEST(test_exists_matcher_invalid_condition);
  RUN_TEST(test_present_matcher_true);
  RUN_TEST(test_present_matcher_false);
  RUN_TEST(test_present_matcher_invalid_condition);
  RUN_TEST(test_nested_exists_false_missing_parents);
  mongory_cleanup();
  return UNITY_END();
}

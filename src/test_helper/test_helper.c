#ifndef MONGORY_TEST_HELPER_C
#define MONGORY_TEST_HELPER_C

#include "test_helper.h"
#include "../../src/matchers/base_matcher.h"
#include "../../tests/unity/unity.h"
#include <limits.h>
#include <mongory-core.h>
#include <mongory-core/foundations/memory_pool.h>
#include <mongory-core/foundations/value.h>
#include "../foundations/utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
#include "../foundations/string_buffer.h"

static mongory_memory_pool *test_pool = NULL;

static inline mongory_value *
yyjson_to_mongory_value_convert_recursive(mongory_memory_pool *pool, yyjson_val *root,
                                          mongory_value *(*convert_func)(mongory_memory_pool *pool, yyjson_val *root)) {
  if (!root) {
    return NULL;
  }

  mongory_value *value = NULL;
  mongory_array *array = NULL;
  mongory_table *table = NULL;

  switch (yyjson_get_type(root)) {
  case YYJSON_TYPE_ARR: {
    array = mongory_array_new(pool);
    value = mongory_value_wrap_a(pool, array);
    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(root, idx, max, item) {
      array->push(array, convert_func(pool, item));
    }
    break;
  }
  case YYJSON_TYPE_OBJ: {
    table = mongory_table_new(pool);
    value = mongory_value_wrap_t(pool, table);
    size_t idx, max;
    yyjson_val *key, *val;
    yyjson_obj_foreach(root, idx, max, key, val) {
      table->set(table, (char *)yyjson_get_str(key), convert_func(pool, val));
    }
    break;
  }
  case YYJSON_TYPE_STR:
    value = mongory_value_wrap_s(pool, (char *)yyjson_get_str(root));
    break;
  case YYJSON_TYPE_NUM:
    if (yyjson_is_sint(root)) {
      value = mongory_value_wrap_i(pool, yyjson_get_sint(root));
    } else if (yyjson_is_uint(root)) {
      uint64_t u = yyjson_get_uint(root);
      if (u <= (uint64_t)INT64_MAX) {
        value = mongory_value_wrap_i(pool, (int64_t)u);
      } else {
        value = mongory_value_wrap_d(pool, (double)u);
      }
    } else {
      value = mongory_value_wrap_d(pool, yyjson_get_real(root));
    }
    break;
  case YYJSON_TYPE_BOOL:
    value = mongory_value_wrap_b(pool, yyjson_get_bool(root));
    break;
  case YYJSON_TYPE_NULL:
    value = mongory_value_wrap_n(pool, NULL);
    break;
  default:
    fprintf(stderr, "Unsupported JSON type: %u\n", (unsigned)yyjson_get_type(root));
    break;
  }
  return value;
}

mongory_value *yyjson_to_mongory_value_deep_convert(mongory_memory_pool *pool, yyjson_val *root) {
  return yyjson_to_mongory_value_convert_recursive(pool, root, yyjson_to_mongory_value_deep_convert);
}

static inline mongory_value *yyjson_to_mongory_value_ptr(mongory_memory_pool *pool, yyjson_val *root) {
  return mongory_value_wrap_ptr(pool, root);
}

mongory_value *yyjson_to_mongory_value_shallow_convert(mongory_memory_pool *pool, yyjson_val *root) {
  return yyjson_to_mongory_value_convert_recursive(pool, root, yyjson_to_mongory_value_ptr);
}

mongory_value *json_string_to_mongory_value(mongory_memory_pool *pool, const char *json) {
  if (!json) {
    return NULL;
  }

  yyjson_read_err err;
  yyjson_doc *doc = yyjson_read_opts((char *)json, strlen(json), 0, NULL, &err);
  if (!doc) {
    fprintf(stderr, "JSON Parse Error: %s (pos %zu)\n", err.msg ? err.msg : "unknown", err.pos);
    return NULL;
  }

  mongory_value *value = yyjson_to_mongory_value_deep_convert(pool, yyjson_doc_get_root(doc));
  yyjson_doc_free(doc);
  return value;
}

mongory_value *json_to_mongory_value_from_file(mongory_memory_pool *pool, const char *filename) {
  yyjson_read_err err;
  yyjson_doc *doc = yyjson_read_file(filename, 0, NULL, &err);
  if (!doc) {
    fprintf(stderr, "Failed to parse JSON file %s: %s (pos %zu)\n", filename, err.msg ? err.msg : "unknown", err.pos);
    return NULL;
  }

  mongory_value *value = yyjson_to_mongory_value_deep_convert(pool, yyjson_doc_get_root(doc));
  yyjson_doc_free(doc);
  return value;
}

typedef struct mongory_test_execute_context {
  mongory_matcher *matcher;
  int index;
  bool enable_trace;
  bool enable_explain;
  bool show_progress;
} mongory_test_execute_context;

bool execute_test_record(mongory_value *test_record, void *acc) {
  mongory_test_execute_context *context = (mongory_test_execute_context *)acc;
  mongory_string_buffer *record_buffer = mongory_string_buffer_new(test_record->pool);
  mongory_string_buffer_append(record_buffer, test_record->to_str(test_record, test_record->pool));
  if (context->show_progress) {
    printf("Running test record: %d -> %s\n", context->index, mongory_string_buffer_cstr(record_buffer));
  }
  mongory_matcher *matcher = context->matcher;
  mongory_value *data_value = test_record->data.t->get(test_record->data.t, "data");
  mongory_value *expected_value = test_record->data.t->get(test_record->data.t, "expected");
  bool expected = expected_value->data.b;
  TEST_ASSERT_NOT_NULL(data_value);
  TEST_ASSERT_NOT_NULL(expected_value);

  bool result;
  if (context->enable_trace) {
    result = mongory_matcher_trace(matcher, data_value);
  } else {
    result = matcher->match(matcher, data_value);
  }
  if (expected != result) {
    printf("Test failed\n");
  }
  TEST_ASSERT_EQUAL(expected, result);
  context->index++;
  return true;
}

bool execute_each_test_case(mongory_value *test_case, void *acc) {
  mongory_test_context *context = (mongory_test_context *)acc;
  mongory_value *description_value = test_case->data.t->get(test_case->data.t, "description");
  mongory_value *condition_value = test_case->data.t->get(test_case->data.t, "condition");
  mongory_value *records_value = test_case->data.t->get(test_case->data.t, "records");
  TEST_ASSERT_NOT_NULL(description_value);
  if (context->show_progress) {
    printf("====\n");
    printf("Running test case: %s\n", description_value->data.s);
  }
  TEST_ASSERT_NOT_NULL(condition_value);
  TEST_ASSERT_NOT_NULL(records_value);
  mongory_memory_pool *matcher_pool = mongory_memory_pool_new();
  mongory_matcher *matcher = context->matcher_build_func(matcher_pool, condition_value, NULL);
  TEST_ASSERT_NOT_NULL(matcher);
  TEST_ASSERT_NULL(matcher_pool->error);
  mongory_array *records = records_value->data.a;
  mongory_test_execute_context execute_context = {matcher, 0, context->enable_trace, context->enable_explain, context->show_progress};
  records->each(records, &execute_context, execute_test_record);
  if (context->enable_explain) {
    mongory_memory_pool *stdout_pool = mongory_memory_pool_new();
    mongory_matcher_explain(matcher, stdout_pool);
    stdout_pool->free(stdout_pool);
  }
  matcher->pool->free(matcher->pool);
  return true;
}

void execute_test_case(char *file_name, mongory_test_context *context) {
  mongory_value *parsed = json_to_mongory_value_from_file(get_test_pool(), file_name);
  TEST_ASSERT_NOT_NULL(parsed);
  mongory_array *test_cases = parsed->data.a;
  TEST_ASSERT_NOT_NULL(test_cases);
  test_cases->each(test_cases, context, execute_each_test_case);
}

void setup_test_environment(void) {
  test_pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(test_pool);
}

void teardown_test_environment(void) {
  if (test_pool) {
    test_pool->free(test_pool);
    test_pool = NULL;
  }
}

mongory_memory_pool *get_test_pool(void) { return test_pool; }

static void *profile_pool_alloc(mongory_memory_pool *pool, size_t size) {
  mongory_profile_pool_state *st = (mongory_profile_pool_state *)pool->ctx;
  st->alloc_count++;
  st->requested_bytes += size;
  st->aligned_bytes += (size + 7u) & ~(size_t)7u;
  if (size > st->max_single_alloc) {
    st->max_single_alloc = size;
  }
  void *ptr = st->inner->alloc(st->inner, size);
  pool->error = st->inner->error;
  return ptr;
}

static void profile_pool_trace(mongory_memory_pool *pool, void *ptr, size_t size) {
  mongory_profile_pool_state *st = (mongory_profile_pool_state *)pool->ctx;
  st->trace_count++;
  st->traced_bytes += size;
  st->inner->trace(st->inner, ptr, size);
  pool->error = st->inner->error;
}

static void profile_pool_reset(mongory_memory_pool *pool) {
  mongory_profile_pool_state *st = (mongory_profile_pool_state *)pool->ctx;
  st->reset_count++;
  st->inner->reset(st->inner);
  pool->error = st->inner->error;
}

static void profile_pool_free(mongory_memory_pool *pool) {
  mongory_profile_pool_state *st = (mongory_profile_pool_state *)pool->ctx;
  if (st->inner != NULL) {
    st->inner->free(st->inner);
    st->inner = NULL;
  }
}

void mongory_profile_pool_reset_stats(mongory_profile_pool_state *state) {
  state->alloc_count = 0;
  state->requested_bytes = 0;
  state->aligned_bytes = 0;
  state->max_single_alloc = 0;
  state->trace_count = 0;
  state->traced_bytes = 0;
  state->reset_count = 0;
}

void mongory_profile_pool_init(mongory_memory_pool *out, mongory_profile_pool_state *state,
                               mongory_memory_pool *inner) {
  state->inner = inner;
  mongory_profile_pool_reset_stats(state);
  out->alloc = profile_pool_alloc;
  out->trace = profile_pool_trace;
  out->reset = profile_pool_reset;
  out->free = profile_pool_free;
  out->ctx = state;
  out->error = NULL;
}

#endif // MONGORY_TEST_HELPER_C
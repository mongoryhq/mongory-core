#ifndef MONGORY_TEST_HELPER_H
#define MONGORY_TEST_HELPER_H

#include "../src/foundations/config_private.h"
#include <mongory-core.h>
#include <yyjson.h>

// JSON convert functions
mongory_value *json_string_to_mongory_value(mongory_memory_pool *pool, const char *json);
mongory_value *json_to_value_from_file(mongory_memory_pool *pool, const char *filename);
mongory_value *yyjson_to_mongory_value_deep_convert(mongory_memory_pool *pool, yyjson_val *root);
mongory_value *yyjson_to_mongory_value_shallow_convert(mongory_memory_pool *pool, yyjson_val *root);

// Test helper functions
void setup_test_environment(void);
void teardown_test_environment(void);
mongory_memory_pool *get_test_pool(void);

typedef struct mongory_test_context {
  mongory_matcher_build_func matcher_build_func;
  bool enable_trace;
  bool enable_explain;
  bool show_progress;
} mongory_test_context;

void execute_test_case(char *file_name, mongory_test_context *context);

// Memory profiling wrapper pool
typedef struct mongory_profile_pool_state {
  mongory_memory_pool *inner;
  size_t alloc_count;
  size_t requested_bytes;
  size_t aligned_bytes;
  size_t max_single_alloc;
  size_t trace_count;
  size_t traced_bytes;
  size_t reset_count;
} mongory_profile_pool_state;

void mongory_profile_pool_init(mongory_memory_pool *out, mongory_profile_pool_state *state,
                               mongory_memory_pool *inner);
void mongory_profile_pool_reset_stats(mongory_profile_pool_state *state);

#endif // MONGORY_TEST_HELPER_H

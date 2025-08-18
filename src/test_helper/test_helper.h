/**
 * @file test_helper.h
 * @brief Test utilities for Mongory Core testing suite.
 *
 * Provides JSON-to-mongory_value converters, test environment setup,
 * assertion helpers, and test case execution framework. This header is
 * internal to the testing infrastructure.
 */
#ifndef MONGORY_TEST_HELPER_H
#define MONGORY_TEST_HELPER_H

#include "../src/foundations/config_private.h"
#include <cjson/cJSON.h>
#include <mongory-core.h>

/** @name JSON Conversion Functions
 *  Convert JSON strings or cJSON objects to mongory_value.
 * @{
 */

/**
 * @brief Parses a JSON string and converts it to a mongory_value.
 * @param pool Memory pool for allocations.
 * @param json Null-terminated JSON string.
 * @return mongory_value* The converted value, or NULL on parse failure.
 */
mongory_value *json_string_to_mongory_value(mongory_memory_pool *pool, const char *json);

/**
 * @brief Reads a JSON file and converts it to a mongory_value.
 * @param pool Memory pool for allocations.
 * @param filename Path to the JSON file.
 * @return mongory_value* The converted value, or NULL on file/parse failure.
 */
mongory_value *json_to_value_from_file(mongory_memory_pool *pool, const char *filename);

/**
 * @brief Converts a cJSON object to mongory_value with deep conversion.
 * @param pool Memory pool for allocations.
 * @param root The cJSON object to convert.
 * @return mongory_value* The converted value, or NULL on failure.
 */
mongory_value *cjson_to_mongory_value_deep_convert(mongory_memory_pool *pool, cJSON *root);

/**
 * @brief Converts a cJSON object to mongory_value with shallow conversion.
 * @param pool Memory pool for allocations.
 * @param root The cJSON object to convert.
 * @return mongory_value* The converted value, or NULL on failure.
 */
mongory_value *cjson_to_mongory_value_shallow_convert(mongory_memory_pool *pool, cJSON *root);
/** @} */

/** @name Test Environment Setup
 * @{
 */
/**
 * @brief Initializes the test environment (calls mongory_init, etc.).
 */
void setup_test_environment(void);

/**
 * @brief Cleans up the test environment (calls mongory_cleanup, etc.).
 */
void teardown_test_environment(void);

/**
 * @brief Returns a test memory pool (created by setup).
 */
mongory_memory_pool *get_test_pool(void);
/** @} */

/**
 * @struct mongory_test_context
 * @brief Configuration for running a test case.
 */
typedef struct mongory_test_context {
  mongory_matcher_build_func matcher_build_func; /**< Matcher factory to use. */
  bool enable_trace;                              /**< Whether to enable trace output. */
  bool enable_explain;                            /**< Whether to enable explanation output. */
  bool show_progress;                             /**< Whether to show progress info. */
} mongory_test_context;

/**
 * @brief Executes a JSON-based test case from a file.
 * @param file_name Path to the test JSON file.
 * @param context Test configuration context.
 */
void execute_test_case(char *file_name, mongory_test_context *context);

/** @name Assertion Helpers
 * @{
 */
/**
 * @brief Asserts that two mongory_value instances are equal.
 */
void assert_value_equals(mongory_value *expected, mongory_value *actual);

/**
 * @brief Asserts that two mongory_value instances are not equal.
 */
void assert_value_not_equals(mongory_value *expected, mongory_value *actual);

/**
 * @brief Asserts that a mongory_value is NULL.
 */
void assert_value_is_null(mongory_value *value);

/**
 * @brief Asserts that a mongory_value is not NULL.
 */
void assert_value_is_not_null(mongory_value *value);
/** @} */

#endif // MONGORY_TEST_HELPER_H

#ifndef MONGORY_MATCHER_H
#define MONGORY_MATCHER_H

/**
 * @file matcher.h
 * @brief Defines the core mongory_matcher structure and related types.
 *
 * This file provides the basic structure for all matchers in the Mongory
 * library. A matcher is responsible for determining if a given `mongory_value`
 * meets certain criteria defined by a `condition`.
 */

#include "mongory-core/foundations/array.h" // For mongory_array (used in context)
#include "mongory-core/foundations/memory_pool.h"
#include "mongory-core/foundations/value.h"

// Forward declaration for the main matcher structure.
typedef struct mongory_matcher mongory_matcher;
/**
 * @brief Creates a new generic matcher instance.
 *
 * This function is the high-level entry point. The implementation currently
 * delegates to `mongory_matcher_table_cond_new`, which expects a table-like
 * condition (akin to a query document).
 *
 * @param pool The memory pool to use for the matcher's allocations.
 * @param condition The condition (usually a `mongory_table` wrapped in
 * `mongory_value`).
 * @param extern_ctx Optional opaque context for custom/external matchers (e.g.,
 * integration from another language or runtime). Pass NULL if unused.
 * @return mongory_matcher* The newly created matcher, or NULL on failure.
 */
mongory_matcher *mongory_matcher_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx);

/**
 * @brief Matches a value against a matcher.
 * @param matcher The matcher to match against.
 * @param value The value to match.
 * @return True if the value matches the matcher, false otherwise.
 */
bool mongory_matcher_match(mongory_matcher *matcher, mongory_value *value);

/**
 * @brief Generates a human-readable explanation for a matcher.
 * @param matcher The matcher to explain.
 * @param temp_pool A temporary pool used during formatting.
 */
void mongory_matcher_explain(mongory_matcher *matcher, mongory_memory_pool *temp_pool);

/**
 * @brief Runs a match with tracing enabled and prints the trace.
 * @param matcher The matcher.
 * @param value The value being matched.
 * @return bool The match result.
 */
bool mongory_matcher_trace(mongory_matcher *matcher, mongory_value *value);

/**
 * @brief Prints the trace messages collected by the matcher.
 * @param matcher The matcher to print the trace of.
 */
void mongory_matcher_print_trace(mongory_matcher *matcher);

/**
 * @brief Enables tracing on a matcher.
 * @param matcher The matcher to enable tracing on.
 * @param temp_pool Temporary pool used for trace buffers.
 */
void mongory_matcher_enable_trace(mongory_matcher *matcher, mongory_memory_pool *temp_pool);

/**
 * @brief Disables tracing on a matcher and clears internal trace state.
 * @param matcher The matcher to disable tracing on.
 */
void mongory_matcher_disable_trace(mongory_matcher *matcher);

#endif /* MONGORY_MATCHER_H */

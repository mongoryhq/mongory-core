/**
 * @file matcher_explainable.h
 * @brief Internal interface for matcher explanation functionality.
 *
 * Provides structures and functions for generating human-readable explanations
 * of matcher logic. This is used by the trace and explain functionality.
 * This header is internal to the matcher module.
 */
#ifndef MONGORY_MATCHER_EXPLAINABLE_H
#define MONGORY_MATCHER_EXPLAINABLE_H

#include "mongory-core/matchers/matcher.h"
#include <mongory-core.h>

/**
 * @struct mongory_matcher_explain_context
 * @brief Context information for generating matcher explanations.
 */
typedef struct mongory_matcher_explain_context {
  mongory_memory_pool *pool; /**< Pool for temporary string allocations. */
  int count;                  /**< Current explanation item count. */
  int total;                  /**< Total number of items to explain. */
  char *prefix;               /**< Indentation/prefix for nested explanations. */
} mongory_matcher_explain_context;

/**
 * @brief Function pointer type for a matcher's explanation logic.
 * @param matcher The matcher to explain.
 * @param ctx The context to use for the explanation.
 */
typedef void (*mongory_matcher_explain_func)(struct mongory_matcher *matcher, mongory_matcher_explain_context *ctx);

/**
 * @brief Generates a title string for a matcher.
 * @param matcher The matcher to generate a title for.
 * @param pool Memory pool for string allocation.
 * @return char* A pool-allocated title string.
 */
char *mongory_matcher_title(struct mongory_matcher *matcher, mongory_memory_pool *pool);

/**
 * @brief Generates a title string for a matcher including field information.
 * @param matcher The matcher to generate a title for.
 * @param pool Memory pool for string allocation.
 * @return char* A pool-allocated title string with field info.
 */
char *mongory_matcher_title_with_field(struct mongory_matcher *matcher, mongory_memory_pool *pool);

/**
 * @brief Base explanation implementation for simple matchers.
 */
void mongory_matcher_base_explain(struct mongory_matcher *matcher, mongory_matcher_explain_context *ctx);

/**
 * @brief Explanation implementation for composite matchers.
 */
void mongory_matcher_composite_explain(struct mongory_matcher *matcher, mongory_matcher_explain_context *ctx);

/**
 * @brief Explanation implementation using traversal.
 */
void mongory_matcher_traverse_explain(struct mongory_matcher *matcher, mongory_matcher_explain_context *ctx);

/**
 * @brief Explanation implementation for field matchers.
 */
void mongory_matcher_field_explain(struct mongory_matcher *matcher, mongory_matcher_explain_context *ctx);

/**
 * @brief Explanation implementation for literal matchers.
 */
void mongory_matcher_literal_explain(struct mongory_matcher *matcher, mongory_matcher_explain_context *ctx);

#endif /* MONGORY_MATCHER_EXPLAINABLE_H */

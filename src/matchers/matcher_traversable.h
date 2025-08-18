/**
 * @file matcher_traversable.h
 * @brief Internal interface for matcher tree traversal functionality.
 *
 * Provides structures and functions for traversing matcher hierarchies,
 * used by features like tracing and explanation. This header is internal
 * to the matcher module.
 */
#ifndef MONGORY_MATCHER_TRAVERSABLE_H
#define MONGORY_MATCHER_TRAVERSABLE_H

#include "mongory-core/matchers/matcher.h"

/**
 * @struct mongory_matcher_traverse_context
 * @brief Context for traversing a matcher tree.
 */
typedef struct mongory_matcher_traverse_context {
  mongory_memory_pool *pool; /**< Pool for temporary allocations during traversal. */
  int level;                  /**< Current nesting level. */
  int count;                  /**< Current item count in traversal. */
  int total;                  /**< Total items to traverse. */
  void *acc;                  /**< Accumulator/user data passed through traversal. */
  bool (*callback)(mongory_matcher *matcher, struct mongory_matcher_traverse_context *ctx); /**< Callback for each matcher visited. */
} mongory_matcher_traverse_context;

/**
 * @brief Function pointer type for matcher traversal implementations.
 * @param matcher The matcher to traverse.
 * @param ctx The traversal context.
 * @return bool True to continue traversal, false to stop.
 */
typedef bool (*mongory_matcher_traverse_func)(mongory_matcher *matcher, mongory_matcher_traverse_context *ctx);

/**
 * @brief Traversal implementation for leaf matchers (no children).
 */
bool mongory_matcher_leaf_traverse(mongory_matcher *matcher, mongory_matcher_traverse_context *ctx);

/**
 * @brief Traversal implementation for composite matchers (has children).
 */
bool mongory_matcher_composite_traverse(mongory_matcher *matcher, mongory_matcher_traverse_context *ctx);

/**
 * @brief Traversal implementation for literal matchers.
 */
bool mongory_matcher_literal_traverse(mongory_matcher *matcher, mongory_matcher_traverse_context *ctx);

#endif /* MONGORY_MATCHER_TRAVERSABLE_H */
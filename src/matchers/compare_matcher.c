/**
 * @file compare_matcher.c
 * @brief Implements comparison matchers like `$eq`, `$gt`, `$lt`, etc.
 *
 * This file follows a factory pattern. A generic private constructor,
 * `mongory_matcher_compare_new`, is used to create a base matcher.
 * Each specific comparison operator (e.g., `$eq`, `$gt`) has its own public
 * constructor (e.g., `mongory_matcher_equal_new`) that provides a specialized
 * matching function to the generic constructor.
 */
#include "compare_matcher.h"
#include "base_matcher.h" // For mongory_matcher_base_new
#include <mongory-core.h> // For mongory_value, mongory_matcher types
#include "../foundations/utils.h"

/**
 * @brief Generic constructor for comparison matchers.
 *
 * Initializes a base matcher and sets its `match` function and
 * `original_match` context field to the provided `match_func`.
 *
 * @param pool The memory pool for allocation.
 * @param condition The `mongory_value` to be stored as the comparison target.
 * @param match_func The specific comparison logic function (e.g., for equality,
 * greater than).
 * @return mongory_matcher* A pointer to the newly created comparison matcher,
 * or NULL on failure.
 */
static inline mongory_matcher *mongory_matcher_named_compare_new(mongory_memory_pool *pool, mongory_value *condition,
                                                                 mongory_matcher_match_func match_func,
                                                                 const char *name, double priority, void *extern_ctx) {
  return (mongory_matcher *)mongory_matcher_alloc_init(
      pool, sizeof(mongory_matcher), condition, extern_ctx, match_func, mongory_matcher_leaf_traverse, name, priority);
}

// ============================================================================
// Static Match Functions
// ============================================================================

static inline bool mongory_matcher_equal_match(mongory_matcher *matcher, mongory_value *value) {
  if (!value) // MISSING equals only a null condition.
    return matcher->condition && matcher->condition->type == MONGORY_TYPE_NULL;
  if (!value->comp || !matcher->condition)
    return false;
  int result = value->comp(value, matcher->condition);
  if (result == 0) {
    return true;
  }
  if (value->type == MONGORY_TYPE_ARRAY && value->data.a) {
    mongory_array *arr = value->data.a;
    for (size_t i = 0; i < arr->count; i++) {
      mongory_value *elem = arr->get(arr, i);
      if (elem && elem->comp && elem->comp(elem, matcher->condition) == 0) {
        return true;
      }
    }
  }
  return false;
}

mongory_matcher *mongory_matcher_equal_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_named_compare_new(pool, condition, mongory_matcher_equal_match, "Eq", 1.0, extern_ctx);
}

static inline bool mongory_matcher_not_equal_match(mongory_matcher *matcher, mongory_value *value) {
  return !mongory_matcher_equal_match(matcher, value);
}

mongory_matcher *mongory_matcher_not_equal_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_named_compare_new(pool, condition, mongory_matcher_not_equal_match, "Ne", 2.0, extern_ctx);
}

static inline bool mongory_value_is_orderable(const mongory_value *value) {
  return value != NULL &&
         (value->type == MONGORY_TYPE_INT || value->type == MONGORY_TYPE_DOUBLE || value->type == MONGORY_TYPE_STRING);
}

static inline bool mongory_compare_orderable(mongory_matcher *matcher, mongory_value *value, int *out) {
  if (!mongory_value_is_orderable(value) || !mongory_value_is_orderable(matcher->condition) || !value->comp) {
    return false;
  }
  int result = value->comp(value, matcher->condition);
  if (result == mongory_value_compare_fail) {
    return false;
  }
  *out = result;
  return true;
}

static inline bool mongory_matcher_greater_than_match(mongory_matcher *matcher, mongory_value *value) {
  int result;
  return mongory_compare_orderable(matcher, value, &result) && result == 1;
}

mongory_matcher *mongory_matcher_greater_than_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_named_compare_new(pool, condition, mongory_matcher_greater_than_match, "Gt", 2.0, extern_ctx);
}

static inline bool mongory_matcher_less_than_match(mongory_matcher *matcher, mongory_value *value) {
  int result;
  return mongory_compare_orderable(matcher, value, &result) && result == -1;
}

mongory_matcher *mongory_matcher_less_than_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_named_compare_new(pool, condition, mongory_matcher_less_than_match, "Lt", 2.0, extern_ctx);
}

static inline bool mongory_matcher_greater_than_or_equal_match(mongory_matcher *matcher, mongory_value *value) {
  int result;
  return mongory_compare_orderable(matcher, value, &result) && result >= 0;
}

mongory_matcher *mongory_matcher_greater_than_or_equal_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_named_compare_new(pool, condition, mongory_matcher_greater_than_or_equal_match, "Gte", 2.0,
                                           extern_ctx);
}

static inline bool mongory_matcher_less_than_or_equal_match(mongory_matcher *matcher, mongory_value *value) {
  int result;
  return mongory_compare_orderable(matcher, value, &result) && result <= 0;
}

mongory_matcher *mongory_matcher_less_than_or_equal_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_named_compare_new(pool, condition, mongory_matcher_less_than_or_equal_match, "Lte", 2.0,
                                           extern_ctx);
}

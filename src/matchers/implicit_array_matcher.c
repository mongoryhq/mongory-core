/**
 * @file implicit_array_matcher.c
 * @brief Implements a versatile matcher for arrays, handling various condition
 * types. This is an internal implementation file for the matcher module.
 *
 * This matcher can interpret conditions as:
 * - A table: Parsed for operators like $elemMatch or implicit field conditions
 *   on array elements.
 * - A regex: Creates an $elemMatch to match array elements against the regex.
 * - A literal: Creates an $elemMatch to check for equality with elements.
 * - Another array: Checks for whole-array equality.
 * It often constructs a composite OR matcher to combine these possibilities.
 */
#include "implicit_array_matcher.h"
#include "../foundations/config_private.h"
#include "../foundations/utils.h"          // For mongory_try_parse_int
#include "base_matcher.h"                  // For mongory_matcher_base_new
#include "compare_matcher.h"               // For mongory_matcher_equal_new
#include "composite_matcher.h"             // For mongory_matcher_composite_new, $elemMatch, table_cond_new, or_match
#include "value_matcher.h"               // Potentially used by table_cond_new
#include "mongory-core/foundations/table.h"
#include "mongory-core/foundations/value.h"
#include <mongory-core.h> // General include
#include <stdio.h>        // For NULL
#include <string.h>       // For strcmp

/**
 * @struct mongory_matcher_implicit_array_parse_table_context
 * @brief Context used when parsing a table condition for array record matching.
 *
 * Helps separate parts of the condition table:
 * - `parsed_table`: For explicit operators (e.g., $size, $all if implemented)
 *   or indexed conditions.
 * - `elem_match_table`: For conditions that should apply to individual elements
 *   via an implicit or explicit $elemMatch.
 */
typedef struct mongory_matcher_implicit_array_parse_table_context {
  mongory_table *parsed_table;     /**< Stores operator or indexed conditions. */
  mongory_table *elem_match_table; /**< Stores conditions for element matching. */
  bool has_explicit_elem_match;    /**< An explicit $elemMatch was present, even if empty. */
} mongory_matcher_implicit_array_parse_table_context;

/**
 * @brief Callback to parse a condition table for array matching.
 *
 * Iterates through the main condition table:
 * - If `key` is "$elemMatch" and `value` is a table, its contents are added to
 *   `context->elem_match_table`.
 * - If `key` is an element-level comparison operator (`$gt`, `$gte`, `$lt`,
 *   `$lte`, `$regex` with its `$options`, or non-array `$eq`), it's added to
 *   `context->elem_match_table`.
 * - If `key` starts with '$' (container operator like `$size`, `$in`, `$nin`,
 *   `$every`, `$ne`, or array `$eq`) or is a valid integer index, it's added to
 *   `context->parsed_table`.
 * - Otherwise (plain field name), it's considered part of an implicit element
 *   match and added to `context->elem_match_table`.
 *
 * @param key Current key in the condition table.
 * @param value Current value for the key.
 * @param acc Pointer to `mongory_matcher_implicit_array_parse_table_context`.
 * @return Always true to continue.
 */
static inline bool mongory_is_elem_match_operator(const char *key, mongory_value *value) {
  if (strcmp(key, "$gt") == 0 || strcmp(key, "$gte") == 0 ||
      strcmp(key, "$lt") == 0 || strcmp(key, "$lte") == 0 ||
      strcmp(key, "$regex") == 0 || strcmp(key, "$options") == 0) {
    return true;
  }
  if (strcmp(key, "$eq") == 0) {
    return value == NULL || value->type != MONGORY_TYPE_ARRAY;
  }
  return false;
}

static inline bool mongory_matcher_implicit_array_parse_table_foreach(const char *key, mongory_value *value, void *acc) {
  mongory_matcher_implicit_array_parse_table_context *context = (mongory_matcher_implicit_array_parse_table_context *)acc;
  mongory_table *parsed_table_for_operators = context->parsed_table;
  mongory_table *table_for_elem_match_conditions = context->elem_match_table;

  if (strcmp(key, "$elemMatch") == 0 && value != NULL && value->type == MONGORY_TYPE_TABLE && value->data.t != NULL) {
    // Explicit $elemMatch: iterate its sub-table and add to elem_match_table
    context->has_explicit_elem_match = true;
    mongory_table_merge(table_for_elem_match_conditions, value->data.t);
  } else if (mongory_is_elem_match_operator(key, value)) {
    // Element-level comparison operators apply to array elements via $elemMatch
    table_for_elem_match_conditions->set(table_for_elem_match_conditions, key, value);
  } else if (*key == '$' || mongory_try_parse_int(key, NULL)) {
    // Array-level operator (like $size, $in, $nin, $every, $ne) or numeric index: goes to parsed_table
    parsed_table_for_operators->set(parsed_table_for_operators, key, value);
  } else {
    // Regular field name: implies a condition on elements, goes to
    // elem_match_table
    table_for_elem_match_conditions->set(table_for_elem_match_conditions, key, value);
  }
  return true;
}

/**
 * @brief Parses a table `condition` intended for array matching.
 *
 * Separates the condition into parts for direct array operations (like $size)
 * and parts for matching individual elements (implicit or explicit $elemMatch).
 * If any element-matching conditions are found, they are grouped under an
 * "$elemMatch" key in the returned `parsed_table`.
 *
 * @param condition The `mongory_value` (must be a table) to parse.
 * @return A new `mongory_value` (table) containing the parsed and restructured
 * condition. Returns NULL if input is not a table or on allocation failure.
 */
static inline mongory_value *mongory_matcher_implicit_array_parse_table(mongory_memory_pool *pool, mongory_value *condition) {
  if (!MONGORY_VALIDATE_TABLE(pool, condition)) {
    return NULL; // Invalid input
  }
  mongory_table *parsed_table = mongory_table_new(pool);
  mongory_table *elem_match_sub_table = mongory_table_new(pool);

  if (!parsed_table || !elem_match_sub_table) {
    return NULL;
  }

  mongory_matcher_implicit_array_parse_table_context parse_ctx = {parsed_table, elem_match_sub_table, false};
  mongory_table *original_condition_table = condition->data.t;

  original_condition_table->each(original_condition_table, &parse_ctx,
                                 mongory_matcher_implicit_array_parse_table_foreach);
  if (pool->error != NULL) {
    return NULL;
  }

  if (elem_match_sub_table->count > 0 || parse_ctx.has_explicit_elem_match) {
    // If there were conditions for element matching (or an explicit, possibly
    // empty $elemMatch, which still needs an element), add them as an
    // $elemMatch clause to the main parsed_table.
    mongory_value *wrapped_elem = mongory_value_wrap_t(pool, elem_match_sub_table);
    if (!wrapped_elem || !parsed_table->set(parsed_table, "$elemMatch", wrapped_elem)) {
      return NULL;
    }
  }
  // Otherwise the parsed_table (which might contain $size etc.) is returned as is.
  return mongory_value_wrap_t(pool, parsed_table);
}

/**
 * @brief Main constructor for `mongory_matcher_implicit_array_new`.
 *
 * Constructs a two-part matcher (often combined with OR):
 * - `left`: Handles element-wise conditions (like $elemMatch from various
 *   condition types).
 * - `right`: Handles whole-array equality if the original `condition` was an
 *   array.
 *
 * If `right` is NULL (i.e., original `condition` was not an array), only the
 * `left` matcher is returned. Otherwise, a composite OR matcher is created
 * with `left` and `right` as children.
 *
 * @param pool Memory pool.
 * @param condition The condition to apply to arrays.
 * @return The constructed implicit_array_matcher, or NULL on failure.
 */
mongory_matcher *mongory_matcher_implicit_array_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  if (!MONGORY_VALIDATE_PTR(pool, condition)) {
    return NULL;
  }
  mongory_compile_ctx saved = mongory_compile_ctx_begin();
  mongory_matcher *result = NULL;
  switch (condition->type) {
  case MONGORY_TYPE_TABLE: {
    mongory_value *parsed = mongory_matcher_implicit_array_parse_table(pool, condition);
    if (parsed && pool->error == NULL) {
      result = mongory_matcher_condition_new(pool, parsed, extern_ctx);
    }
    break;
  }
  case MONGORY_TYPE_ARRAY: {
    mongory_value *or_cond = MG_ARRAY_WRAP(pool, 2,
      MG_TABLE_WRAP(pool, 1, "$eq", condition),
      MG_TABLE_WRAP(pool, 1, "$elemMatch",
        MG_TABLE_WRAP(pool, 1, "$eq", condition)
      )
    );
    if (or_cond && pool->error == NULL) {
      result = mongory_matcher_or_new(pool, or_cond, extern_ctx);
    }
    break;
  }
  case MONGORY_TYPE_REGEX: {
    mongory_value *re_cond = MG_TABLE_WRAP(pool, 1, "$regex", condition);
    if (re_cond && pool->error == NULL) {
      result = mongory_matcher_elem_match_new(pool, re_cond, extern_ctx);
    }
    break;
  }
  default: { // Literals (string, int, bool, etc.)
    mongory_value *eq_cond = MG_TABLE_WRAP(pool, 1, "$eq", condition);
    if (eq_cond && pool->error == NULL) {
      result = mongory_matcher_elem_match_new(pool, eq_cond, extern_ctx);
    }
    break;
  }
  }
  mongory_compile_ctx_end(saved);
  return result;
}

/**
 * @file existence_matcher.c
 * @brief Implements $exists and $present matchers.
 * This is an internal implementation file for the matcher module.
 */
#include "existence_matcher.h"
#include "base_matcher.h"                   // For mongory_matcher_base_new
#include "mongory-core/foundations/array.h" // For value->data.a->count
#include "mongory-core/foundations/error.h" // For mongory_error types
#include "mongory-core/foundations/table.h" // For value->data.t->count
#include "mongory-core/foundations/value.h" // For mongory_value types
#include <mongory-core.h>                   // General include
#include "../foundations/utils.h"

/**
 * @brief Validates that the condition for an existence/presence matcher is a
 * boolean.
 * @param condition The `mongory_value` condition to validate.
 * @return True if `condition` is not NULL and is of type `MONGORY_TYPE_BOOL`,
 * false otherwise.
 */
static mongory_matcher *mongory_matcher_bool_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx,
                                                 mongory_matcher_match_func match_fn, const char *name,
                                                 const char *err_msg, double priority) {
  if (!mongory_validate_pool(pool)) {
    return NULL;
  }
  if (condition == NULL || condition->type != MONGORY_TYPE_BOOL) {
    mongory_error_set(pool, MONGORY_ERROR_INVALID_ARGUMENT, err_msg);
    return NULL;
  }
  return (mongory_matcher *)mongory_matcher_alloc_init(
      pool, sizeof(mongory_matcher), condition, extern_ctx, match_fn, mongory_matcher_leaf_traverse, name, priority);
}

static inline bool mongory_matcher_exists_match(mongory_matcher *matcher, mongory_value *value) {
  return matcher->condition->data.b == (value != NULL);
}

mongory_matcher *mongory_matcher_exists_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_bool_new(pool, condition, extern_ctx, mongory_matcher_exists_match, "Exists",
                                  "$exists condition must be a boolean value.", 2.0);
}

/**
 * @brief Match function for the $present matcher.
 *
 * Determines if a `value` is "present" based on its type and content,
 * and compares this with the boolean `matcher->condition->data.b`.
 * - NULL value: Present if condition is false.
 * - Array: Present if non-empty and condition is true.
 * - Table: Present if non-empty and condition is true.
 * - String: Present if non-NULL, non-empty, and condition is true.
 * - MONGORY_TYPE_NULL: Not present (matches if condition is false).
 * - Boolean: Present if its value matches the condition.
 * - Other non-NULL types: Considered present if condition is true.
 *
 * @param matcher The $present matcher. Its condition must be boolean.
 * @param value The value to check for presence.
 * @return True if the presence status matches the condition, false otherwise.
 */
static inline bool mongory_matcher_present_match(mongory_matcher *matcher, mongory_value *value) {
  bool condition_expects_presence = matcher->condition->data.b;

  if (value == NULL) {
    // A NULL value (field does not exist) is "present" if condition_expects_presence is false.
    return !condition_expects_presence;
  }

  bool actual_value_is_present = false;
  switch (value->type) {
  case MONGORY_TYPE_ARRAY:
    actual_value_is_present = (value->data.a != NULL && value->data.a->count > 0);
    break;
  case MONGORY_TYPE_TABLE:
    actual_value_is_present = (value->data.t != NULL && value->data.t->count > 0);
    break;
  case MONGORY_TYPE_STRING: {
    // If the string is NULL, it is not "present".
    // If the strint is "  " or more than one space, it is not "present".
    char *s = value->data.s;
    if (s != NULL && *s != '\0') {
      char *p = s;
      while (*p != '\0') {
        if (*p != ' ') {
          actual_value_is_present = true;
          break;
        }
        p++;
      }
    }
    break;
  }
  case MONGORY_TYPE_NULL:
    actual_value_is_present = false; // An explicit BSON-style Null is not "present".
    break;
  case MONGORY_TYPE_BOOL:
    // For a boolean value, "present" means its own value matches the condition.
    // e.g. {$present: true} on a true boolean is true.
    //      {$present: false} on a true boolean is false.
    //      {$present: true} on a false boolean is false.
    //      {$present: false} on a false boolean is true.
    return value->data.b == condition_expects_presence;
  default:
    // For other types (int, double, pointer, regex, unsupported), if they are
    // not NULL (checked above), they are considered "present".
    actual_value_is_present = true;
    break;
  }

  return condition_expects_presence == actual_value_is_present;
}

mongory_matcher *mongory_matcher_present_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_bool_new(pool, condition, extern_ctx, mongory_matcher_present_match, "Present",
                                  "$present condition must be a boolean value.", 2.0);
}

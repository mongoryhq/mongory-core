/**
 * @file value_matcher.c
 * @brief Implements literal matchers, field matchers, $not, and $size.
 * This is an internal implementation file for the matcher module.
 *
 * - "Literal" matching often involves comparing a value directly or using a
 *   simple condition (like equality).
 * - Field matchers extract a value from a table/array by field name/index and
 *   apply a condition to it.
 * - $not inverts the result of a condition.
 * - $size checks the number of elements in an array against a condition.
 */
#include "value_matcher.h"
#include <string.h>
#include "../foundations/config_private.h"      // For mongory_internal_value_converter
#include "../foundations/memory_pool_private.h" // For atomic & lock helpers
#include "../foundations/utils.h"               // For mongory_try_parse_int, mongory_string_cpy
#include "../foundations/string_buffer.h"   // For mongory_string_buffer_appendf
#include "implicit_array_matcher.h"           // For handling array-specific matching logic
#include "base_matcher.h"                   // For mongory_matcher_base_new
#include "compare_matcher.h"                // For mongory_matcher_equal_new
#include "composite_matcher.h"              // For mongory_matcher_composite_new, mongory_matcher_condition_new
#include "existence_matcher.h"              // For mongory_matcher_exists_new (used by null_new)
#include "matcher_traversable.h"
#include "mongory-core/foundations/array.h" // For mongory_array access
#include "mongory-core/foundations/table.h" // For mongory_table access
#include "mongory-core/foundations/value.h" // For mongory_value types and wrappers
#include "external_matcher.h"               // For mongory_matcher_regex_new
#include <mongory-core.h>                   // General include
#include <stdio.h>                          // For printf

/**
 * @brief Core matching logic for literal-based conditions.
 *
 * This function is used by field matchers, $not, and $size.
 * It checks the type of the input `value`.
 * - If `value` is an array, it may delegate to an `implicit_array_matcher`
 *   (via `composite->right`, if initialized). This path seems intended for
 *   more complex array matching scenarios where the condition itself might
 *   describe how array elements should be matched.
 * - Otherwise (if `value` is not an array, or if array-specific handling is
 *   not triggered), it uses the `composite->left` matcher. `composite->left`
 *   is typically set up by `mongory_matcher_value_delegate` to handle the
 *   specific type of the literal condition (e.g., equality for simple values,
 *   regex matcher for regex conditions, table condition matcher for table
 *   conditions).
 *
 * @param matcher The `mongory_matcher` (expected to be a
 * `mongory_composite_matcher` where `left` and possibly `right` are set up).
 * @param value The `mongory_value` to evaluate against the matcher's condition.
 * @return True if the value matches, false otherwise.
 */
static inline void mongory_propagate_build_error(mongory_memory_pool *build_pool, mongory_value *value) {
  if (!build_pool || !build_pool->error) {
    return;
  }
  if (value && value->pool && value->pool != build_pool) {
    if (build_pool->error == &MONGORY_ALLOC_ERROR) {
      value->pool->error = &MONGORY_ALLOC_ERROR;
    } else {
      mongory_error *copied = MG_ALLOC_PTR(value->pool, mongory_error);
      if (copied) {
        copied->type = build_pool->error->type;
        copied->message = build_pool->error->message
          ? mongory_string_cpy(value->pool, (char *)build_pool->error->message)
          : NULL;
        value->pool->error = copied;
      } else {
        value->pool->error = &MONGORY_ALLOC_ERROR;
      }
    }
    build_pool->error = NULL;
  }
}

static inline bool mongory_matcher_value_match(mongory_matcher *matcher, mongory_value *value) {
  mongory_value_matcher *literal = (mongory_value_matcher *)matcher;
  if (!literal || !literal->base.pool)
    return false; // Basic safety check

  if (value != NULL && value->type == MONGORY_TYPE_ARRAY) {
    // Double-checked locking: lazy build runs only on the first array value seen,
    // keeping non-array matching and subsequent array matches lock-free.
    mongory_matcher *arm = mongory_atomic_load_ptr_acquire(&literal->implicit_array_matcher);
    if (arm == NULL) {
      mongory_memory_pool *build_pool = literal->base.pool;
      mongory_memory_pool_lock(build_pool);
      arm = mongory_atomic_load_ptr_relaxed(&literal->implicit_array_matcher);
      if (arm == NULL) {
        arm = mongory_matcher_implicit_array_new(build_pool, literal->base.condition, literal->base.extern_ctx);
        if (arm && literal->base.trace_stack) {
          mongory_matcher_enable_trace_at(arm, literal->base.trace_stack, literal->base.trace_level + 1);
        }
        if (arm != NULL) {
          arm->parent = &literal->base;
          double base_offset = (literal->base.name && strcmp(literal->base.name, "Not") == 0) ? 2.0 : 1.0;
          double delta = (base_offset + arm->priority) - literal->base.priority;
          if (delta != 0.0) {
            for (mongory_matcher *cur = &literal->base; cur != NULL; cur = cur->parent) {
              cur->priority += delta;
              if (cur->traverse == mongory_matcher_composite_traverse) {
                mongory_matcher_resort_composite((mongory_composite_matcher *)cur);
              }
            }
          }
          mongory_atomic_store_ptr_release(&literal->implicit_array_matcher, arm);
        } else {
          mongory_propagate_build_error(build_pool, value);
        }
      }
      mongory_memory_pool_unlock(build_pool);
    }
    return arm ? arm->match(arm, value) : false;
  } else {
    // For non-array values, or if array-specific path wasn't taken.
    // The `left` child handles the general literal condition.
    return literal->delegate_matcher ? literal->delegate_matcher->match(literal->delegate_matcher, value) : false;
  }
}

/**
 * @brief Internal helper to create a specialized matcher for a `MONGORY_TYPE_NULL`
 * condition.
 *
 * This creates an OR condition:
 * (`value` IS MONGORY_TYPE_NULL) OR (`value` DOES NOT EXIST (evaluates to
 * false for $exists:true)). This means it matches actual BSON nulls or missing
 * fields.
 *
 * @param pool Memory pool for allocation.
 * @param condition The `mongory_value` which is of `MONGORY_TYPE_NULL`.
 * @return A composite matcher for the NULL condition, or NULL on failure.
 */
static inline mongory_matcher *mongory_matcher_null_new(mongory_memory_pool *pool, void *extern_ctx) {
  mongory_value *new_or_condition = MG_ARRAY_WRAP(pool, 2,
    MG_TABLE_WRAP(pool, 1, "$eq", mongory_value_wrap_n(pool, NULL)),
    MG_TABLE_WRAP(pool, 1, "$exists", mongory_value_wrap_b(pool, false))
  );
  if (!new_or_condition || pool->error != NULL) {
    return NULL;
  }
  return mongory_matcher_or_new(pool, new_or_condition, extern_ctx);
}

/**
 * @brief Delegates creation of a simple literal matcher based on the
 * `condition`'s type.
 *
 * - Table condition: creates a `mongory_matcher_condition_new`.
 * - Regex condition: creates a `mongory_matcher_regex_new`.
 * - Null condition: creates a specialized `mongory_matcher_null_new`.
 * - Other types: creates an equality matcher (`mongory_matcher_equal_new`).
 *
 * @param pool Memory pool for allocation.
 * @param condition The literal value or condition table.
 * @return The appropriate simple matcher for the condition, or NULL on failure.
 */
static inline mongory_matcher *mongory_matcher_value_delegate(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  if (!condition)
    return mongory_matcher_equal_new(pool, NULL, extern_ctx); // Or specific null matcher

  switch (condition->type) {
  case MONGORY_TYPE_TABLE:
    return mongory_matcher_condition_new(pool, condition, extern_ctx);
  case MONGORY_TYPE_REGEX:
    return mongory_matcher_regex_new(pool, condition, extern_ctx);
  case MONGORY_TYPE_NULL:
    // When the condition is explicitly `null`, e.g. `{ field: null }`
    return mongory_matcher_null_new(pool, extern_ctx);
  default:
    // For boolean, int, double, string, array (equality), pointer, unsupported.
    return mongory_matcher_equal_new(pool, condition, extern_ctx);
  }
}

/**
 * @brief Match function for a field matcher.
 *
 * Extracts the value of `field_matcher->field` from the input `value`
 * (table or array). Then, applies the literal matching logic
 * (`mongory_matcher_value_match`) using the sub-matcher stored in
 * `composite.left` (which was set up by `literal_delegate` based on the
 * original condition for this field).
 *
 * @param matcher Pointer to the `mongory_matcher` (a `mongory_field_matcher`).
 * @param value The input table or array to extract the field from.
 * @return True if the field's value matches the condition, false otherwise.
 */
static inline bool mongory_matcher_field_match(mongory_matcher *matcher, mongory_value *value) {
  if (!matcher) {
    return false;
  }
  mongory_field_matcher *field_matcher = (mongory_field_matcher *)matcher;
  if (!field_matcher->field)
    return false; // No field specified.

  if (value == NULL) { // Cannot extract field from NULL.
    if (field_matcher->is_nested && field_matcher->literal.base.propagates_missing) {
      return mongory_matcher_value_match(matcher, NULL);
    }
    return false;
  }

  mongory_value *field_value = NULL;
  char *field_key = field_matcher->field;

  if (value->type == MONGORY_TYPE_TABLE) {
    if (value->data.t) {
      field_value = value->data.t->get(value->data.t, field_key);
    }
  } else if (value->type == MONGORY_TYPE_ARRAY) {
    if (value->data.a) {
      int index;
      if (mongory_try_parse_int(field_key, &index)) {
        if (index < 0) { // Handle negative indexing (from end of array)
          if ((size_t)(-index) <= value->data.a->count) {
            index = (int)value->data.a->count + index;
            if ((size_t)index < value->data.a->count) {
              field_value = value->data.a->get(value->data.a, (size_t)index);
            }
          }
        } else if ((size_t)index < value->data.a->count) {
          field_value = value->data.a->get(value->data.a, (size_t)index);
        }
      }
      // Out-of-bounds or non-integer index leaves field_value = NULL (MISSING)
      // so child matchers like $exists: false or $nin can evaluate MISSING.
    }
  } else {
    if (field_matcher->is_nested && field_matcher->literal.base.propagates_missing) {
      return mongory_matcher_value_match(matcher, NULL);
    }
    return false; // Can only extract fields from tables or arrays.
  }

  // If the extracted field value is a pointer type that needs conversion
  // (e.g., from a language binding), convert it.
  if (field_value && field_value->type == MONGORY_TYPE_POINTER && mongory_internal_value_converter.shallow_convert) {
    // Prefer the caller/record's thread-local pool over the shared matcher->pool.
    mongory_memory_pool *conversion_pool =
        field_value->pool ? field_value->pool : (value->pool ? value->pool : matcher->pool);
    if (conversion_pool == matcher->pool) {
      mongory_memory_pool_lock(matcher->pool);
      field_value = mongory_internal_value_converter.shallow_convert(conversion_pool, field_value->data.ptr);
      mongory_memory_pool_unlock(matcher->pool);
    } else {
      field_value = mongory_internal_value_converter.shallow_convert(conversion_pool, field_value->data.ptr);
    }
  }
  // Now, use the literal_match logic (which uses composite.left primarily)
  // to match the extracted field_value.
  return mongory_matcher_value_match(matcher, field_value);
}

mongory_matcher *mongory_matcher_field_new(mongory_memory_pool *pool, char *field_name,
                                           mongory_value *condition_for_field, void *extern_ctx) {
  if (!MONGORY_VALIDATE_PTR(pool, field_name)) {
    return NULL;
  }
  if (!mongory_compile_budget_count_node(pool)) {
    return NULL;
  }
  mongory_field_matcher *field_m = MG_ALLOC_PTR(pool, mongory_field_matcher);
  if (field_m == NULL) {
    pool->error = &MONGORY_ALLOC_ERROR;
    return NULL;
  }
  field_m->field = mongory_string_cpy(pool, field_name);
  if (field_m->field == NULL) {
    return NULL;
  }

  // Initialize the base composite matcher part
  field_m->literal.base.pool = pool;
  field_m->literal.base.name = mongory_string_cpy(pool, "Field");
  if (field_m->literal.base.name == NULL) {
    return NULL;
  }
  field_m->literal.base.match = mongory_matcher_field_match;
  field_m->literal.base.original_match = mongory_matcher_field_match;
  field_m->literal.base.condition = condition_for_field; // Original condition for the field
  field_m->literal.base.traverse = mongory_matcher_value_traverse;
  field_m->literal.base.extern_ctx = extern_ctx;
  field_m->is_nested = mongory_compile_budget_in_field();
  // The 'left' child of the composite is the actual matcher for the field's value,
  // determined by the type of 'condition_for_field'.
  mongory_compile_budget_enter_field();
  field_m->literal.delegate_matcher = mongory_matcher_value_delegate(pool, condition_for_field, extern_ctx);
  mongory_compile_budget_leave_field();
  field_m->literal.implicit_array_matcher = NULL;

  if (field_m->literal.delegate_matcher == NULL) {
    // Failed to create the delegate matcher for the condition.
    return NULL;
  }
  field_m->literal.base.propagates_missing = field_m->literal.delegate_matcher->propagates_missing;
  field_m->literal.base.priority = 1.0 + field_m->literal.delegate_matcher->priority;
  field_m->literal.base.parent = NULL;
  field_m->literal.delegate_matcher->parent = (mongory_matcher *)field_m;

  return (mongory_matcher *)field_m;
}

/**
 * @brief Match function for a NOT matcher.
 * Negates the result of `mongory_matcher_value_match`.
 * @param matcher The $not matcher.
 * @param value The value to evaluate.
 * @return True if the literal match is false, false if it's true.
 */
static inline bool mongory_matcher_not_match(mongory_matcher *matcher, mongory_value *value) {
  if (!matcher) {
    return false;
  }
  // literal_match uses composite.left (and sometimes .right for arrays)
  return !mongory_matcher_value_match(matcher, value);
}

mongory_matcher *mongory_matcher_not_new(mongory_memory_pool *pool, mongory_value *condition_to_negate, void *extern_ctx) {
  if (!mongory_validate_pool(pool)) {
    return NULL;
  }
  if (!mongory_compile_budget_enter_depth(pool)) {
    return NULL;
  }
  if (!mongory_compile_budget_count_node(pool)) {
    mongory_compile_budget_leave_depth();
    return NULL;
  }
  mongory_value_matcher *literal = MG_ALLOC_PTR(pool, mongory_value_matcher);
  if (!literal) {
    pool->error = &MONGORY_ALLOC_ERROR;
    mongory_compile_budget_leave_depth();
    return NULL;
  }

  // The 'left' child is the matcher for the condition being negated.
  literal->delegate_matcher = mongory_matcher_value_delegate(pool, condition_to_negate, extern_ctx);
  if (!literal->delegate_matcher) {
    mongory_compile_budget_leave_depth();
    return NULL; // Failed to create delegate for the condition.
  }
  literal->implicit_array_matcher = NULL;

  literal->base.pool = pool;
  literal->base.condition = condition_to_negate;
  literal->base.match = mongory_matcher_not_match;
  literal->base.original_match = mongory_matcher_not_match;
  literal->base.name = mongory_string_cpy(pool, "Not");
  if (!literal->base.name) {
    mongory_compile_budget_leave_depth();
    return NULL;
  }
  literal->base.traverse = mongory_matcher_value_traverse;
  literal->base.extern_ctx = extern_ctx;
  literal->base.priority = 2.0 + literal->delegate_matcher->priority;
  literal->base.parent = NULL;
  literal->delegate_matcher->parent = (mongory_matcher *)literal;
  mongory_compile_budget_leave_depth();
  return (mongory_matcher *)literal;
}

/**
 * @brief Match function for a $size matcher.
 * Checks if the input `value` (must be an array) has a size that matches
 * the condition associated with the $size matcher.
 * @param matcher The $size matcher.
 * @param value The value to evaluate (must be an array).
 * @return True if array size matches condition, false otherwise.
 */
static inline bool mongory_matcher_size_match(mongory_matcher *matcher, mongory_value *value) {
  if (!matcher || !value || value->type != MONGORY_TYPE_ARRAY || !value->data.a) {
    return false; // $size only applies to valid arrays.
  }
  mongory_array *array = value->data.a;
  mongory_memory_pool *size_pool = value->pool ? value->pool : matcher->pool;
  mongory_value *size_val = mongory_value_wrap_i(size_pool, (int64_t)array->count);
  if (!size_val) {
    return false;
  }
  return mongory_matcher_value_match(matcher, size_val);
}

mongory_matcher *mongory_matcher_size_new(mongory_memory_pool *pool, mongory_value *size_condition, void *extern_ctx) {
  if (!mongory_validate_pool(pool)) {
    return NULL;
  }
  if (!mongory_compile_budget_enter_depth(pool)) {
    return NULL;
  }
  if (!mongory_compile_budget_count_node(pool)) {
    mongory_compile_budget_leave_depth();
    return NULL;
  }
  mongory_value_matcher *literal = MG_ALLOC_PTR(pool, mongory_value_matcher);
  if (!literal) {
    pool->error = &MONGORY_ALLOC_ERROR;
    mongory_compile_budget_leave_depth();
    return NULL;
  }

  // The 'left' child is the matcher for the size_condition itself.
  // E.g., if {$size: {$gt: 5}}, size_condition is {$gt: 5}, and
  // composite.left becomes a "greater than 5" matcher.
  literal->delegate_matcher = mongory_matcher_value_delegate(pool, size_condition, extern_ctx);
  if (!literal->delegate_matcher) {
    mongory_compile_budget_leave_depth();
    return NULL;
  }
  literal->implicit_array_matcher = NULL;

  literal->base.pool = pool;
  literal->base.condition = size_condition;
  literal->base.match = mongory_matcher_size_match;
  literal->base.original_match = mongory_matcher_size_match;
  literal->base.name = mongory_string_cpy(pool, "Size");
  if (!literal->base.name) {
    mongory_compile_budget_leave_depth();
    return NULL;
  }
  literal->base.traverse = mongory_matcher_value_traverse;
  literal->base.extern_ctx = extern_ctx;
  literal->base.priority = 1.0 + (literal->delegate_matcher->priority / 2.0);
  literal->base.parent = NULL;
  literal->delegate_matcher->parent = (mongory_matcher *)literal;
  mongory_compile_budget_leave_depth();
  return (mongory_matcher *)literal;
}


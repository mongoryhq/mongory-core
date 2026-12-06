/**
 * @file composite_matcher.c
 * @brief Implements composite matchers like AND, OR, $elemMatch, and the
 * core table condition parser. This is an internal implementation file for the
 * matcher module.
 */
#include "composite_matcher.h"
#include "external_matcher.h"
#include "../foundations/config_private.h"  // For mongory_matcher_build_func_get
#include "../foundations/memory_pool_private.h" // For atomic children load/store
#include "../foundations/string_buffer.h"   // For mongory_string_buffer_new
#include "base_matcher.h"                   // For mongory_matcher_always_true_new, etc.
#include "value_matcher.h"                // For mongory_matcher_field_new
#include "mongory-core/foundations/error.h" // For MONGORY_ERROR_INVALID_ARGUMENT
#include "mongory-core/foundations/memory_pool.h"
#include "mongory-core/foundations/table.h" // For mongory_table operations
#include "mongory-core/foundations/value.h"
#include "matcher_traversable.h"
#include "../foundations/utils.h"
#include <mongory-core.h> // General include
#include <stdio.h>        // For sprintf
#include <string.h>       // For strcmp

static mongory_array *mongory_matcher_sort_matchers(mongory_array *sub_matchers);

static double mongory_matcher_calculate_priority(mongory_array *sub_matchers) {
  if (!sub_matchers) {
    return 0.0;
  }
  double priority = 0.0;
  for (size_t i = 0; i < sub_matchers->count; i++) {
    priority += ((mongory_matcher *)sub_matchers->get(sub_matchers, i))->priority;
  }
  return priority;
}

static mongory_matcher *mongory_matcher_composite_finalize(mongory_memory_pool *pool, mongory_array *sub_matchers,
                                                           mongory_value *condition, void *extern_ctx, const char *name,
                                                           mongory_matcher_match_func match_fn, double base_priority,
                                                           double priority_scale) {
  mongory_composite_matcher *composite = mongory_matcher_composite_new(pool, condition, extern_ctx);
  if (composite == NULL) {
    return NULL;
  }
  composite->children = mongory_matcher_sort_matchers(sub_matchers);
  if (composite->children == NULL) {
    return NULL;
  }
  for (size_t i = 0; i < composite->children->count; i++) {
    mongory_matcher *child = (mongory_matcher *)composite->children->get(composite->children, i);
    if (child != NULL) {
      child->parent = (mongory_matcher *)composite;
    }
  }
  composite->base.match = match_fn;
  composite->base.original_match = match_fn;
  composite->base.name = (char *)name;
  composite->base.priority = base_priority + priority_scale * mongory_matcher_calculate_priority(sub_matchers);
  return (mongory_matcher *)composite;
}

// ============================================================================
// Core Composite Matcher Functions
// ============================================================================
mongory_composite_matcher *mongory_matcher_composite_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return (mongory_composite_matcher *)mongory_matcher_alloc_init(
      pool, sizeof(mongory_composite_matcher), condition, extern_ctx, NULL, mongory_matcher_composite_traverse,
      NULL, 2.0);
}

// ============================================================================
// Logical Operator Match Functions (AND, OR, NOR)
// ============================================================================
static inline bool mongory_matcher_and_match(mongory_matcher *matcher, mongory_value *value) {
  if (!matcher) {
    return false;
  }
  mongory_composite_matcher *composite = (mongory_composite_matcher *)matcher;
  mongory_array *children = mongory_atomic_load_ptr_acquire(&composite->children);
  if (!children) {
    return false;
  }
  for (size_t i = 0; i < children->count; i++) {
    mongory_matcher *child = (mongory_matcher *)children->get(children, i);
    if (!child || !child->match || !child->match(child, value)) {
      return false;
    }
  }
  return true;
}

static inline bool mongory_matcher_disjunction_match(mongory_matcher *matcher, mongory_value *value, bool invert) {
  if (!matcher) {
    return false;
  }
  mongory_composite_matcher *composite = (mongory_composite_matcher *)matcher;
  mongory_array *children = mongory_atomic_load_ptr_acquire(&composite->children);
  if (!children) {
    return false;
  }
  for (size_t i = 0; i < children->count; i++) {
    mongory_matcher *child = (mongory_matcher *)children->get(children, i);
    if (child && child->match && child->match(child, value)) {
      return !invert;
    }
  }
  return invert;
}

bool mongory_matcher_or_match(mongory_matcher *matcher, mongory_value *value) {
  return mongory_matcher_disjunction_match(matcher, value, false);
}

static inline bool mongory_matcher_nor_match(mongory_matcher *matcher, mongory_value *value) {
  return mongory_matcher_disjunction_match(matcher, value, true);
}

mongory_matcher *mongory_matcher_and_of_new(mongory_memory_pool *pool, mongory_array *sub_matchers, mongory_value *condition,
                                            void *extern_ctx) {
  return mongory_matcher_composite_finalize(pool, sub_matchers, condition, extern_ctx, "And", mongory_matcher_and_match,
                                            2.0, 1.0);
}

// A record that cannot hold fields: a field path never resolves on it.
static inline bool mongory_value_is_field_container(mongory_value *value) {
  return value != NULL && (value->type == MONGORY_TYPE_TABLE || value->type == MONGORY_TYPE_ARRAY);
}

static inline bool mongory_matcher_negation_match(mongory_matcher *matcher, mongory_value *value) {
  if (!matcher) {
    return false;
  }
  mongory_composite_matcher *composite = (mongory_composite_matcher *)matcher;
  mongory_array *children = mongory_atomic_load_ptr_acquire(&composite->children);
  mongory_matcher *inner = children ? (mongory_matcher *)children->get(children, 0) : NULL;
  return inner != NULL && !inner->match(inner, value);
}

static inline bool mongory_matcher_document_negation_match(mongory_matcher *matcher, mongory_value *value) {
  return mongory_value_is_field_container(value) && mongory_matcher_negation_match(matcher, value);
}

mongory_matcher *mongory_matcher_negation_new(mongory_memory_pool *pool, mongory_matcher *inner, mongory_value *condition,
                                              bool document_only, void *extern_ctx) {
  if (!MONGORY_VALIDATE_PTR(pool, inner)) {
    return NULL;
  }
  mongory_composite_matcher *composite = mongory_matcher_composite_new(pool, condition, extern_ctx);
  if (composite == NULL) {
    return NULL;
  }
  mongory_array *children = mongory_array_new(pool);
  if (children == NULL || !children->push(children, (mongory_value *)inner)) {
    return NULL;
  }
  composite->children = children;
  inner->parent = (mongory_matcher *)composite;
  mongory_matcher_match_func match_fn =
      document_only ? mongory_matcher_document_negation_match : mongory_matcher_negation_match;
  composite->base.match = match_fn;
  composite->base.original_match = match_fn;
  composite->base.name = "Not";
  composite->base.priority += inner->priority;
  return (mongory_matcher *)composite;
}

/**
 * @brief Context structure for building sub-matchers from a table.
 */
typedef struct mongory_matcher_table_build_sub_matcher_context {
  mongory_memory_pool *pool; /**< Main pool for allocating created matchers. */
  mongory_array *matchers;   /**< Array to store the created sub-matchers. */
  void *extern_ctx;          /**< External context for the matcher. */
  mongory_table *table;      /**< Table being iterated, for sibling lookups ($regex/$options). */
} mongory_matcher_table_build_sub_matcher_context;

static inline mongory_matcher *mongory_matcher_build_sub_matcher(char *key, mongory_value *value, mongory_matcher_table_build_sub_matcher_context *ctx);

static inline void mongory_matcher_build_error_set(mongory_memory_pool *pool, const char *message) {
  mongory_error_set(pool, MONGORY_ERROR_INVALID_ARGUMENT, message);
}

/**
 * @brief Callback for iterating over a condition table's key-value pairs.
 *
 * For each pair, it creates an appropriate sub-matcher:
 * - If key starts with '$', it looks up a registered matcher builder.
 * - Otherwise, it creates a field matcher (`mongory_matcher_field_new`).
 * The created sub-matcher is added to the `matchers` array in the context.
 *
 * @param key The key from the condition table.
 * @param value The value associated with the key.
 * @param acc Pointer to `mongory_matcher_table_build_sub_matcher_context`.
 * @return True to continue iteration, false if a sub-matcher creation fails.
 */
static inline bool mongory_matcher_table_build_sub_matcher(char *key, mongory_value *value, void *acc) {
  mongory_matcher_table_build_sub_matcher_context *ctx = (mongory_matcher_table_build_sub_matcher_context *)acc;
  mongory_array *matchers_array = ctx->matchers;
  if (strcmp(key, "$options") == 0) {
    // Consumed by the sibling $regex; only its presence is checked here.
    if (ctx->table == NULL || ctx->table->get(ctx->table, "$regex") == NULL) {
      mongory_matcher_build_error_set(ctx->pool, "$options requires a sibling $regex.");
      return false;
    }
    return true;
  }
  mongory_matcher *sub_matcher = mongory_matcher_build_sub_matcher(key, value, ctx);
  if (sub_matcher == NULL) {
    // Failed to create sub-matcher (e.g., allocation error, invalid condition
    // for sub-matcher)
    return false;
  }

  if (!matchers_array->push(matchers_array, (mongory_value *)sub_matcher)) {
    return false;
  }
  return true;
}

/**
 * @brief Builds a sub-matcher from a key-value pair.
 *
 * This function determines the appropriate sub-matcher type based on the key:
 * - If the key starts with '$', it looks up a registered matcher builder
 *   (`$regex` also takes its sibling `$options`). Unknown operators fail.
 * - Otherwise, it creates a field matcher.
 *
 * @param key The key from the condition table.
 * @param value The value associated with the key.
 * @param ctx Pointer to `mongory_matcher_table_build_sub_matcher_context`.
 * @return A new sub-matcher, or NULL on failure.
 */
// ============================================================================
// Matcher Construction from Conditions
// ============================================================================
static inline mongory_matcher *mongory_matcher_build_sub_matcher(char *key, mongory_value *value, mongory_matcher_table_build_sub_matcher_context *ctx) {
  mongory_memory_pool *pool = ctx->pool;
  mongory_matcher_build_func build_func = NULL;

  if (key[0] == '$') { // Operator key (e.g., "$eq", "$in")
    if (strcmp(key, "$regex") == 0) {
      mongory_value *options = ctx->table ? ctx->table->get(ctx->table, "$options") : NULL;
      return mongory_matcher_regex_with_options_new(pool, value, options, ctx->extern_ctx);
    }
    build_func = mongory_matcher_build_func_get(key);
    if (build_func != NULL) {
      return build_func(pool, value, ctx->extern_ctx);
    } else if (mongory_custom_matcher_adapter.lookup != NULL && mongory_custom_matcher_adapter.lookup(key, ctx->extern_ctx)) {
      return mongory_matcher_custom_new(pool, key, value, ctx->extern_ctx);
    }
    mongory_matcher_build_error_set(pool, mongory_string_cpyf(pool, "Unknown operator: %s", key));
    return NULL;
  }

  return mongory_matcher_field_new(pool, key, value, ctx->extern_ctx);
}

/**
 * @brief Creates a matcher from a table-based condition.
 *
 * Parses the `condition` table, creating sub-matchers for each key-value pair.
 *
 * This is a core function of the query engine. It takes a query document (a
 * table) and builds a tree of matchers that represents the logic of that query.
 *
 * The process is as follows:
 * 1. Iterate through each key-value pair in the `condition` table.
 * 2. For each pair, create a specific sub-matcher (e.g., a `field_matcher` for
 *    a field name, or a `$gt` matcher for a `"$gt"` operator).
 * 3. Store all these sub-matchers in a temporary array.
 * 4. Use `mongory_matcher_binary_construct` to combine all the sub-matchers
 *    into a single matcher tree using AND logic.
 *
 * @param pool Memory pool for allocations.
 * @param condition A `mongory_value` of type `MONGORY_TYPE_TABLE`.
 * @return A `mongory_matcher` representing the combined logic of the table, or NULL on failure.
 */
typedef struct mongory_matcher_single_sub_matcher_context {
  mongory_memory_pool *pool;
  mongory_matcher *matcher;
  void *extern_ctx;
  mongory_table *table;
} mongory_matcher_single_sub_matcher_context;

static inline bool mongory_matcher_table_build_single_sub_matcher(char *key, mongory_value *value, void *acc) {
  mongory_matcher_single_sub_matcher_context *ctx = (mongory_matcher_single_sub_matcher_context *)acc;
  if (strcmp(key, "$options") == 0) {
    mongory_matcher_build_error_set(ctx->pool, "$options requires a sibling $regex.");
    return false;
  }
  mongory_matcher_table_build_sub_matcher_context build_ctx = {ctx->pool, NULL, ctx->extern_ctx, ctx->table};
  ctx->matcher = mongory_matcher_build_sub_matcher(key, value, &build_ctx);
  return ctx->matcher != NULL;
}

mongory_matcher *mongory_matcher_condition_new(mongory_memory_pool *pool, mongory_value *table_condition, void *extern_ctx) {
  if (!MONGORY_VALIDATE_TABLE(pool, table_condition)) {
    return NULL;
  }
  if (!mongory_compile_ctx_enter_depth(pool)) {
    return NULL;
  }

  mongory_table *table = table_condition->data.t;
  if (table->count == 0) {
    // Empty table condition matches everything.
    mongory_matcher *res = mongory_matcher_always_true_new(pool, table_condition, extern_ctx);
    mongory_compile_ctx_leave_depth();
    return res;
  }
  if (table->count == 1) {
    // Fast path: avoid allocating a temporary sub_matchers array for single-entry tables.
    mongory_matcher_single_sub_matcher_context single_ctx = {pool, NULL, extern_ctx, table};
    bool ok = table->each(table, &single_ctx, mongory_matcher_table_build_single_sub_matcher);
    mongory_compile_ctx_leave_depth();
    return ok ? single_ctx.matcher : NULL;
  }

  mongory_array *sub_matchers = mongory_array_new(pool);
  if (sub_matchers == NULL) {
    mongory_compile_ctx_leave_depth();
    return NULL; // Failed to create array for sub-matchers.
  }

  mongory_matcher_table_build_sub_matcher_context build_ctx = {pool, sub_matchers, extern_ctx, table};
  // Iterate over the condition table, building sub-matchers.
  if (!table->each(table, &build_ctx, mongory_matcher_table_build_sub_matcher)) {
    // Building one of the sub-matchers failed.
    mongory_compile_ctx_leave_depth();
    return NULL;
  }

  if (sub_matchers->count == 1) {
    mongory_matcher *res = (mongory_matcher *)sub_matchers->get(sub_matchers, 0);
    mongory_compile_ctx_leave_depth();
    return res;
  }

  // Combine sub-matchers using AND logic.
  mongory_matcher *res = mongory_matcher_and_of_new(pool, sub_matchers, table_condition, extern_ctx);
  mongory_compile_ctx_leave_depth();
  return res;
}

/**
 * @brief Callback for $and constructor to build sub-matchers from each table
 * in the condition array. This is a bit complex: each element of the $and array
 * is a table, and each key-value in THAT table becomes a sub-matcher. These
 * are then ANDed together.
 * @param condition_table A `mongory_value` (table) from the $and array.
 * @param acc Pointer to `mongory_matcher_table_build_sub_matcher_context`.
 * @return Result of iterating through `condition_table`.
 */
static inline bool mongory_matcher_build_and_sub_matcher(mongory_value *and_sub_condition, void *acc) {
  // The 'and_sub_condition' is one of the tables in the $and:[{}, {}, ...] array.
  // We need to build all matchers from this table and add them to the list.
  // The list in 'acc' (ctx->matchers) will then be ANDed together.
  mongory_matcher_table_build_sub_matcher_context *ctx = (mongory_matcher_table_build_sub_matcher_context *)acc;
  if (!MONGORY_VALIDATE_TABLE(ctx->pool, and_sub_condition)) {
    return false; // Element in $and array is not a table.
  }
  ctx->table = and_sub_condition->data.t;
  return and_sub_condition->data.t->each(and_sub_condition->data.t, acc, mongory_matcher_table_build_sub_matcher);
}

/**
 * @brief Creates an "AND" ($and) matcher from an array of condition tables.
 * @param pool Memory pool for allocations.
 *
 * The `$and` operator takes an array of query documents. This function builds
 * a single, flat list of all the sub-matchers from all the query documents,
 * and then combines them into one large AND-connected matcher tree.
 *
 * @param pool Memory pool for allocations.
 * @param condition A `mongory_value` array of table conditions.
 * @return A new $and matcher, or NULL on failure.
 */
mongory_matcher *mongory_matcher_and_new(mongory_memory_pool *pool, mongory_value *and_condition, void *extern_ctx) {
  if (!MONGORY_VALIDATE_ARRAY(pool, and_condition) || !mongory_compile_ctx_enter_depth(pool)) {
    return NULL;
  }

  mongory_matcher *res = NULL;
  mongory_array *array_of_tables = and_condition->data.a;
  if (array_of_tables->count == 0) {
    res = mongory_matcher_always_true_new(pool, and_condition, extern_ctx);
    goto done;
  }

  mongory_array *sub_matchers = mongory_array_new(pool);
  if (sub_matchers == NULL) {
    goto done;
  }

  mongory_matcher_table_build_sub_matcher_context build_ctx = {pool, sub_matchers, extern_ctx, NULL};
  for (size_t i = 0; i < array_of_tables->count; i++) {
    if (!mongory_matcher_build_and_sub_matcher(array_of_tables->get(array_of_tables, i), &build_ctx)) {
      goto done;
    }
  }

  if (sub_matchers->count == 0) {
    res = mongory_matcher_always_true_new(pool, and_condition, extern_ctx);
  } else if (sub_matchers->count == 1) {
    res = (mongory_matcher *)sub_matchers->get(sub_matchers, 0);
  } else {
    res = mongory_matcher_and_of_new(pool, sub_matchers, and_condition, extern_ctx);
  }

done:
  mongory_compile_ctx_leave_depth();
  return res;
}

static mongory_matcher *mongory_matcher_branch_list_new(mongory_memory_pool *pool, mongory_value *condition,
                                                        void *extern_ctx, const char *name,
                                                        mongory_matcher_match_func match_fn, bool empty_is_true,
                                                        bool unwrap_single) {
  if (!MONGORY_VALIDATE_ARRAY(pool, condition) || !mongory_compile_ctx_enter_depth(pool)) {
    return NULL;
  }

  mongory_matcher *res = NULL;
  mongory_array *array_of_tables = condition->data.a;
  if (array_of_tables->count == 0) {
    res = empty_is_true ? mongory_matcher_always_true_new(pool, condition, extern_ctx)
                        : mongory_matcher_always_false_new(pool, condition, extern_ctx);
    goto done;
  }

  mongory_array *sub_matchers = mongory_array_new(pool);
  if (sub_matchers == NULL) {
    goto done;
  }

  for (size_t i = 0; i < array_of_tables->count; i++) {
    mongory_matcher *branch =
        mongory_matcher_condition_new(pool, array_of_tables->get(array_of_tables, i), extern_ctx);
    if (branch == NULL || !sub_matchers->push(sub_matchers, (mongory_value *)branch)) {
      goto done;
    }
  }

  if (unwrap_single && sub_matchers->count == 1) {
    res = (mongory_matcher *)sub_matchers->get(sub_matchers, 0);
  } else {
    res = mongory_matcher_composite_finalize(pool, sub_matchers, condition, extern_ctx, name, match_fn, 2.0, 1.0);
  }

done:
  mongory_compile_ctx_leave_depth();
  return res;
}

mongory_matcher *mongory_matcher_or_new(mongory_memory_pool *pool, mongory_value *or_condition, void *extern_ctx) {
  return mongory_matcher_branch_list_new(pool, or_condition, extern_ctx, "Or", mongory_matcher_or_match, false, true);
}

mongory_matcher *mongory_matcher_nor_new(mongory_memory_pool *pool, mongory_value *nor_condition, void *extern_ctx) {
  return mongory_matcher_branch_list_new(pool, nor_condition, extern_ctx, "Nor", mongory_matcher_nor_match, true, false);
}

// ============================================================================
// Array-based Match Functions ($elemMatch, $every)
// ============================================================================
static inline bool mongory_matcher_array_elem_match(mongory_matcher *matcher, mongory_value *target, bool stop_on) {
  if (!matcher || target == NULL || target->type != MONGORY_TYPE_ARRAY || target->data.a == NULL ||
      target->data.a->count == 0) {
    return false;
  }
  mongory_array *target_array = target->data.a;
  for (size_t i = 0; i < target_array->count; i++) {
    if (mongory_matcher_and_match(matcher, target_array->get(target_array, i)) == stop_on) {
      return stop_on;
    }
  }
  return !stop_on;
}

static inline bool mongory_matcher_elem_match_match(mongory_matcher *matcher, mongory_value *elem_match_target) {
  return mongory_matcher_array_elem_match(matcher, elem_match_target, true);
}

static inline bool mongory_matcher_every_match(mongory_matcher *matcher, mongory_value *every_match_target) {
  return mongory_matcher_array_elem_match(matcher, every_match_target, false);
}

static mongory_matcher *mongory_matcher_array_elem_new(mongory_memory_pool *pool, mongory_value *condition,
                                                       void *extern_ctx, const char *name,
                                                       mongory_matcher_match_func match_fn) {
  if (!MONGORY_VALIDATE_TABLE(pool, condition) || !mongory_compile_ctx_enter_depth(pool)) {
    return NULL;
  }

  mongory_matcher *res = NULL;
  mongory_array *sub_matchers = mongory_array_new(pool);
  if (sub_matchers == NULL) {
    goto done;
  }

  mongory_matcher_table_build_sub_matcher_context build_ctx = {pool, sub_matchers, extern_ctx, NULL};
  size_t saved_field_depth = mongory_compile_ctx_reset_field();
  bool built = mongory_matcher_build_and_sub_matcher(condition, &build_ctx);
  mongory_compile_ctx_restore_field(saved_field_depth);
  if (!built) {
    goto done;
  }

  res = mongory_matcher_composite_finalize(pool, sub_matchers, condition, extern_ctx, name, match_fn, 8.0, 2.0);

done:
  mongory_compile_ctx_leave_depth();
  return res;
}

mongory_matcher *mongory_matcher_elem_match_new(mongory_memory_pool *pool, mongory_value *elem_match_condition,
                                                void *extern_ctx) {
  return mongory_matcher_array_elem_new(pool, elem_match_condition, extern_ctx, "ElemMatch",
                                        mongory_matcher_elem_match_match);
}

mongory_matcher *mongory_matcher_every_new(mongory_memory_pool *pool, mongory_value *every_condition, void *extern_ctx) {
  return mongory_matcher_array_elem_new(pool, every_condition, extern_ctx, "Every", mongory_matcher_every_match);
}

// ============================================================================
// Helper Functions
// ============================================================================
static mongory_array *mongory_matcher_sort_matchers(mongory_array *sub_matchers) {
  if (!sub_matchers || !sub_matchers->pool) {
    return NULL;
  }
  if (sub_matchers->count <= 1) {
    return sub_matchers;
  }
  mongory_array *sorted = mongory_array_new(sub_matchers->pool);
  if (sorted == NULL) {
    return NULL;
  }
  for (size_t i = 0; i < sub_matchers->count; i++) {
    mongory_value *item = sub_matchers->get(sub_matchers, i);
    if (!sorted->push(sorted, item)) {
      return NULL;
    }
    size_t key_prio = (size_t)(((mongory_matcher *)item)->priority * 10000);
    size_t j = i;
    while (j > 0) {
      mongory_value *prev = sorted->get(sorted, j - 1);
      size_t prev_prio = (size_t)(((mongory_matcher *)prev)->priority * 10000);
      if (prev_prio <= key_prio) {
        break;
      }
      sorted->set(sorted, j, prev);
      j--;
    }
    if (j != i) {
      sorted->set(sorted, j, item);
    }
  }
  return sorted;
}

void mongory_matcher_resort_composite(mongory_composite_matcher *composite) {
  if (!composite) {
    return;
  }
  mongory_array *cur = mongory_atomic_load_ptr_acquire(&composite->children);
  if (!cur || cur->count <= 1) {
    return;
  }
  mongory_array *sorted = mongory_matcher_sort_matchers(cur);
  if (sorted != NULL) {
    mongory_atomic_store_ptr_release(&composite->children, sorted);
  }
}

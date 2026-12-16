/**
 * @file matcher.c
 * @brief Implements the generic mongory_matcher constructor.
 *
 * This file provides the implementation for the top-level matcher creation
 * function.
 */
#include <stdio.h>
#include <string.h>
#include "mongory-core/matchers/matcher.h" // Public API
#include "../foundations/utils.h"           // For mongory_string_cpyf
// Required internal headers for delegation
#include "../foundations/config_private.h" // Potentially for global settings
#include "../foundations/memory_pool_private.h"
#include "base_matcher.h"                  // For mongory_matcher_base_new if used directly
#include "composite_matcher.h"             // For mongory_matcher_condition_new
#include "value_matcher.h"               // Potentially for other default constructions
#include "mongory-core/foundations/array.h"
#include "../foundations/string_buffer.h"
#include "mongory-core/foundations/memory_pool.h"
#include "mongory-core/foundations/value.h"
#include <mongory-core.h> // General include, might not be strictly necessary here


// ============================================================================
// Dotted-Key Condition Expansion
// ============================================================================

static mongory_value *mongory_expand_table(mongory_memory_pool *pool, mongory_value *value, size_t depth);

static bool mongory_expand_deep_merge_set(mongory_memory_pool *pool, mongory_table *table, const char *key,
                                          mongory_value *value);

typedef struct mongory_expand_merge_ctx {
  mongory_memory_pool *pool;
  mongory_table *target;
} mongory_expand_merge_ctx;

static bool mongory_expand_merge_each(const char *key, mongory_value *value, void *acc) {
  mongory_expand_merge_ctx *ctx = (mongory_expand_merge_ctx *)acc;
  return mongory_expand_deep_merge_set(ctx->pool, ctx->target, key, value);
}

static bool mongory_expand_deep_merge_set(mongory_memory_pool *pool, mongory_table *table, const char *key,
                                          mongory_value *value) {
  mongory_value *existing = table->get(table, key);
  if (!existing) {
    return table->set(table, key, value);
  }
  if (existing->type == MONGORY_TYPE_TABLE && existing->data.t &&
      value && value->type == MONGORY_TYPE_TABLE && value->data.t &&
      key[0] != '$') {
    mongory_expand_merge_ctx ctx = {pool, existing->data.t};
    return value->data.t->each(value->data.t, &ctx, mongory_expand_merge_each);
  }
  // Leaf collision: preserve both conditions in `$and`.
  table->del(table, key);
  mongory_table *left_branch = mongory_table_new(pool);
  mongory_table *right_branch = mongory_table_new(pool);
  if (!left_branch || !right_branch) {
    return false;
  }
  if (!left_branch->set(left_branch, key, existing) || !right_branch->set(right_branch, key, value)) {
    return false;
  }
  mongory_value *left_val = mongory_value_wrap_t(pool, left_branch);
  mongory_value *right_val = mongory_value_wrap_t(pool, right_branch);
  if (!left_val || !right_val) {
    return false;
  }

  mongory_value *and_val = table->get(table, "$and");
  mongory_array *and_arr = NULL;
  if (and_val && and_val->type == MONGORY_TYPE_ARRAY && and_val->data.a) {
    and_arr = and_val->data.a;
  } else {
    and_arr = mongory_array_new(pool);
    if (!and_arr) {
      return false;
    }
    if (and_val) {
      mongory_table *prev_and = mongory_table_new(pool);
      if (!prev_and || !prev_and->set(prev_and, "$and", and_val)) {
        return false;
      }
      mongory_value *prev_and_val = mongory_value_wrap_t(pool, prev_and);
      if (!prev_and_val || !and_arr->push(and_arr, prev_and_val)) {
        return false;
      }
    }
    mongory_value *and_arr_val = mongory_value_wrap_a(pool, and_arr);
    if (!and_arr_val || !table->set(table, "$and", and_arr_val)) {
      return false;
    }
  }
  return and_arr->push(and_arr, left_val) && and_arr->push(and_arr, right_val);
}

static char **mongory_split_dotted_key(mongory_memory_pool *pool, const char *key, size_t base_depth,
                                       size_t *count_out) {
  size_t len = strlen(key);
  char *buf = (char *)MG_ALLOC(pool, len + 1);
  if (!buf) {
    pool->error = &MONGORY_ALLOC_ERROR;
    return NULL;
  }
  size_t out = 0;
  size_t segments = 1;
  for (size_t i = 0; i < len; i++) {
    if (key[i] == '\\' && key[i + 1] == '.') {
      buf[out++] = '.';
      i++;
    } else if (key[i] == '.') {
      buf[out++] = '\0';
      segments++;
    } else {
      buf[out++] = key[i];
    }
  }
  buf[out] = '\0';
  while (segments > 1 && out > 0 && buf[out - 1] == '\0') {
    out--;
    segments--;
  }

  size_t max_depth = mongory_compile_ctx_max_depth();
  if (max_depth > 0 && base_depth + (segments - 1) > max_depth) {
    pool->error = &MONGORY_DEPTH_LIMIT_ERROR;
    return NULL;
  }

  char **parts = MG_ALLOC_ARY(pool, char *, segments);
  if (!parts) {
    pool->error = &MONGORY_ALLOC_ERROR;
    return NULL;
  }
  char *cursor = buf;
  for (size_t i = 0; i < segments; i++) {
    parts[i] = cursor;
    cursor += strlen(cursor) + 1;
  }
  *count_out = segments;
  return parts;
}

static inline bool mongory_is_logical_list_op(const char *key) {
  return strcmp(key, "$and") == 0 || strcmp(key, "$or") == 0 || strcmp(key, "$nor") == 0;
}

static inline bool mongory_is_nested_table_op(const char *key) {
  return strcmp(key, "$elemMatch") == 0 || strcmp(key, "$every") == 0 ||
         strcmp(key, "$not") == 0 || strcmp(key, "$size") == 0;
}

static mongory_value *mongory_expand_value_for_key(mongory_memory_pool *pool, const char *key, mongory_value *value,
                                                   size_t depth) {
  if (!value) {
    return value;
  }
  if (key[0] == '$') {
    if (mongory_is_logical_list_op(key)) {
      if (value->type != MONGORY_TYPE_ARRAY || !value->data.a) {
        return value;
      }
      mongory_array *src = value->data.a;
      mongory_array *dst = mongory_array_new(pool);
      if (!dst) {
        return NULL;
      }
      for (size_t i = 0; i < src->count; i++) {
        mongory_value *elem = src->get(src, i);
        mongory_value *norm = (elem && elem->type == MONGORY_TYPE_TABLE && elem->data.t)
                                  ? mongory_expand_table(pool, elem, depth + 1)
                                  : elem;
        if (pool->error != NULL || !dst->push(dst, norm)) {
          return NULL;
        }
      }
      mongory_value *wrapped = mongory_value_wrap_a(pool, dst);
      if (wrapped) {
        wrapped->origin = value->origin;
      }
      return wrapped;
    }
    if (mongory_is_nested_table_op(key)) {
      if (value->type == MONGORY_TYPE_TABLE && value->data.t) {
        return mongory_expand_table(pool, value, depth + 1);
      }
    }
    // Literal comparison/inclusion/existence/regex and custom operators keep raw operands verbatim.
    return value;
  }
  if (value->type == MONGORY_TYPE_TABLE && value->data.t) {
    return mongory_expand_table(pool, value, depth + 1);
  }
  return value;
}

typedef struct mongory_expand_table_ctx {
  mongory_memory_pool *pool;
  mongory_table *result;
  size_t depth;
} mongory_expand_table_ctx;

static bool mongory_expand_table_pair(const char *key, mongory_value *value, void *acc) {
  mongory_expand_table_ctx *ctx = (mongory_expand_table_ctx *)acc;
  mongory_memory_pool *pool = ctx->pool;
  size_t count = 0;
  char **parts = mongory_split_dotted_key(pool, key, ctx->depth, &count);
  if (!parts) {
    return false;
  }

  mongory_value *nested = mongory_expand_value_for_key(pool, parts[count - 1], value, ctx->depth + (count - 1));
  if (pool->error != NULL || (value != NULL && nested == NULL)) {
    return false;
  }
  for (size_t i = count - 1; i >= 1; i--) {
    mongory_table *wrapper = mongory_table_new(pool);
    if (!wrapper || !wrapper->set(wrapper, parts[i], nested)) {
      return false;
    }
    nested = mongory_value_wrap_t(pool, wrapper);
    if (!nested) {
      return false;
    }
  }
  return mongory_expand_deep_merge_set(pool, ctx->result, parts[0], nested);
}

static mongory_value *mongory_expand_table(mongory_memory_pool *pool, mongory_value *value, size_t depth) {
  size_t max_depth = mongory_compile_ctx_max_depth();
  if (max_depth > 0 && depth > max_depth) {
    pool->error = &MONGORY_DEPTH_LIMIT_ERROR;
    return NULL;
  }
  mongory_table *result = mongory_table_new(pool);
  if (!result) {
    return NULL;
  }
  mongory_expand_table_ctx ctx = {pool, result, depth};
  if (!value->data.t->each(value->data.t, &ctx, mongory_expand_table_pair) || pool->error != NULL) {
    return NULL;
  }
  mongory_value *wrapped = mongory_value_wrap_t(pool, result);
  if (wrapped) {
    wrapped->origin = value->origin;
  }
  return wrapped;
}

typedef struct mongory_dot_scan_ctx {
  size_t depth;
  bool found;
} mongory_dot_scan_ctx;

static bool mongory_table_needs_dot_expansion(mongory_value *value, size_t depth);

static bool mongory_dot_scan_pair(const char *key, mongory_value *value, void *acc) {
  mongory_dot_scan_ctx *ctx = (mongory_dot_scan_ctx *)acc;
  if (strchr(key, '.') != NULL) {
    ctx->found = true;
    return false;
  }
  if (!value) {
    return true;
  }
  if (key[0] == '$') {
    if (mongory_is_logical_list_op(key)) {
      if (value->type == MONGORY_TYPE_ARRAY && value->data.a) {
        mongory_array *arr = value->data.a;
        for (size_t i = 0; i < arr->count; i++) {
          mongory_value *elem = arr->get(arr, i);
          if (elem && elem->type == MONGORY_TYPE_TABLE && elem->data.t &&
              mongory_table_needs_dot_expansion(elem, ctx->depth + 1)) {
            ctx->found = true;
            return false;
          }
        }
      }
      return true;
    }
    if (mongory_is_nested_table_op(key) &&
        value->type == MONGORY_TYPE_TABLE && value->data.t &&
        mongory_table_needs_dot_expansion(value, ctx->depth + 1)) {
      ctx->found = true;
      return false;
    }
    return true;
  }
  if (value->type == MONGORY_TYPE_TABLE && value->data.t &&
      mongory_table_needs_dot_expansion(value, ctx->depth + 1)) {
    ctx->found = true;
    return false;
  }
  return true;
}

static bool mongory_table_needs_dot_expansion(mongory_value *value, size_t depth) {
  size_t max_depth = mongory_compile_ctx_max_depth();
  if (max_depth > 0 && depth > max_depth) {
    return false;
  }
  mongory_dot_scan_ctx ctx = {depth, false};
  value->data.t->each(value->data.t, &ctx, mongory_dot_scan_pair);
  return ctx.found;
}

mongory_matcher_options mongory_matcher_options_default(void) {
  mongory_matcher_options opts;
  opts.max_depth = MONGORY_DEFAULT_MAX_DEPTH;
  opts.max_nodes = MONGORY_DEFAULT_MAX_NODES;
  return opts;
}

mongory_matcher *mongory_matcher_new_with_options(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx,
                                                  const mongory_matcher_options *options) {
  if (!MONGORY_VALIDATE_TABLE(pool, condition)) {
    return NULL;
  }
  mongory_compile_ctx saved = options ? mongory_compile_ctx_begin_with_limits(options->max_depth, options->max_nodes)
                                      : mongory_compile_ctx_begin();
  mongory_value *expanded = mongory_table_needs_dot_expansion(condition, 1)
                                ? mongory_expand_table(pool, condition, 1)
                                : condition;
  mongory_matcher *matcher = (expanded && pool->error == NULL)
                                 ? mongory_matcher_condition_new(pool, expanded, extern_ctx)
                                 : NULL;
  mongory_compile_ctx_end(saved);
  return matcher;
}

mongory_matcher *mongory_matcher_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return mongory_matcher_new_with_options(pool, condition, extern_ctx, NULL);
}

/**
 * @brief Executes the matching logic for the given matcher.
 *
 * This function is a polymorphic wrapper. It invokes the `match` function
 * pointer on the specific `mongory_matcher` instance, which will be one of
 * the internal matching functions (e.g., from a compare_matcher or
 * composite_matcher).
 *
 * @param matcher The matcher to use.
 * @param value The value to check against the matcher's condition.
 * @return True if the value satisfies the matcher's condition, false otherwise.
 */
bool mongory_matcher_match(mongory_matcher *matcher, mongory_value *value) {
  if (!matcher || !matcher->match) {
    return false;
  }
  return matcher->match(matcher, value);
}

static void mongory_matcher_classify_node(const char *name, const char **kind_out, const char **op_out) {
  if (strcmp(name, "And") == 0) {
    *kind_out = "and";
    *op_out = NULL;
    return;
  }
  if (strcmp(name, "Or") == 0) {
    *kind_out = "or";
    *op_out = NULL;
    return;
  }
  if (strcmp(name, "Nor") == 0) {
    *kind_out = "nor";
    *op_out = NULL;
    return;
  }
  if (strcmp(name, "Not") == 0) {
    *kind_out = "not";
    *op_out = NULL;
    return;
  }
  if (strcmp(name, "Field") == 0) {
    *kind_out = "field";
    *op_out = NULL;
    return;
  }
  if (strcmp(name, "ElemMatch") == 0) {
    *kind_out = "elem_match";
    *op_out = "$elemMatch";
    return;
  }
  if (strcmp(name, "Every") == 0) {
    *kind_out = "every";
    *op_out = "$every";
    return;
  }
  if (strcmp(name, "Size") == 0) {
    *kind_out = "size";
    *op_out = "$size";
    return;
  }
  if (strcmp(name, "Eq") == 0) {
    *kind_out = "operator";
    *op_out = "$eq";
    return;
  }
  if (strcmp(name, "Ne") == 0) {
    *kind_out = "operator";
    *op_out = "$ne";
    return;
  }
  if (strcmp(name, "Gt") == 0) {
    *kind_out = "operator";
    *op_out = "$gt";
    return;
  }
  if (strcmp(name, "Gte") == 0) {
    *kind_out = "operator";
    *op_out = "$gte";
    return;
  }
  if (strcmp(name, "Lt") == 0) {
    *kind_out = "operator";
    *op_out = "$lt";
    return;
  }
  if (strcmp(name, "Lte") == 0) {
    *kind_out = "operator";
    *op_out = "$lte";
    return;
  }
  if (strcmp(name, "In") == 0) {
    *kind_out = "operator";
    *op_out = "$in";
    return;
  }
  if (strcmp(name, "Nin") == 0) {
    *kind_out = "operator";
    *op_out = "$nin";
    return;
  }
  if (strcmp(name, "Exists") == 0) {
    *kind_out = "operator";
    *op_out = "$exists";
    return;
  }
  if (strcmp(name, "Present") == 0) {
    *kind_out = "operator";
    *op_out = "$present";
    return;
  }
  if (strcmp(name, "Regex") == 0) {
    *kind_out = "operator";
    *op_out = "$regex";
    return;
  }
  if (strcmp(name, "Always True") == 0 || strcmp(name, "Always False") == 0) {
    *kind_out = "operator";
    *op_out = NULL;
    return;
  }
  *kind_out = "custom";
  *op_out = name[0] == '$' ? name : NULL;
}

static bool mongory_tree_set(mongory_memory_pool *pool, mongory_table *node, const char *key, mongory_value *val) {
  return val != NULL && node->set(node, (char *)key, val) && pool->error == NULL;
}

static mongory_table *mongory_matcher_init_tree_node(mongory_memory_pool *pool, mongory_matcher *matcher,
                                                     mongory_array *children, int order) {
  mongory_table *node = mongory_table_new(pool);
  if (!node || pool->error != NULL) {
    return NULL;
  }
  const char *name = matcher->name ? matcher->name : "";
  const char *kind = NULL;
  const char *op = NULL;
  mongory_matcher_classify_node(name, &kind, &op);

  const char *field_name = NULL;
  if (strcmp(kind, "field") == 0) {
    mongory_field_matcher *field_matcher = (mongory_field_matcher *)matcher;
    field_name = field_matcher->field;
  }

  char *label = NULL;
  if (field_name) {
    label = mongory_string_cpyf(pool, "Field(\"%s\")", field_name);
  } else if (strcmp(kind, "and") == 0 || strcmp(kind, "or") == 0 || strcmp(kind, "nor") == 0 ||
             strcmp(kind, "not") == 0) {
    label = mongory_string_cpy(pool, (char *)name);
  } else if (strcmp(kind, "elem_match") == 0 || strcmp(kind, "every") == 0 || strcmp(kind, "size") == 0) {
    label = mongory_string_cpy(pool, (char *)op);
  } else if (strcmp(kind, "operator") == 0 && op == NULL) {
    label = mongory_string_cpy(pool, (char *)name);
  } else {
    char *cond_str = (matcher->condition && matcher->condition->to_str) ? matcher->condition->to_str(matcher->condition, pool) : NULL;
    if (pool->error != NULL) {
      return NULL;
    }
    const char *prefix = op ? op : name;
    label = mongory_string_cpyf(pool, "%s(%s)", prefix, cond_str ? cond_str : "null");
  }
  if (!label || pool->error != NULL) {
    return NULL;
  }

  if (!mongory_tree_set(pool, node, "kind", mongory_value_wrap_s(pool, (char *)kind)) ||
      !mongory_tree_set(pool, node, "label", mongory_value_wrap_s(pool, label)) ||
      !mongory_tree_set(pool, node, "priority", mongory_value_wrap_d(pool, matcher->priority))) {
    return NULL;
  }
  if (order >= 0 && !mongory_tree_set(pool, node, "order", mongory_value_wrap_i(pool, (int64_t)order))) {
    return NULL;
  }
  if (op && !mongory_tree_set(pool, node, "operator", mongory_value_wrap_s(pool, (char *)op))) {
    return NULL;
  }
  if (field_name && !mongory_tree_set(pool, node, "field", mongory_value_wrap_s(pool, (char *)field_name))) {
    return NULL;
  }
  if (!mongory_tree_set(pool, node, "children", mongory_value_wrap_a(pool, children))) {
    return NULL;
  }
  return node;
}

static mongory_value *mongory_matcher_build_explain_node(
    mongory_matcher *matcher,
    mongory_memory_pool *pool,
    bool as_skip,
    int order
) {
  if (!MONGORY_VALIDATE_PTR(pool, matcher)) {
    return NULL;
  }
  mongory_array *children = mongory_array_new(pool);
  if (!children || pool->error != NULL) {
    return NULL;
  }

  if (matcher->traverse == mongory_matcher_composite_traverse) {
    mongory_composite_matcher *composite = (mongory_composite_matcher *)matcher;
    mongory_matcher **src_children = mongory_atomic_load_ptr_acquire(&composite->children);
    size_t total = src_children ? composite->child_count : 0;
    for (size_t i = 0; i < total; i++) {
      mongory_matcher *child = src_children[i];
      mongory_value *child_node = mongory_matcher_build_explain_node(child, pool, as_skip, (int)i);
      if (!child_node || pool->error != NULL) {
        return NULL;
      }
      children->push(children, child_node);
    }
  } else if (matcher->traverse == mongory_matcher_value_traverse) {
    mongory_value_matcher *literal = (mongory_value_matcher *)matcher;
    mongory_matcher *arm = mongory_literal_load_implicit(literal);
    mongory_matcher *next = arm ? arm : literal->delegate_matcher;
    if (next) {
      mongory_value *child_node = mongory_matcher_build_explain_node(next, pool, as_skip, -1);
      if (!child_node || pool->error != NULL) {
        return NULL;
      }
      children->push(children, child_node);
    }
  }

  mongory_table *node = mongory_matcher_init_tree_node(pool, matcher, children, order);
  if (!node) {
    return NULL;
  }
  if (as_skip) {
    if (!mongory_tree_set(pool, node, "status", mongory_value_wrap_s(pool, "skip")) ||
        !mongory_tree_set(pool, node, "detail", mongory_value_wrap_s(pool, "short-circuited"))) {
      return NULL;
    }
  }
  return mongory_value_wrap_t(pool, node);
}

static void mongory_explain_tree_print_node(
    mongory_value *node_val,
    mongory_memory_pool *pool,
    const char *prefix,
    int count,
    int total
) {
  if (!node_val || node_val->type != MONGORY_TYPE_TABLE || !node_val->data.t) {
    return;
  }
  mongory_table *node = node_val->data.t;
  mongory_value *label_val = node->get(node, "label");
  mongory_value *children_val = node->get(node, "children");

  const char *connection = "";
  const char *indent = "";
  if (total > 0) {
    if (total - count == 1) {
      connection = "└─ ";
      indent = "   ";
    } else {
      connection = "├─ ";
      indent = "│  ";
    }
  }

  const char *label = (label_val && label_val->type == MONGORY_TYPE_STRING && label_val->data.s) ? label_val->data.s : "";
  printf("%s%s%s\n", prefix, connection, label);

  if (children_val && children_val->type == MONGORY_TYPE_ARRAY && children_val->data.a) {
    mongory_array *children = children_val->data.a;
    int child_total = (int)children->count;
    char *next_prefix = mongory_string_cpyf(pool, "%s%s", prefix, indent);
    if (!next_prefix) {
      return;
    }
    for (int i = 0; i < child_total; i++) {
      mongory_explain_tree_print_node(children->get(children, i), pool, next_prefix, i, child_total);
    }
  }
}

mongory_value *mongory_matcher_explain_tree(mongory_matcher *matcher, mongory_memory_pool *temp_pool) {
  if (!MONGORY_VALIDATE_PTR(temp_pool, matcher)) {
    return NULL;
  }
  mongory_memory_pool_lock(matcher->pool);
  mongory_value *tree = mongory_matcher_build_explain_node(matcher, temp_pool, false, -1);
  mongory_memory_pool_unlock(matcher->pool);
  return tree;
}

void mongory_matcher_explain(mongory_matcher *matcher, mongory_memory_pool *temp_pool) {
  mongory_value *tree = mongory_matcher_explain_tree(matcher, temp_pool);
  if (tree != NULL) {
    mongory_explain_tree_print_node(tree, temp_pool, "", 0, 0);
  }
}

typedef struct mongory_matcher_traced_match_context {
  mongory_matcher *matcher;
  mongory_value *record;
  bool matched;
  int level;
} mongory_matcher_traced_match_context;

static bool mongory_matcher_traced_match(mongory_matcher *matcher, mongory_value *value) {
  if (!matcher || !matcher->original_match) {
    return false;
  }
  bool matched = matcher->original_match(matcher, value);
  mongory_array *trace_stack = matcher->trace_stack;
  if (!trace_stack || !mongory_validate_pool(trace_stack->pool)) {
    return matched;
  }
  mongory_memory_pool *pool = trace_stack->pool;

  mongory_matcher_traced_match_context *trace_result = MG_ALLOC_PTR(pool, mongory_matcher_traced_match_context);
  if (!trace_result) {
    return matched;
  }
  trace_result->matcher = matcher;
  trace_result->record = value;
  trace_result->matched = matched;
  trace_result->level = matcher->trace_level;
  mongory_value *wrapped = mongory_value_wrap_ptr(pool, (void *)trace_result);
  if (wrapped) {
    trace_stack->push(trace_stack, wrapped);
  }

  return matched;
}

static bool mongory_matcher_enable_trace_cb(mongory_matcher *matcher, mongory_matcher_traverse_context *ctx) {
  matcher->trace_stack = (mongory_array *)ctx->acc;
  matcher->trace_level = ctx->level;
  matcher->match = mongory_matcher_traced_match;
  if (matcher->traverse == mongory_matcher_value_traverse) {
    mongory_value_matcher *literal = (mongory_value_matcher *)matcher;
    if (mongory_literal_load_implicit(literal) && literal->delegate_matcher) {
      mongory_matcher_traverse_context delegate_ctx = {
          .level = ctx->level + 1,
          .acc = ctx->acc,
          .callback = ctx->callback,
      };
      literal->delegate_matcher->traverse(literal->delegate_matcher, &delegate_ctx);
    }
  }
  return true;
}

static bool mongory_matcher_disable_trace_cb(mongory_matcher *matcher, mongory_matcher_traverse_context *ctx) {
  matcher->match = matcher->original_match;
  matcher->trace_stack = NULL;
  if (matcher->traverse == mongory_matcher_value_traverse) {
    mongory_value_matcher *literal = (mongory_value_matcher *)matcher;
    if (mongory_literal_load_implicit(literal) && literal->delegate_matcher) {
      mongory_matcher_traverse_context delegate_ctx = {
          .level = ctx->level + 1,
          .callback = ctx->callback,
      };
      literal->delegate_matcher->traverse(literal->delegate_matcher, &delegate_ctx);
    }
  }
  return true;
}

static bool mongory_matcher_ptr_in_array(mongory_array *arr, mongory_matcher *target) {
  int total = arr ? (int)arr->count : 0;
  for (int i = 0; i < total; i++) {
    mongory_value *v = arr->get(arr, i);
    if (v && v->data.ptr == (void *)target) {
      return true;
    }
  }
  return false;
}

static mongory_array *mongory_matcher_build_trace_nodes(
    mongory_array *traces,
    int level,
    mongory_memory_pool *pool,
    mongory_array *executed_matchers_out
) {
  if (!MONGORY_VALIDATE_PTR(pool, traces) || !MONGORY_VALIDATE_PTR(pool, traces->get)) {
    return NULL;
  }
  mongory_array *nodes = mongory_array_new(pool);
  mongory_array *group = mongory_array_new(pool);
  if (!nodes || !group || pool->error != NULL) {
    return NULL;
  }
  int total = (int)traces->count;
  for (int i = 0; i < total; i++) {
    mongory_value *item = traces->get(traces, i);
    if (!MONGORY_VALIDATE_PTR(pool, item) || !MONGORY_VALIDATE_PTR(pool, item->data.ptr)) {
      return NULL;
    }
    mongory_matcher_traced_match_context *entry = (mongory_matcher_traced_match_context *)item->data.ptr;
    if (entry->level == level) {
      if (executed_matchers_out) {
        mongory_value *ptr_val = mongory_value_wrap_ptr(pool, (void *)entry->matcher);
        if (!ptr_val || !executed_matchers_out->push(executed_matchers_out, ptr_val)) {
          return NULL;
        }
      }
      mongory_array *executed_children = mongory_array_new(pool);
      if (!executed_children || pool->error != NULL) {
        return NULL;
      }
      mongory_array *children = mongory_matcher_build_trace_nodes(group, level + 1, pool, executed_children);
      if (!children || pool->error != NULL) {
        return NULL;
      }

      mongory_matcher *m = entry->matcher;
      if (m->traverse == mongory_matcher_composite_traverse) {
        mongory_composite_matcher *comp = (mongory_composite_matcher *)m;
        mongory_matcher **src_children = mongory_atomic_load_ptr_acquire(&comp->children);
        size_t child_total = src_children ? comp->child_count : 0;
        for (size_t j = 0; j < child_total; j++) {
          mongory_matcher *child = src_children[j];
          if (!mongory_matcher_ptr_in_array(executed_children, child)) {
            mongory_value *skip_node = mongory_matcher_build_explain_node(child, pool, true, (int)j);
            if (!skip_node || pool->error != NULL) {
              return NULL;
            }
            children->push(children, skip_node);
          }
        }
      } else if (m->traverse == mongory_matcher_value_traverse) {
        mongory_value_matcher *lit = (mongory_value_matcher *)m;
        mongory_matcher *arm = mongory_literal_load_implicit(lit);
        mongory_matcher *next = arm ? arm : lit->delegate_matcher;
        if (next && children->count == 0) {
          mongory_value *skip_node = mongory_matcher_build_explain_node(next, pool, true, -1);
          if (!skip_node || pool->error != NULL) {
            return NULL;
          }
          children->push(children, skip_node);
        }
      }

      mongory_table *node = mongory_matcher_init_tree_node(pool, m, children, -1);
      if (!node) {
        return NULL;
      }
      bool exists = entry->record != NULL;
      if (!mongory_tree_set(pool, node, "status", mongory_value_wrap_s(pool, entry->matched ? "pass" : "fail")) ||
          !mongory_tree_set(pool, node, "exists", mongory_value_wrap_b(pool, exists))) {
        return NULL;
      }
      if (exists) {
        if (!mongory_tree_set(pool, node, "value", entry->record)) {
          return NULL;
        }
        char *vtxt = entry->record->to_str ? entry->record->to_str(entry->record, pool) : NULL;
        if (pool->error != NULL) {
          return NULL;
        }
        if (vtxt && !mongory_tree_set(pool, node, "value_text", mongory_value_wrap_s(pool, vtxt))) {
          return NULL;
        }
      } else {
        if (!mongory_tree_set(pool, node, "value_text", mongory_value_wrap_s(pool, "<missing>"))) {
          return NULL;
        }
      }

      mongory_value *wrapped_node = mongory_value_wrap_t(pool, node);
      if (!wrapped_node || !nodes->push(nodes, wrapped_node) || pool->error != NULL) {
        return NULL;
      }
      group = mongory_array_new(pool);
      if (!group) {
        return NULL;
      }
    } else {
      if (!group->push(group, item)) {
        return NULL;
      }
    }
  }
  return nodes;
}

void mongory_matcher_enable_trace_at(mongory_matcher *matcher, mongory_array *trace_stack, int level) {
  if (!matcher || !trace_stack || !trace_stack->pool) {
    return;
  }
  if (!MONGORY_VALIDATE_PTR(trace_stack->pool, matcher->traverse)) {
    return;
  }
  mongory_matcher_traverse_context ctx = {
      .level = level,
      .acc = (void *)trace_stack,
      .callback = mongory_matcher_enable_trace_cb,
  };
  matcher->traverse(matcher, &ctx);
}

void mongory_matcher_enable_trace(mongory_matcher *matcher, mongory_memory_pool *temp_pool) {
  if (!MONGORY_VALIDATE_PTR(temp_pool, matcher) || !MONGORY_VALIDATE_PTR(temp_pool, matcher->traverse)) {
    return;
  }
  mongory_array *trace_stack = mongory_array_new(temp_pool);
  if (!trace_stack) {
    return;
  }
  mongory_matcher_enable_trace_at(matcher, trace_stack, 0);
}

void mongory_matcher_disable_trace(mongory_matcher *matcher) {
  if (!matcher || !matcher->pool) {
    return;
  }
  if (!MONGORY_VALIDATE_PTR(matcher->pool, matcher->traverse)) {
    return;
  }
  mongory_matcher_traverse_context ctx = {
      .level = 0,
      .callback = mongory_matcher_disable_trace_cb,
  };
  matcher->traverse(matcher, &ctx);
}

static void mongory_matcher_print_trace_node(mongory_value *node_val, mongory_memory_pool *pool, int level) {
  if (!node_val || node_val->type != MONGORY_TYPE_TABLE || !node_val->data.t) {
    return;
  }
  mongory_table *node = node_val->data.t;
  mongory_value *label_val = node->get(node, "label");
  mongory_value *vtxt_val = node->get(node, "value_text");
  mongory_value *status_val = node->get(node, "status");
  mongory_value *children_val = node->get(node, "children");

  const char *label = (label_val && label_val->type == MONGORY_TYPE_STRING && label_val->data.s) ? label_val->data.s : "";
  const char *res_raw = (status_val && status_val->type == MONGORY_TYPE_STRING && status_val->data.s) ? status_val->data.s : "fail";
  bool is_skip = strcmp(res_raw, "skip") == 0;
  bool is_pass = strcmp(res_raw, "pass") == 0;
  const char *res_label = is_skip ? (mongory_matcher_trace_result_colorful ? "\e[30;43mSkipped\e[0m" : "Skipped")
                        : is_pass ? (mongory_matcher_trace_result_colorful ? "\e[30;42mMatched\e[0m" : "Matched")
                                  : (mongory_matcher_trace_result_colorful ? "\e[30;41mMismatch\e[0m" : "Mismatch");

  const char *vtxt = (vtxt_val && vtxt_val->type == MONGORY_TYPE_STRING && vtxt_val->data.s) ? vtxt_val->data.s : "<missing>";

  for (int i = 0; i < level * 2; i++) {
    putchar(' ');
  }
  if (is_skip) {
    printf("[%s] %s\n", res_label, label);
  } else {
    printf("[%s] %s | value=%s\n", res_label, label, vtxt);
  }

  if (children_val && children_val->type == MONGORY_TYPE_ARRAY && children_val->data.a) {
    mongory_array *children = children_val->data.a;
    int child_total = (int)children->count;
    for (int i = 0; i < child_total; i++) {
      mongory_matcher_print_trace_node(children->get(children, i), pool, level + 1);
    }
  }
}

void mongory_matcher_print_trace(mongory_matcher *matcher) {
  if (!matcher || matcher->trace_stack == NULL || matcher->trace_stack->pool == NULL) {
    return;
  }
  mongory_memory_pool *pool = matcher->trace_stack->pool;
  mongory_array *roots = mongory_matcher_build_trace_nodes(matcher->trace_stack, 0, pool, NULL);
  if (!roots || pool->error != NULL) {
    return;
  }
  int total = (int)roots->count;
  for (int i = 0; i < total; i++) {
    mongory_matcher_print_trace_node(roots->get(roots, i), pool, 0);
  }
}

mongory_value *mongory_matcher_trace_tree(mongory_matcher *matcher, mongory_value *value) {
  mongory_memory_pool *pool = (value && value->pool) ? value->pool : (matcher ? matcher->pool : NULL);
  if (!MONGORY_VALIDATE_PTR(pool, matcher) || !MONGORY_VALIDATE_PTR(pool, matcher->match)) {
    return NULL;
  }
  mongory_matcher_enable_trace(matcher, pool);
  if (pool->error != NULL) {
    mongory_matcher_disable_trace(matcher);
    return NULL;
  }
  matcher->match(matcher, value);
  mongory_array *roots = mongory_matcher_build_trace_nodes(matcher->trace_stack, 0, pool, NULL);
  mongory_matcher_disable_trace(matcher);
  if (!roots || roots->count == 0 || pool->error != NULL) {
    return NULL;
  }
  return roots->get(roots, 0);
}

bool mongory_matcher_trace(mongory_matcher *matcher, mongory_value *value) {
  mongory_memory_pool *pool = (value && value->pool) ? value->pool : (matcher ? matcher->pool : NULL);
  if (!MONGORY_VALIDATE_PTR(pool, matcher) || !MONGORY_VALIDATE_PTR(pool, matcher->match)) {
    return false;
  }
  mongory_value *tree = mongory_matcher_trace_tree(matcher, value);
  if (!tree || tree->type != MONGORY_TYPE_TABLE || !tree->data.t) {
    return false;
  }
  mongory_matcher_print_trace_node(tree, pool, 0);
  mongory_value *status_val = tree->data.t->get(tree->data.t, "status");
  return status_val && status_val->type == MONGORY_TYPE_STRING && status_val->data.s && strcmp(status_val->data.s, "pass") == 0;
}

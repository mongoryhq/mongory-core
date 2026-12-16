/**
 * @file base_matcher.c
 * @brief Implements the base matcher constructor and related utility functions.
 * This is an internal implementation file for the matcher module.
 */
#include "base_matcher.h"
#include "../foundations/string_buffer.h"
#include <errno.h>        // For errno, ERANGE
#include <limits.h>       // For INT_MIN, INT_MAX
#include <mongory-core.h> // General include, for mongory_matcher types
#include <stdbool.h>
#include <stdio.h>  // For printf
#include <stdlib.h> // For strtol
#include <string.h> // For memset
#include "matcher_traversable.h"
#include "../foundations/utils.h"

#if defined(_MSC_VER)
#  define MONGORY_THREAD_LOCAL __declspec(thread)
#else
#  define MONGORY_THREAD_LOCAL __thread
#endif

static MONGORY_THREAD_LOCAL mongory_compile_ctx mongory_tls_compile_ctx = {0};

mongory_compile_ctx mongory_compile_ctx_begin_with_limits(size_t max_depth, size_t max_nodes) {
  mongory_compile_ctx saved = mongory_tls_compile_ctx;
  mongory_tls_compile_ctx.active = true;
  mongory_tls_compile_ctx.depth = 0;
  mongory_tls_compile_ctx.nodes = 0;
  mongory_tls_compile_ctx.max_depth = max_depth;
  mongory_tls_compile_ctx.max_nodes = max_nodes;
  mongory_tls_compile_ctx.field_depth = 0;
  return saved;
}

mongory_compile_ctx mongory_compile_ctx_begin(void) {
  return mongory_compile_ctx_begin_with_limits(mongory_max_depth_get(), mongory_max_nodes_get());
}

size_t mongory_compile_ctx_max_depth(void) {
  if (mongory_tls_compile_ctx.active) {
    return mongory_tls_compile_ctx.max_depth;
  }
  return mongory_max_depth_get();
}

void mongory_compile_ctx_end(mongory_compile_ctx saved) {
  mongory_tls_compile_ctx = saved;
}

bool mongory_compile_ctx_enter_depth(mongory_memory_pool *pool) {
  if (!mongory_tls_compile_ctx.active) {
    return true;
  }
  mongory_tls_compile_ctx.depth++;
  if (mongory_tls_compile_ctx.max_depth > 0 &&
      mongory_tls_compile_ctx.depth > mongory_tls_compile_ctx.max_depth) {
    mongory_tls_compile_ctx.depth--;
    if (pool && pool->error == NULL) {
      pool->error = &MONGORY_DEPTH_LIMIT_ERROR;
    }
    return false;
  }
  return true;
}

void mongory_compile_ctx_leave_depth(void) {
  if (mongory_tls_compile_ctx.active && mongory_tls_compile_ctx.depth > 0) {
    mongory_tls_compile_ctx.depth--;
  }
}

bool mongory_compile_ctx_count_node(mongory_memory_pool *pool) {
  if (!mongory_tls_compile_ctx.active) {
    return true;
  }
  mongory_tls_compile_ctx.nodes++;
  if (mongory_tls_compile_ctx.max_nodes > 0 &&
      mongory_tls_compile_ctx.nodes > mongory_tls_compile_ctx.max_nodes) {
    if (pool && pool->error == NULL) {
      pool->error = &MONGORY_NODE_LIMIT_ERROR;
    }
    return false;
  }
  return true;
}

bool mongory_compile_ctx_in_field(void) {
  return mongory_tls_compile_ctx.field_depth > 0;
}

void mongory_compile_ctx_enter_field(void) {
  mongory_tls_compile_ctx.field_depth++;
}

void mongory_compile_ctx_leave_field(void) {
  if (mongory_tls_compile_ctx.field_depth > 0) {
    mongory_tls_compile_ctx.field_depth--;
  }
}

size_t mongory_compile_ctx_reset_field(void) {
  size_t saved = mongory_tls_compile_ctx.field_depth;
  mongory_tls_compile_ctx.field_depth = 0;
  return saved;
}

void mongory_compile_ctx_restore_field(size_t saved_field_depth) {
  mongory_tls_compile_ctx.field_depth = saved_field_depth;
}

/**
 * @brief Allocates and initializes common fields of a `mongory_matcher`.
 *
 * This function serves as a common initializer for all specific matcher types.
 * It allocates memory for the `mongory_matcher` structure itself from the
 * provided `pool`, sets the `pool` and `condition` members.
 * The `matcher->match` function pointer specific to the matcher type must be
 * set by the caller. `original_match` and `trace` in the context are set to
 * NULL.
 *
 * @param pool The memory pool to use for allocation. Must be non-NULL and
 * valid.
 * @param condition The condition value for this matcher.
 * @return mongory_matcher* Pointer to the newly allocated and partially
 * initialized matcher, or NULL if allocation fails.
 */
void *mongory_matcher_alloc_init(mongory_memory_pool *pool, size_t size, mongory_value *condition, void *extern_ctx,
                                 mongory_matcher_match_func match_fn, mongory_matcher_traverse_func traverse_fn,
                                 const char *name, double priority) {
  if (!mongory_validate_pool(pool)) {
    return NULL;
  }
  if (!mongory_compile_ctx_count_node(pool)) {
    return NULL;
  }
  void *raw = MG_ALLOC(pool, size);
  if (raw == NULL) {
    pool->error = &MONGORY_ALLOC_ERROR;
    return NULL;
  }
  memset(raw, 0, size);

  mongory_matcher *matcher = (mongory_matcher *)raw;
  matcher->pool = pool;
  matcher->condition = condition;
  matcher->match = match_fn;
  matcher->original_match = match_fn;
  matcher->traverse = traverse_fn ? traverse_fn : mongory_matcher_leaf_traverse;
  matcher->extern_ctx = extern_ctx;
  matcher->priority = priority;
  matcher->name = (char *)name;
  return raw;
}

mongory_matcher *mongory_matcher_base_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return (mongory_matcher *)mongory_matcher_alloc_init(
      pool, sizeof(mongory_matcher), condition, extern_ctx, NULL, mongory_matcher_leaf_traverse, NULL, 1.0);
}

static inline bool mongory_matcher_always_true_match(mongory_matcher *matcher, mongory_value *value) {
  (void)matcher;
  (void)value;
  return true;
}

mongory_matcher *mongory_matcher_always_true_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return (mongory_matcher *)mongory_matcher_alloc_init(
      pool, sizeof(mongory_matcher), condition, extern_ctx, mongory_matcher_always_true_match,
      mongory_matcher_leaf_traverse, "Always True", 1.0);
}

static inline bool mongory_matcher_always_false_match(mongory_matcher *matcher, mongory_value *value) {
  (void)matcher;
  (void)value;
  return false;
}

mongory_matcher *mongory_matcher_always_false_new(mongory_memory_pool *pool, mongory_value *condition, void *extern_ctx) {
  return (mongory_matcher *)mongory_matcher_alloc_init(
      pool, sizeof(mongory_matcher), condition, extern_ctx, mongory_matcher_always_false_match,
      mongory_matcher_leaf_traverse, "Always False", 1.0);
}

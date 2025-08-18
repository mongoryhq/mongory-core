/**
 * @file mongory-core.h
 * @brief Umbrella header for Mongory Core.
 *
 * Include this header to get access to the public API for values, arrays,
 * tables, matchers, configuration, and the memory pool. Mongory targets
 * embeddability and FFI bridges: all allocations go through a
 * `mongory_memory_pool`, which can be customized to fit memory-constrained or
 * sandboxed environments.
 *
 * Typical usage:
 * 1) `mongory_init();`
 * 2) `mongory_memory_pool *pool = mongory_memory_pool_new();`
 * 3) Build records and conditions using `mongory_value_*`, `mongory_table_*`,
 *    and helper macros like `MG_TABLE_WRAP` / `MG_ARRAY_WRAP`.
 * 4) Create a matcher: `mongory_matcher_new(pool, condition, extern_ctx_or_NULL);`
 * 5) `mongory_matcher_match(matcher, record);`
 * 6) `pool->free(pool); mongory_cleanup();`
 */
#ifndef MONGORY_CORE_H
#define MONGORY_CORE_H

#include "mongory-core/foundations/array.h"
#include "mongory-core/foundations/config.h"
#include "mongory-core/foundations/error.h"
#include "mongory-core/foundations/memory_pool.h"
#include "mongory-core/foundations/table.h"
#include "mongory-core/foundations/value.h"
#include "mongory-core/matchers/matcher.h"

#endif

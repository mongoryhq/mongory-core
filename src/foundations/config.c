/**
 * @file config.c
 * @brief Implements global configuration and static built-in operator lookup
 * for the Mongory library.
 *
 * This file manages global adapters (regex, value converter, custom matcher),
 * compile limits, allocator hooks, and lock-free lookup for built-in matchers.
 */
#include "mongory-core/foundations/config.h"
#include "../matchers/base_matcher.h"      // For mongory_matcher_build_func
#include "../matchers/compare_matcher.h"   // For specific matcher constructors
#include "../matchers/composite_matcher.h" // For specific matcher constructors
#include "../matchers/existence_matcher.h" // For specific matcher constructors
#include "../matchers/inclusion_matcher.h" // For specific matcher constructors
#include "../matchers/value_matcher.h"   // For specific matcher constructors
#include "../matchers/external_matcher.h"     // For specific matcher constructors
#include "config_private.h"                // For mongory_regex_adapter, mongory_value_converter, etc.
#include "mongory-core/foundations/memory_pool.h"
#include "mongory-core/foundations/value.h"
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
static volatile LONG mongory_config_spinlock = 0;
static inline void mongory_config_lock(void) {
  while (InterlockedExchange(&mongory_config_spinlock, 1) != 0) {
  }
}
static inline void mongory_config_unlock(void) { InterlockedExchange(&mongory_config_spinlock, 0); }
#else
#  include <pthread.h>
static pthread_mutex_t mongory_config_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void mongory_config_lock(void) { pthread_mutex_lock(&mongory_config_mutex); }
static inline void mongory_config_unlock(void) { pthread_mutex_unlock(&mongory_config_mutex); }
#endif

static bool mongory_regex_default_func(mongory_memory_pool *pool, mongory_value *pattern, mongory_value *value);
static char *mongory_regex_default_stringify_func(mongory_memory_pool *pool, mongory_value *pattern);

mongory_global_malloc_func mongory_global_malloc = malloc;
mongory_global_free_func mongory_global_free = free;

// Global adapter for regex operations.
mongory_regex_adapter mongory_internal_regex_adapter = {
  .match_func = mongory_regex_default_func,
  .options_match_func = NULL,
  .stringify_func = mongory_regex_default_stringify_func,
};
// Global converter for handling external data types.
mongory_value_converter mongory_internal_value_converter = {
  .shallow_convert = NULL,
};
// Global adapter for custom matchers.
mongory_matcher_custom_adapter mongory_custom_matcher_adapter = {
  .build = NULL,
  .lookup = NULL,
  .match = NULL,
};

bool mongory_matcher_trace_result_colorful = true;
static size_t mongory_compile_max_depth = MONGORY_DEFAULT_MAX_DEPTH;
static size_t mongory_compile_max_nodes = MONGORY_DEFAULT_MAX_NODES;

typedef struct mongory_builtin_matcher_entry {
  const char *name;
  mongory_matcher_build_func build_func;
} mongory_builtin_matcher_entry;

// Sorted lexicographically by name for lock-free binary search.
static const mongory_builtin_matcher_entry mongory_builtin_matchers[] = {
  {"$and", mongory_matcher_and_new},
  {"$elemMatch", mongory_matcher_elem_match_new},
  {"$eq", mongory_matcher_equal_new},
  {"$every", mongory_matcher_every_new},
  {"$exists", mongory_matcher_exists_new},
  {"$gt", mongory_matcher_greater_than_new},
  {"$gte", mongory_matcher_greater_than_or_equal_new},
  {"$in", mongory_matcher_in_new},
  {"$lt", mongory_matcher_less_than_new},
  {"$lte", mongory_matcher_less_than_or_equal_new},
  {"$ne", mongory_matcher_not_equal_new},
  {"$nin", mongory_matcher_not_in_new},
  {"$nor", mongory_matcher_nor_new},
  {"$not", mongory_matcher_not_new},
  {"$or", mongory_matcher_or_new},
  {"$present", mongory_matcher_present_new},
  {"$regex", mongory_matcher_regex_new},
  {"$size", mongory_matcher_size_new},
};

/**
 * @brief Default regex function that always returns false.
 * Used if no custom regex function is set via mongory_regex_func_set.
 * @param pool Unused.
 * @param pattern Unused.
 * @param value Unused.
 * @return Always false.
 */
static bool mongory_regex_default_func(mongory_memory_pool *pool, mongory_value *pattern, mongory_value *value) {
  (void)pool;    // Mark as unused to prevent compiler warnings.
  (void)pattern; // Mark as unused.
  (void)value;   // Mark as unused.
  return false;  // Default behavior is no match.
}

static char *mongory_regex_default_stringify_func(mongory_memory_pool *pool, mongory_value *pattern) {
  (void)pool;    // Mark as unused to prevent compiler warnings.
  (void)pattern; // Mark as unused.
  return "//";   // Default behavior is no stringification.
}

/**
 * @brief Sets the global regex matching function.
 * Initializes the regex adapter if it's not already.
 * @param func The custom regex function to use.
 */
void mongory_regex_func_set(mongory_regex_func func) {
  mongory_internal_regex_adapter.match_func = func;
}

/**
 * @brief Sets the global regex matching function used with `$options`.
 * @param func The custom regex function to use.
 */
void mongory_regex_options_func_set(mongory_regex_options_func func) {
  mongory_internal_regex_adapter.options_match_func = func;
}

/**
 * @brief Sets the global regex stringify function.
 * Initializes the regex adapter if it's not already.
 * @param func The custom regex stringify function to use.
 */
void mongory_regex_stringify_func_set(mongory_regex_stringify_func func) {
  mongory_internal_regex_adapter.stringify_func = func;
}
/**
 * @brief Retrieves a built-in matcher build function by its name.
 * @param name The name of the matcher to retrieve.
 * @return mongory_matcher_build_func A function pointer to the matcher's
 * constructor, or NULL if not found.
 */
mongory_matcher_build_func mongory_matcher_build_func_get(const char *name) {
  if (!name || name[0] != '$') {
    return NULL;
  }
  size_t lo = 0;
  size_t hi = sizeof(mongory_builtin_matchers) / sizeof(mongory_builtin_matchers[0]);
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int cmp = strcmp(name, mongory_builtin_matchers[mid].name);
    if (cmp == 0) {
      return mongory_builtin_matchers[mid].build_func;
    }
    if (cmp < 0) {
      hi = mid;
    } else {
      lo = mid + 1;
    }
  }
  return NULL;
}

/**
 * @brief Sets the function for shallow conversion of external values.
 * Initializes the value converter if necessary.
 * @param shallow_convert The shallow conversion function.
 */
void mongory_value_converter_shallow_convert_set(mongory_shallow_convert_func shallow_convert) {
  mongory_internal_value_converter.shallow_convert = shallow_convert;
}

void mongory_custom_matcher_match_func_set(bool (*match)(void *external_matcher, mongory_value *value)) {
  mongory_custom_matcher_adapter.match = match;
}

void mongory_custom_matcher_build_func_set(mongory_matcher_custom_context *(*build)(const char *key, mongory_value *condition, void *extern_ctx)) {
  mongory_custom_matcher_adapter.build = build;
}

void mongory_custom_matcher_lookup_func_set(bool (*lookup)(const char *key, void *extern_ctx)) {
  mongory_custom_matcher_adapter.lookup = lookup;
}

void mongory_matcher_trace_result_colorful_set(bool colorful) {
  mongory_matcher_trace_result_colorful = colorful;
}

void mongory_max_depth_set(size_t max_depth) {
  mongory_config_lock();
  mongory_compile_max_depth = max_depth;
  mongory_config_unlock();
}

size_t mongory_max_depth_get(void) {
  mongory_config_lock();
  size_t val = mongory_compile_max_depth;
  mongory_config_unlock();
  return val;
}

void mongory_max_nodes_set(size_t max_nodes) {
  mongory_config_lock();
  mongory_compile_max_nodes = max_nodes;
  mongory_config_unlock();
}

size_t mongory_max_nodes_get(void) {
  mongory_config_lock();
  size_t val = mongory_compile_max_nodes;
  mongory_config_unlock();
  return val;
}

void mongory_global_malloc_set(mongory_global_malloc_func func) {
  mongory_config_lock();
  mongory_global_malloc = func ? func : malloc;
  mongory_config_unlock();
}

void mongory_global_free_set(mongory_global_free_func func) {
  mongory_config_lock();
  mongory_global_free = func ? func : free;
  mongory_config_unlock();
}

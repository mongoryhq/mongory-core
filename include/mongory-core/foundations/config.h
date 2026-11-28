#ifndef MONGORY_FOUNDATIONS_CONFIG_H
#define MONGORY_FOUNDATIONS_CONFIG_H

/**
 * @file config.h
 * @brief Defines global configuration functions and types for the Mongory
 * library.
 *
 * This includes initialization and cleanup routines, as well as functions
 * for setting up custom behaviors like regex matching and value conversion.
 * It also provides a string copying utility that uses the library's memory
 * pool.
 */

#include "mongory-core/foundations/memory_pool.h"
#include "mongory-core/foundations/value.h"
#include <stdbool.h>

/**
 * @brief Function pointer type for custom regex matching.
 *
 * This function is called when a regex match is required.
 *
 * @note Security / ReDoS guidance: `mongory-core` is regex-engine agnostic.
 * When accepting untrusted patterns or inputs, adapters backed by backtracking
 * engines MUST enforce match/backtrack limits (e.g. PCRE2
 * `pcre2_set_match_limit` & `pcre2_set_depth_limit`, Oniguruma
 * `onig_set_retry_limit_in_match`) or use a linear-time engine such as RE2.
 *
 * @param pool The memory pool to use for any allocations during the match.
 * @param pattern The regex pattern (as a mongory_value, typically a string or
 * regex type).
 * @param value The value to match against (as a mongory_value, typically a
 * string).
 * @return bool True if the value matches the pattern, false otherwise.
 */
typedef bool (*mongory_regex_func)(mongory_memory_pool *pool, mongory_value *pattern, mongory_value *value);

/**
 * @brief Function pointer type for regex matching with `$options` flags.
 *
 * Called instead of `mongory_regex_func` when a `$regex` condition has a
 * non-empty sibling `$options`.
 *
 * @param pool The memory pool to use for any allocations during the match.
 * @param pattern The regex pattern (string or regex type).
 * @param options Validated flags, a non-empty combination of 'i' (caseless),
 * 'm' (multiline anchors) and 's' (dot matches newline).
 * @param value The value to match against (typically a string).
 * @return bool True if the value matches the pattern, false otherwise.
 */
typedef bool (*mongory_regex_options_func)(mongory_memory_pool *pool, mongory_value *pattern, const char *options,
                                           mongory_value *value);

/**
 * @brief Function pointer type for stringifying a regex pattern.
 *
 * This function is called when a regex pattern needs to be stringified.
 *
 * @param pool The memory pool to use for any allocations during the
 * stringification.
 * @param pattern The regex pattern (as a mongory_value, typically a string or
 * regex type).
 * @return char* A stringified representation of the regex pattern, or NULL on failure.
 */
typedef char* (*mongory_regex_stringify_func)(mongory_memory_pool *pool, mongory_value *pattern);

/**
 * @brief Function pointer type for shallow conversion of an external value to a
 * mongory_value.
 *
 * "Shallow" implies that if the external value is complex, only a wrapper or
 * pointer might be stored in the mongory_value, without deeply converting its
 * contents.
 *
 * @param pool The memory pool to use for allocating the new mongory_value.
 * @param value A pointer to the external value to convert.
 * @return mongory_value* A new mongory_value, or NULL on failure.
 */
typedef mongory_value *(*mongory_shallow_convert_func)(mongory_memory_pool *pool, void *value);

/**
 * @brief Initializes the Mongory library.
 *
 * Sets up internal structures, including the global memory pool,
 * regex adapter, matcher mapping, and value converter. This function
 * should be called before any other Mongory library functions are used.
 * It also registers the default set of matchers (e.g., $in, $eq).
 */
void mongory_init();

/**
 * @brief Cleans up resources used by the Mongory library.
 *
 * Frees the internal memory pool and resets global pointers. This should
 * be called when the library is no longer needed to prevent memory leaks.
 */
void mongory_cleanup();

/**
 * @brief Sets the custom regex matching function.
 *
 * If not called, a default function that always returns false is used.
 *
 * @param func The custom regex function to use.
 */
void mongory_regex_func_set(mongory_regex_func func);

/**
 * @brief Sets the regex matching function that supports `$options` flags.
 *
 * If not set, compiling a condition with a non-empty `$options` fails.
 *
 * @param func The custom regex function to use.
 */
void mongory_regex_options_func_set(mongory_regex_options_func func);

/**
 * @brief Sets the custom regex stringify function.
 *
 * If not called, a default function that always returns NULL is used.
 *
 * @param func The custom regex stringify function to use.
 */
void mongory_regex_stringify_func_set(mongory_regex_stringify_func func);

/**
 * @brief Sets the custom shallow value conversion function.
 * @param shallow_convert The function to use for shallow conversions.
 */
void mongory_value_converter_shallow_convert_set(mongory_shallow_convert_func shallow_convert);

/**
 * @brief Function pointer type for matching a value against an external matcher.
 * @param external_matcher The external reference to the matcher.
 * @param value The value to match against.
 * @return bool True if the value matches the matcher, false otherwise.
 */
typedef struct mongory_matcher_custom_context {
  char *name; // Name of the custom matcher.
  void *external_matcher; // External reference to the custom matcher.
} mongory_matcher_custom_context;

void mongory_custom_matcher_match_func_set(bool (*match)(void *external_matcher, mongory_value *value));
void mongory_custom_matcher_build_func_set(mongory_matcher_custom_context *(*build)(char *key, mongory_value *condition, void *extern_ctx));
void mongory_custom_matcher_lookup_func_set(bool (*lookup)(char *key, void *extern_ctx));

void mongory_matcher_trace_result_colorful_set(bool colorful);

#define MONGORY_DEFAULT_MAX_DEPTH 64
#define MONGORY_DEFAULT_MAX_NODES 4096

/**
 * @brief Sets the maximum condition nesting depth allowed during matcher compilation.
 * Pass 0 to disable the depth limit. Defaults to MONGORY_DEFAULT_MAX_DEPTH (64).
 */
void mongory_max_depth_set(size_t max_depth);

/**
 * @brief Returns the configured maximum condition nesting depth (0 = unlimited).
 */
size_t mongory_max_depth_get(void);

/**
 * @brief Sets the maximum number of matcher nodes allowed per compiled matcher.
 * Pass 0 to disable the node limit. Defaults to MONGORY_DEFAULT_MAX_NODES (4096).
 */
void mongory_max_nodes_set(size_t max_nodes);

/**
 * @brief Returns the configured maximum matcher node count (0 = unlimited).
 */
size_t mongory_max_nodes_get(void);

/**
 * @brief Function pointer type for global heap allocations outside memory pools
 * (e.g., memory pool internals, chunk buffers, adapter contexts).
 * @param size Number of bytes to allocate.
 * @return Pointer to allocated memory, or NULL on failure.
 */
typedef void *(*mongory_global_malloc_func)(size_t size);

/**
 * @brief Function pointer type for freeing memory allocated via mongory_global_malloc_func.
 * @param ptr Pointer to free (may be NULL).
 */
typedef void (*mongory_global_free_func)(void *ptr);

/**
 * @brief Sets the global allocator used for internal non-pool allocations.
 * Pass NULL to restore the default allocator (`malloc`).
 * Must be configured while no pools allocated with a different allocator are live.
 */
void mongory_global_malloc_set(mongory_global_malloc_func func);

/**
 * @brief Sets the global deallocator paired with `mongory_global_malloc_set`.
 * Pass NULL to restore the default deallocator (`free`).
 */
void mongory_global_free_set(mongory_global_free_func func);

#endif /* MONGORY_FOUNDATIONS_CONFIG_H */

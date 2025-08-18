/**
 * @file array_private.h
 * @brief Internal extensions for `mongory_array` (capacity, storage layout, helpers).
 *
 * This is a private header. It defines the concrete storage used by
 * `mongory_array` and helpers like `resize`, `sort_by`, and `includes`.
 */
#ifndef MONGORY_ARRAY_PRIVATE_H
#define MONGORY_ARRAY_PRIVATE_H
#include "mongory-core/foundations/array.h"
#include "mongory-core/foundations/memory_pool.h"
#include "mongory-core/foundations/value.h"
#include <stdbool.h>

/**
 * @brief Resizes the array to accommodate at least `size` elements.
 * @param self The array to resize.
 * @param size The minimum capacity required.
 * @return bool True if resize was successful, false on memory allocation failure.
 */
bool mongory_array_resize(mongory_array *self, size_t size);

typedef struct mongory_array_private {
  mongory_array base;    /**< Public-facing array interface. */
  mongory_value **items; /**< Pointer to element storage. */
  size_t capacity;       /**< Allocated capacity for `items`. */
} mongory_array_private;

/**
 * @brief Sorts an array by a custom comparison function.
 * @param self The array to sort.
 * @param temp_pool Temporary pool for sorting operations.
 * @param ctx Context passed to the callback.
 * @param callback Function that returns a sort key for each value.
 * @return mongory_array* A new sorted array.
 */
mongory_array *mongory_array_sort_by(mongory_array *self, mongory_memory_pool *temp_pool, void *ctx, size_t(*callback)(mongory_value *value, void *ctx));

/**
 * @brief Checks if the array contains a specific value.
 * @param self The array to search in.
 * @param value The value to search for.
 * @return bool True if the value is found, false otherwise.
 */
bool mongory_array_includes(mongory_array *self, mongory_value *value);

#endif // MONGORY_ARRAY_PRIVATE_H

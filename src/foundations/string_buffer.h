/**
 * @file string_buffer.h
 * @brief Internal growable string buffer used by value/stringify utilities.
 *
 * This header is internal to Mongory foundations. The buffer uses a
 * `mongory_memory_pool` to allocate its storage and is commonly used when
 * rendering values (e.g., `mongory_value` to JSON-like strings).
 */
#include <mongory-core.h>

#ifndef MONGORY_STRING_BUFFER_H
#define MONGORY_STRING_BUFFER_H

/**
 * @struct mongory_string_buffer
 * @brief A simple growable string buffer backed by a memory pool.
 */
typedef struct mongory_string_buffer {
  mongory_memory_pool *pool; /**< Pool used for all buffer allocations. */
  char *buffer;              /**< Current character buffer. */
  size_t size;               /**< Current length (excluding null terminator). */
  size_t capacity;           /**< Allocated capacity in bytes. */
} mongory_string_buffer;

/**
 * @brief Creates a new string buffer using the given pool.
 */
mongory_string_buffer *mongory_string_buffer_new(mongory_memory_pool *pool);

/**
 * @brief Appends a string to the buffer.
 * @param buffer The buffer to append to.
 * @param str The string to append.
 */
void mongory_string_buffer_append(mongory_string_buffer *buffer, const char *str);

/**
 * @brief Appends a formatted string to the buffer.
 * @param buffer The buffer to append to.
 * @param format The format string.
 * @param ... The arguments to the format string.
 */
void mongory_string_buffer_appendf(mongory_string_buffer *buffer, const char *format, ...);

/**
 * @brief Returns a pool-allocated null-terminated C string view of the buffer.
 * The returned pointer remains valid as long as the pool is alive.
 */
char *mongory_string_buffer_cstr(mongory_string_buffer *buffer);

/**
 * @brief Clears the buffer content (does not free capacity).
 */
void mongory_string_buffer_clear(mongory_string_buffer *buffer);

/**
 * @brief Frees the buffer structure. Underlying memory belongs to the pool.
 */
void mongory_string_buffer_free(mongory_string_buffer *buffer);

#endif

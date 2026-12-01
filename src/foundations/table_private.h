#ifndef MONGORY_FOUNDATIONS_TABLE_PRIVATE_H
#define MONGORY_FOUNDATIONS_TABLE_PRIVATE_H

/**
 * @file table_private.h
 * @brief Internal structure definitions for `mongory_table` shared with whitebox tests.
 */

#include <mongory-core/foundations/array.h>
#include <mongory-core/foundations/table.h>
#include <mongory-core/foundations/value.h>

/**
 * @struct mongory_table_node
 * @brief Represents a node in a hash table bucket's linked list.
 * Stores a key-value pair and a pointer to the next node in the chain.
 */
typedef struct mongory_table_node {
  char *key;                       /**< The string key for this entry. */
  mongory_value *value;            /**< The mongory_value associated with the key. */
  struct mongory_table_node *next; /**< Pointer to the next node in the collision chain. */
} mongory_table_node;

/**
 * @struct mongory_table_internal
 * @brief Internal representation of the hash table.
 * Extends the public mongory_table structure with capacity information
 * and the underlying array used for buckets.
 */
typedef struct mongory_table_internal {
  mongory_table base;   /**< Public part of the table structure. */
  size_t capacity;      /**< Current number of buckets in the table. */
  mongory_array *array; /**< Array of mongory_table_node pointers (the buckets). */
} mongory_table_internal;

#endif /* MONGORY_FOUNDATIONS_TABLE_PRIVATE_H */

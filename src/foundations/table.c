/**
 * @file table.c
 * @brief Implements the mongory_table hash table.
 *
 * This file contains the internal logic for a hash table that maps string keys
 * to mongory_value pointers. It uses separate chaining for collision resolution,
 * where each bucket in the hash table is a linked list of nodes. The underlying
 * storage for buckets is a mongory_array. The table automatically rehashes
 * when the load factor exceeds a threshold.
 */
#include "array_private.h" // For mongory_array_private details if needed
#include <mongory-core/foundations/array.h>
#include <mongory-core/foundations/config.h> // For mongory_string_cpy
#include <mongory-core/foundations/table.h>
#include <mongory-core/foundations/value.h>
#include "utils.h"
#include <stdarg.h>
#include <stdint.h>
#include <string.h> // For strcmp, strlen

/**
 * @def MONGORY_TABLE_INIT_SIZE
 * @brief Initial capacity (number of buckets) for a new hash table.
 * Should ideally be a prime number.
 */
#define MONGORY_TABLE_INIT_SIZE 17

/**
 * @def MONGORY_TABLE_LOAD_FACTOR
 * @brief The maximum load factor before the table is rehashed.
 * Load factor = count / capacity.
 */
#define MONGORY_TABLE_LOAD_FACTOR 0.75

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

// ============================================================================
// Static Helper Functions
//
// The following functions are static and provide the core logic for the hash
// table operations. They are not part of the public API.
// ============================================================================

/**
 * @brief Allocates a new mongory_table_node from the table's memory pool.
 * @param self Pointer to the mongory_table (used to access its memory pool).
 * @return mongory_table_node* Pointer to the new node, or NULL on failure.
 */
static inline mongory_table_node *mongory_table_node_new(mongory_table *self) {
  return MG_ALLOC_PTR(self->pool, mongory_table_node);
}

/**
 * @brief Finds the next prime number greater than or equal to n.
 *
 * Using a prime number for the capacity of a hash table helps to distribute
 * keys more uniformly, reducing collisions.
 *
 * @param n The number to start searching from.
 * @return The next prime number.
 */
static inline size_t next_prime(size_t n) {
  if (n <= 2) {
    return 2;
  }
  if (n % 2 == 0) // Ensure n is odd to start.
    n++;

  while (1) {
    bool is_prime = true;
    // Check divisibility up to sqrt(n).
    for (size_t i = 3; i * i <= n; i += 2) {
      if (n % i == 0) {
        is_prime = false;
        break;
      }
    }
    if (is_prime) {
      return n;
    }
    n += 2; // Check next odd number.
  }
}

/**
 * @brief Computes a hash value for a null-terminated string (djb2 algorithm).
 * @param str The string to hash.
 * @return The hash value.
 */
static inline size_t hash_string(const char *str) {
  size_t hash = 5381; // Initial hash value.
  int c;
  while ((c = *str++)) {             // Iterate through characters of the string.
    hash = ((hash << 5) + hash) + c; /* hash * 33 + c */
  }
  return hash;
}

/**
 * @brief Walks a linked list of mongory_table_node, applying a callback to each.
 * @param head The head of the linked list.
 * @param acc Accumulator/context for the callback.
 * @param callback Function to call for each node. Stops if callback returns
 * false.
 * @return true if iteration completed, false if callback stopped it.
 */
static inline mongory_table_node *mongory_table_find_node(mongory_table_node *head, const char *key) {
  for (mongory_table_node *node = head; node != NULL; node = node->next) {
    if (strcmp(node->key, key) == 0) {
      return node;
    }
  }
  return NULL;
}

static inline bool mongory_table_rehash(mongory_table *self) {
  mongory_table_internal *internal = (mongory_table_internal *)self;
  mongory_array_private *old_array_private_view = (mongory_array_private *)internal->array;

  mongory_value **original_items_ptr = old_array_private_view->items;
  size_t original_capacity = internal->capacity;
  if (original_capacity > SIZE_MAX / 2) {
    self->pool->error = &MONGORY_ALLOC_ERROR;
    return false;
  }
  size_t new_capacity = next_prime(original_capacity * 2);

  // Reset the count of the existing array before resizing, as resize
  // might copy elements if count is not zero. We are managing elements manually.
  internal->array->count = 0;

  if (!mongory_array_resize(internal->array, new_capacity) ||
      !internal->array->set(internal->array, new_capacity - 1, NULL)) {
    self->pool->error = &MONGORY_ALLOC_ERROR;
    internal->array->count = original_capacity;
    return false;
  }

  internal->capacity = new_capacity;
  mongory_array *new_buckets = internal->array;
  for (size_t i = 0; i < original_capacity; i++) {
    for (mongory_table_node *node = (mongory_table_node *)original_items_ptr[i]; node != NULL;) {
      mongory_table_node *next = node->next;
      size_t new_index = hash_string(node->key) % internal->capacity;
      node->next = (mongory_table_node *)new_buckets->get(new_buckets, new_index);
      new_buckets->set(new_buckets, new_index, (mongory_value *)node);
      node = next;
    }
  }
  return true;
}

mongory_value *mongory_table_get(mongory_table *self, char *key) {
  if (!self || !key) {
    return NULL;
  }
  mongory_table_internal *internal = (mongory_table_internal *)self;
  size_t index = hash_string(key) % internal->capacity;
  mongory_table_node *bucket_head = (mongory_table_node *)internal->array->get(internal->array, index);
  mongory_table_node *found = mongory_table_find_node(bucket_head, key);
  return found ? found->value : NULL;
}

bool mongory_table_set(mongory_table *self, char *key, mongory_value *value) {
  if (!self || !self->pool || !MONGORY_VALIDATE_PTR(self->pool, key)) {
    return false;
  }
  mongory_table_internal *internal = (mongory_table_internal *)self;
  mongory_array *bucket_array = internal->array;
  size_t index = hash_string(key) % internal->capacity;

  mongory_table_node *bucket_head = (mongory_table_node *)bucket_array->get(bucket_array, index);
  mongory_table_node *existing = mongory_table_find_node(bucket_head, key);
  if (existing != NULL) {
    existing->value = value;
    return true;
  }

  mongory_table_node *new_node = mongory_table_node_new(self);
  if (!new_node) {
    self->pool->error = &MONGORY_ALLOC_ERROR;
    return false;
  }

  char *key_copy = mongory_string_cpy(self->pool, key);
  if (!key_copy) {
    self->pool->error = &MONGORY_ALLOC_ERROR;
    return false;
  }

  new_node->key = key_copy;
  new_node->value = value;
  new_node->next = bucket_head;
  bucket_array->set(bucket_array, index, (mongory_value *)new_node);

  self->count++;
  if (self->count > internal->capacity * MONGORY_TABLE_LOAD_FACTOR) {
    if (!mongory_table_rehash(self)) {
      self->pool->error = &MONGORY_ALLOC_ERROR;
    }
  }
  return true;
}

bool mongory_table_del(mongory_table *self, char *key) {
  if (!self || !key) {
    return false;
  }
  mongory_table_internal *internal = (mongory_table_internal *)self;
  mongory_array *bucket_array = internal->array;
  size_t index = hash_string(key) % internal->capacity;

  mongory_table_node *node = (mongory_table_node *)bucket_array->get(bucket_array, index);
  mongory_table_node *prev = NULL;

  while (node) {
    if (strcmp(node->key, key) == 0) {
      if (prev) {
        prev->next = node->next;
      } else {
        bucket_array->set(bucket_array, index, (mongory_value *)node->next);
      }
      self->count--;
      return true;
    }
    prev = node;
    node = node->next;
  }
  return false;
}

bool mongory_table_each_pair(mongory_table *self, void *acc, mongory_table_each_pair_callback_func callback) {
  if (!self || !callback) {
    return false;
  }
  mongory_table_internal *internal = (mongory_table_internal *)self;
  mongory_array *bucket_array = internal->array;
  for (size_t i = 0; i < internal->capacity; i++) {
    for (mongory_table_node *node = (mongory_table_node *)bucket_array->get(bucket_array, i); node != NULL;) {
      mongory_table_node *next = node->next;
      if (!callback(node->key, node->value, acc)) {
        return false;
      }
      node = next;
    }
  }
  return true;
}

/**
 * @brief Creates and initializes a new mongory_table.
 * Allocates the table structure, its internal array for buckets, and sets up
 * function pointers.
 * @param pool The memory pool to use for all allocations.
 * @return Pointer to the new mongory_table, or NULL on failure.
 */
mongory_table *mongory_table_new(mongory_memory_pool *pool) {
  if (!mongory_validate_pool(pool))
    return NULL; // Must have a valid pool.

  size_t init_capacity = MONGORY_TABLE_INIT_SIZE;
  mongory_array *bucket_array = mongory_array_new_with_capacity(pool, init_capacity);

  // Initialize the bucket array by setting the last element to NULL.
  // The `mongory_array_set` function will automatically fill all intermediate
  // slots with NULL without triggering a resize.
  bool array_init_success = bucket_array && bucket_array->set(bucket_array, init_capacity - 1, NULL);

  if (!array_init_success) {
    // If array initialization fails, we cannot proceed.
    // The memory for `bucket_array` itself (if allocated) will be handled
    // by the memory pool when it's eventually freed.
    pool->error = &MONGORY_ALLOC_ERROR;
    return NULL;
  }
  // After initialization, bucket_array->count will equal init_capacity.
  // This is correct for the array's state, but the table's logical count is 0.
  // We leave array->count as is, since the table's `each` function iterates
  // over the array's full capacity.
  bucket_array->count = init_capacity;

  mongory_table_internal *internal = MG_ALLOC_PTR(pool, mongory_table_internal);
  if (!internal) {
    pool->error = &MONGORY_ALLOC_ERROR;
    return NULL;
  }

  // Initialize public part (base)
  internal->base.pool = pool;
  internal->base.count = 0; // Table is initially empty.
  internal->base.each = mongory_table_each_pair;
  internal->base.get = mongory_table_get;
  internal->base.set = mongory_table_set;
  internal->base.del = mongory_table_del;

  // Initialize private part
  internal->array = bucket_array;
  internal->capacity = init_capacity;

  return &internal->base; // Return pointer to the public structure.
}

mongory_table *mongory_table_nested_wrap(mongory_memory_pool *pool, int argc, ...) {
  mongory_table *table = mongory_table_new(pool);
  if (!table) {
    return NULL;
  }
  va_list args;
  va_start(args, argc);
  for (int i = 0; i < argc; i++) {
    char *key = va_arg(args, char *);
    mongory_value *value = va_arg(args, mongory_value *);
    if (pool->error == NULL && MONGORY_VALIDATE_PTR(pool, key) && MONGORY_VALIDATE_PTR(pool, value)) {
      mongory_table_set(table, key, value);
    }
  }
  va_end(args);
  if (pool->error != NULL) {
    return NULL;
  }
  return table;
}

static inline bool mongory_table_merge_cb(char *key, mongory_value *value, void *acc) {
  mongory_table *table = (mongory_table *)acc;
  return table->set(table, key, value);
}

mongory_table *mongory_table_merge(mongory_table *table, mongory_table *other) {
  mongory_memory_pool *pool = (table && table->pool) ? table->pool : (other ? other->pool : NULL);
  if (!MONGORY_VALIDATE_PTR(pool, table) || !MONGORY_VALIDATE_PTR(pool, other) ||
      !MONGORY_VALIDATE_PTR(pool, other->each) || !MONGORY_VALIDATE_PTR(pool, table->set)) {
    return NULL;
  }
  if (!other->each(other, table, mongory_table_merge_cb) || pool->error != NULL) {
    return NULL;
  }
  return table;
}
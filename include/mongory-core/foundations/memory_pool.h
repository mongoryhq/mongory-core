#ifndef MONGORY_MEMORY_POOL
#define MONGORY_MEMORY_POOL

/**
 * @file memory_pool.h
 * @brief Defines the `mongory_memory_pool` structure and its operations.
 *
 * A memory pool centralizes all allocations within Mongory. You can supply your
 * own pool implementation (by filling a `mongory_memory_pool` with custom
 * function pointers and an opaque `ctx`) to precisely control memory behavior
 * in language bridges (FFI) or memory‑constrained/embedded environments. The
 * default pool provided by `mongory_memory_pool_new()` uses chunked allocations
 * and frees everything at once on `pool->free(pool)`.
 */

#include "mongory-core/foundations/error.h"
#include <stdbool.h>
#include <stdlib.h> // For size_t

// Forward declaration of the memory pool structure.
typedef struct mongory_memory_pool mongory_memory_pool;

/**
 * @def MG_ALLOC
 * Allocate a raw byte block from a pool.
 * @param p `mongory_memory_pool*`
 * @param n Size in bytes
 */
#define MG_ALLOC(p, n) (p->alloc(p, n))
/**
 * @def MG_ALLOC_PTR
 * Allocate a typed object from a pool and return `type*`.
 */
#define MG_ALLOC_PTR(p, t) ((t*)MG_ALLOC(p, sizeof(t)))
/**
 * @def MG_ALLOC_OBJ
 * Allocate space for an object and return it cast to the object type.
 */
#define MG_ALLOC_OBJ(p, t) ((t)MG_ALLOC(p, sizeof(t)))
/**
 * @def MG_ALLOC_ARY
 * Allocate an array of `n` elements of type `t`.
 */
#define MG_ALLOC_ARY(p, t, n) ((t*)MG_ALLOC(p, sizeof(t) * (n)))
/**
 * @struct mongory_memory_pool
 * @brief Represents a memory pool for managing memory allocations.
 *
 * The pool uses a context (`ctx`) to store its internal state, which typically
 * includes a list of allocated memory chunks.
 * It provides function pointers for allocation, tracing (optional), and freeing
 * the entire pool. An error field can store information about the last error
 * encountered during pool operations.
 */
struct mongory_memory_pool {
  /**
   * @brief Allocates a block of memory from the pool.
   * @param pool The memory pool.
   * @param size The number of bytes to allocate.
   * @return void* Pointer to the allocated memory block, or NULL on failure.
   * Alignment is implementation-defined (the default pool uses 8-byte align).
   */
  void *(*alloc)(mongory_memory_pool *pool, size_t size);

  /**
   * @brief Traces an externally allocated memory block and associates it with
   * the pool.
   *
   * Useful when memory comes from outside (e.g., an external library) but you
   * want the pool to manage its lifetime. In the default implementation, traced
   * memory is freed when `pool->free(pool)` is called.
   *
   * @param pool The memory pool.
   * @param ptr Pointer to the externally allocated memory.
   * @param size Size of the externally allocated memory.
   */
  void (*trace)(mongory_memory_pool *pool, void *ptr, size_t size);

  /**
   * @brief Resets the memory pool to its initial state.
   * @param pool The memory pool.
   *
   * The default pool keeps its chunks and marks them as unused, so future
   * allocations can reuse the same memory. Traced external allocations are not
   * affected by reset and are released only by `free`.
   */
  void (*reset)(mongory_memory_pool *pool);

  /**
   * @brief Frees the entire memory pool, releasing all allocations tied to it.
   *
   * This includes memory obtained via `alloc` and any blocks registered via
   * `trace` (per the default implementation). After this call, the pool pointer
   * must not be used.
   * @param self The pool to destroy.
   */
  void (*free)(mongory_memory_pool *self);

  void *ctx;            /**< Pointer to the internal context/state of the memory
                           pool. This is managed by the pool implementation. */
  mongory_error *error; /**< Pointer to a mongory_error structure. If an
                           operation fails (e.g., allocation), this may be set
                           to describe the error. The memory for this error
                           struct itself is typically allocated from the pool or
                           is a static error object. */
};

/**
 * @brief Creates a new mongory_memory_pool instance.
 *
 * Initializes the pool structure and its internal context, preparing it for
 * allocations.
 *
 * @return mongory_memory_pool* A pointer to the newly created memory pool, or
 * NULL if creation fails (e.g., initial memory allocation for the pool's
 * context failed).
 */
mongory_memory_pool *mongory_memory_pool_new();

/**
 * @note Thread-safety: the default pool is not thread-safe. Prefer one pool per
 * thread/task, or provide a custom synchronized pool for concurrent use.
 */

#endif /* MONGORY_MEMORY_POOL */

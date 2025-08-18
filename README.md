# Mongory Core

`mongory-core` is a lightweight C library for querying C data structures using a query syntax inspired by MongoDB. It is designed to be extensible, allowing you to integrate it with your own custom data types and matching logic, and to plug in your own memory pool implementation for strict memory control.

## ✨ Features

- **MongoDB-like Queries**: Use familiar operators like `$eq`, `$gt`, `$lt`, `$in`, `$and`, `$or`, etc., to build complex queries.
- **Memory Pool (Embeddable/Bridge-friendly)**: All allocations go through a `mongory_memory_pool`. You can provide your own pool to precisely control memory in language bridges (FFI) or memory-constrained embedded scenarios.
- **Generic Data Types**: Data is represented using a generic `mongory_value` type, which can encapsulate integers, doubles, strings, arrays, and tables (hash maps).
- **Extensible**: Provides interfaces to define your own custom value converters and regex engines, allowing `mongory-core` to work seamlessly with your existing data structures.
- **Well-Documented**: The public API is thoroughly documented with Doxygen-style comments in the header files.

## 🚀 Quick Start

Here is a simple example of how to use `mongory-core` to match a document against a query.

First, let's define a C data structure we want to query. Imagine we have a "document" representing a user:

```c
// Document to be queried
// {
//   "name": "Jules",
//   "language": "C",
//   "year": 2024
// }
```

And we want to see if it matches the following query:

```json
// Query
// {
//   "language": "C",
//   "year": { "$gt": 2020 }
// }
```

Here's the C code to perform this match using `mongory-core`:

```c
#include <stdio.h>
#include <mongory-core.h>

int main() {
    // 1. Initialize the Mongory library
    mongory_init();

    // 2. Create a memory pool for all allocations
    mongory_memory_pool *pool = mongory_memory_pool_new();

    // 3. Create the document to be queried as a mongory_table
    mongory_value *doc = MG_TABLE_WRAP(pool, 3,
        "name", mongory_value_wrap_s(pool, "Jules"),
        "language", mongory_value_wrap_s(pool, "C"),
        "year", mongory_value_wrap_i(pool, 2024)
    );

    // 4. Create the query condition
    // { "language": "C", "year": { "$gt": 2020 } }
    mongory_value *query = MG_TABLE_WRAP(pool, 2,
        "language", mongory_value_wrap_s(pool, "C"),
        "year", MG_TABLE_WRAP(pool, 1,
            "$gt", mongory_value_wrap_i(pool, 2020)
        )
    );

    // 5. Create a matcher with the query condition (extern_ctx = NULL by default)
    mongory_matcher *matcher = mongory_matcher_new(pool, query, NULL);

    // 6. Perform the match
    bool is_match = mongory_matcher_match(matcher, doc);

    // 7. Print the result
    if (is_match) {
        printf("The document matches the query!\\n");
    } else {
        printf("The document does not match the query.\\n");
    }

    // 8. Clean up
    pool->free(pool);
    mongory_cleanup();

    return 0;
}
```
*(Note: For a runnable version of this example, see `benchmarks/basic_test.c`)*

## 🛠️ Building and Testing

This project uses `CMake` for cross-platform building and testing, with a convenient build script for easy usage.

### Dependencies
- `CMake` 3.12 or higher
- `gcc` or any C99-compatible compiler
- `cJSON` library (used by the core and tests)

#### Installation by Platform

**macOS (Homebrew):**
```bash
brew install cmake cjson
```

**Ubuntu/Debian:**
```bash
sudo apt update
sudo apt install cmake libcjson-dev build-essential
```

**CentOS/RHEL/Fedora:**
```bash
# CentOS/RHEL
sudo yum install cmake cjson-devel gcc
# Fedora
sudo dnf install cmake cjson-devel gcc
```

### Quick Build (Recommended)

Use the provided build script for the easiest experience:

```bash
# Basic build
./build.sh

# Setup Unity test framework and run tests
./build.sh --setup-unity --test

# Debug build with tests
./build.sh --debug --test

# Clean rebuild with benchmarks
./build.sh --clean --benchmark

# See all options
./build.sh --help
```

### Manual CMake Build

```bash
# 1. Setup Unity test framework (first time only)
./build.sh --setup-unity

# 2. Create build directory
mkdir build && cd build

# 3. Configure project
cmake ..

# 4. Build
cmake --build .

# 5. Run tests
ctest

# 6. Install (optional)
sudo cmake --install .
```

### Build Options

```bash
# Release build (optimized)
cmake -DCMAKE_BUILD_TYPE=Release ..

# Debug build (with debug symbols)
cmake -DCMAKE_BUILD_TYPE=Debug ..

# Disable tests or benchmarks
cmake -DBUILD_TESTS=OFF -DBUILD_BENCHMARKS=OFF ..
```

### Code Formatting
The project uses `clang-format` for code formatting:
```bash
cmake --build build --target format
# or
./build.sh && cmake --build build --target format
```

### Legacy Makefile
The original Makefile is still available but deprecated. For cross-platform compatibility, please use the CMake build system.

> 📝 **Migration Note**: This project was migrated from Makefile to CMake for better cross-platform support. See `CMAKE_USAGE.md` for detailed CMake usage instructions.

## 📚 API Documentation

The public API is documented in the header files in the `include/` directory. The comments are compatible with Doxygen. You can generate HTML documentation if you have Doxygen installed.

### Generate Doxygen Docs

```bash
brew install doxygen # or apt-get install doxygen graphviz
doxygen Doxyfile
open docs/html/index.html # on macOS
```

## 🔧 Custom Memory Pool (for bridges/embedded)

You may supply a custom pool to control allocations (pre-allocated arenas, region allocators, accounting, etc.). Implement the function pointers and `ctx` inside `mongory_memory_pool`, then pass it across the API.

```c
// Example outline (simplified)
typedef struct { /* your arena/buffer/handles */ } MyCtx;

static void *my_alloc(mongory_memory_pool *pool, size_t size) {
  MyCtx *ctx = (MyCtx*)pool->ctx;
  /* allocate from ctx */
}

static void my_trace(mongory_memory_pool *pool, void *ptr, size_t size) {
  /* optionally track external memory for later release */
}

static void my_reset(mongory_memory_pool *pool) { /* reset arena */ }
static void my_free(mongory_memory_pool *pool)  { /* destroy arena + pool */ }

mongory_memory_pool *my_pool_new() {
  mongory_memory_pool *pool = calloc(1, sizeof(*pool));
  pool->ctx = calloc(1, sizeof(MyCtx));
  pool->alloc = my_alloc;
  pool->trace = my_trace;
  pool->reset = my_reset;
  pool->free  = my_free;
  return pool;
}
```

Notes:
- Stringification APIs like `value->to_str(value, pool)` return pool-allocated strings; keep the pool alive while you use them.
- The default pool provided by `mongory_memory_pool_new()` is not thread-safe; use one pool per thread or provide a synchronized implementation.

## 🌉 Language Bridges (FFI) Quick Notes

- **String ownership**: Functions that produce strings via a pool (e.g., `to_str`) return pool-owned memory; do not free from the foreign language; keep the pool alive.
- **Error handling**: Many constructors return NULL on failure; consider wrapping with status/error codes at the bridge layer.
- **Custom matchers**: You can expose your runtime’s operators by setting callbacks via `mongory_custom_matcher_*_set` and using `extern_ctx` in `mongory_matcher_new`.
- **Per-call pools**: For batch operations, prefer a short-lived pool per request for simple bulk-free semantics.

### Minimal FFI shapes

```c
// C ABI surface suggested for FFI
typedef void* MGPool;
typedef void* MGValue;
typedef void* MGMatcher;

MGPool mg_pool_new();
void mg_pool_free(MGPool);
MGValue mg_value_string(MGPool, const char*);
MGMatcher mg_matcher_new(MGPool, MGValue condition, void* extern_ctx);
bool mg_match(MGMatcher, MGValue record);
```

實作層可直接呼叫 Mongory 的 API。各語言 FFI 僅需遵守「pool 擁有配置、字串不可手動 free」原則。

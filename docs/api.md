# mongory-core C99 API Guide

This guide summarizes the public C99 API of `mongory-core`: arena memory pools, value wrappers, per-compile matcher options, raw JSON matching (`mongory-core::json`), adapter hooks, unified `explain_tree` / `trace_tree` schemas, and thread safety.

Full Doxygen reference is generated from `include/mongory-core/`.

## Arena Memory Pool Lifecycle

All values, tables, arrays, and compiled matchers allocate from a `mongory_memory_pool`:

```c
#include <mongory-core.h>

mongory_memory_pool *pool = mongory_memory_pool_new();
mongory_memory_pool_set_limits(pool, 1024 * 1024, 16 * 1024 * 1024); // optional caps

// ... allocate values & matchers ...

pool->reset(pool); // reclaims chunks for reuse and clears pool->error = NULL
pool->free(pool);  // releases all memory
```

- Always check `pool->error` (type `mongory_error *`, with `pool->error->type` and `pool->error->message`) when a factory function returns `NULL`.
- For batch matching, keep one long-lived pool for the compiled `mongory_matcher` and a separate per-thread scratch pool reset between records.

## Compiling with Per-Compile Options

Use `mongory_matcher_options` and `mongory_matcher_new_with_options` to bound untrusted conditions per compile without touching process-global limits:

```c
mongory_matcher_options opts = mongory_matcher_options_default();
opts.max_depth = 32;  // default: MONGORY_DEFAULT_MAX_DEPTH (64), 0 = unlimited
opts.max_nodes = 512; // default: MONGORY_DEFAULT_MAX_NODES (4096), 0 = unlimited

mongory_matcher *matcher = mongory_matcher_new_with_options(pool, query, extern_ctx, &opts);
if (!matcher) {
    // inspect pool->error->type (e.g. MONGORY_ERROR_LIMIT_EXCEEDED) and pool->error->message
}
```

Passing `NULL` as `options` (or calling `mongory_matcher_new(pool, query, extern_ctx)`) inherits the process-wide defaults configured via `mongory_max_depth_set` / `mongory_max_nodes_set`.

## Raw JSON Adapter (`mongory-core::json`)

Build and install with `-DMONGORY_WITH_JSON=ON`, then link `mongory-core::json` in CMake:

```cmake
find_package(mongory-core 0.5 REQUIRED)
target_link_libraries(my_app PRIVATE mongory-core::json)
```

```c
#include <string.h>
#include <mongory-core.h>
#include <mongory-core/adapters/json.h>

mongory_memory_pool *pool = mongory_memory_pool_new();
const char *cond_json = "{\"age\": {\"$gte\": 18}, \"tags\": \"c\"}";
mongory_matcher *m = mongory_matcher_new_from_json(pool, cond_json, strlen(cond_json), NULL);

// High-throughput batch matching (one ctx per thread, reuses scratch arena):
mongory_json_match_ctx *ctx = mongory_json_match_ctx_new();
const char *rec = "{\"age\": 30, \"tags\": [\"c\", \"go\"]}";
bool ok = mongory_matcher_match_json_with_ctx(m, ctx, rec, strlen(rec));

// Or one-shot without creating a ctx:
bool ok2 = mongory_matcher_match_json(m, rec, strlen(rec));

mongory_json_match_ctx_free(ctx);
pool->free(pool);
```

## Regex & Custom Matcher Adapters

`mongory-core` stays regex-engine agnostic and host-language neutral via global adapter hooks in `<mongory-core/foundations/config.h>`:

- **Regex hooks**:
  - `mongory_regex_func_set(fn)` — matches `$regex` without `$options`
  - `mongory_regex_options_func_set(fn)` — matches `$regex` with validated `$options` (`i`, `m`, `s`)
  - `mongory_regex_stringify_func_set(fn)` — formats `MONGORY_TYPE_REGEX` values for `explain_tree` / `trace_tree` labels
- **Custom matcher hooks**:
  - `mongory_custom_matcher_lookup_func_set(fn)` — returns `true` if a `$` key is handled externally
  - `mongory_custom_matcher_build_func_set(fn)` — compiles `(key, condition, extern_ctx)` into a `mongory_matcher_custom_context`
  - `mongory_custom_matcher_match_func_set(fn)` — evaluates the custom matcher against a `mongory_value *`

## Unified Explain & Trace Trees

`mongory_matcher_explain_tree(matcher, temp_pool)` and `mongory_matcher_trace_tree(matcher, value)` return a `mongory_value *` wrapping a `mongory_table` conforming to the [`mongory-spec` schema](https://github.com/mongoryhq/mongory-spec/blob/main/docs/explain-trace-schema.md) in `snake_case`:

| Key | Type | Present On |
|---|---|---|
| `"kind"` | `string` | Explain & Trace (`"and"`, `"or"`, `"nor"`, `"not"`, `"field"`, `"elem_match"`, `"every"`, `"array_record"`, `"operator"`, `"custom"`, `"literal"`) |
| `"label"` | `string` | Explain & Trace (e.g. `"Field(\"age\")"`, `"$gte(18)"`) |
| `"priority"` | `double` | Explain & Trace |
| `"order"` | `int` | Optional sibling evaluation index |
| `"operator"` | `string` | Operator / custom nodes (e.g. `"$gte"`, `"$customOp"`) |
| `"field"` | `string` | `"field"` nodes |
| `"children"` | `array` | Explain & Trace |
| `"status"` | `string` | Trace only (`"pass"`, `"fail"`, `"skip"`) |
| `"exists"` | `bool` | Trace only (optional) |
| `"value"` | `mongory_value` | Trace only (optional) |
| `"value_text"` | `string` | Trace only (optional) |
| `"detail"` | `string` | Trace only (optional) |

Stdout convenience helpers: `mongory_matcher_explain(matcher, temp_pool)` and `mongory_matcher_trace(matcher, value)`.

## Thread Safety

- **Compilation**: `mongory_matcher_new_with_options` uses a thread-local compile context and is safe to invoke concurrently across threads using separate `mongory_memory_pool` instances.
- **Matching**: `mongory_matcher_match` and `mongory_matcher_match_json_with_ctx` are safe to call concurrently on a shared `mongory_matcher *` provided each thread uses its own scratch pool / `mongory_json_match_ctx`.
- **Tracing**: `mongory_matcher_trace_tree` and `mongory_matcher_trace` temporarily instrument the matcher in place; synchronize externally if sharing a matcher across threads.

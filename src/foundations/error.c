#ifndef MONGORY_ERROR_C
#define MONGORY_ERROR_C
/**
 * @file error.c
 * @brief Implements error type to string conversion for the Mongory library.
 */
#include <mongory-core/foundations/error.h>
#include "utils.h"
#include "string_buffer.h"

/**
 * @brief Converts a mongory_error_type enum to its human-readable string
 * representation.
 *
 * This function uses the MONGORY_ERROR_TYPE_MACRO to generate a switch
 * statement that maps each error enum to its corresponding string.
 *
 * @param type The mongory_error_type enum value to convert.
 * @return const char* A string literal representing the error type. If the
 * type is not recognized, it returns "Unknown Error Type".
 */
const char *mongory_error_type_to_string(enum mongory_error_type type) {
  switch (type) {
// Use the X-Macro to generate case statements for each error type.
#define DEFINE_ERROR_STRING(name, num, str)                                                                            \
  case name:                                                                                                           \
    return str;
    MONGORY_ERROR_TYPE_MACRO(DEFINE_ERROR_STRING)
#undef DEFINE_ERROR_STRING // Undefine the macro after use.
  default:
    // Fallback for any undefined or unknown error types.
    return "Unknown Error Type";
  }
}

mongory_error MONGORY_ALLOC_ERROR = {
  .type = MONGORY_ERROR_MEMORY,
  .message = "[Mongory Core] Memory Allocation Failed",
};

mongory_error *mongory_error_new(mongory_memory_pool *pool, mongory_error_type type, char *message) {
  mongory_error *error = MG_ALLOC_PTR(pool, mongory_error);
  if (error == NULL) {
    return NULL;
  }
  error->type = type;
  error->pool = pool;
  error->message = message;
  error->trace_stack = mongory_array_new(pool);
  return error;
}

char *mongory_error_to_string(mongory_error *error, mongory_memory_pool *pool) {
  if (error == NULL) {
    return "";
  }
  if (error->type == MONGORY_ERROR_MEMORY) {
    return error->message;
  }
  mongory_array *trace_stack = error->trace_stack;
  mongory_string_buffer *buffer = mongory_string_buffer_new(pool);
  mongory_string_buffer_appendf(buffer, "[Mongory Core: %s]\n", mongory_error_type_to_string(error->type));
  mongory_string_buffer_appendf(buffer, "Message: %s\n", error->message);
  if (trace_stack != NULL) {
    mongory_string_buffer_append(buffer, "Trace Stack:\n");
    mongory_string_buffer_append(buffer, "============\n");
    for (size_t i = 0; i < trace_stack->count; i++) {
      mongory_string_buffer_appendf(buffer, "  at %s\n", (char *)trace_stack->get(trace_stack, i));
    }
  }
  return mongory_string_buffer_cstr(buffer);
}

static inline bool mongory_error_could_push_trace(mongory_error *error) {
  return error != NULL && error->trace_stack != NULL && error->type != MONGORY_ERROR_MEMORY;
}

bool mongory_error_push_trace(mongory_error *error, char *trace) {
  if (!mongory_error_could_push_trace(error)) {
    return false;
  }
  mongory_array *stack = error->trace_stack;
  return stack->push(stack, (mongory_value *)trace);
}
#endif

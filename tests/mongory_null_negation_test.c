#include "mongory-core.h"
#include "test_helper.h"
#include "unity.h"
#include <string.h>

static mongory_memory_pool *pool;

void setUp(void) {
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);
  mongory_max_nodes_set(MONGORY_DEFAULT_MAX_NODES);
  pool = mongory_memory_pool_new();
  TEST_ASSERT_NOT_NULL(pool);
}

void tearDown(void) {
  if (pool != NULL) {
    pool->free(pool);
    pool = NULL;
  }
  mongory_max_depth_set(MONGORY_DEFAULT_MAX_DEPTH);
  mongory_max_nodes_set(MONGORY_DEFAULT_MAX_NODES);
}

static mongory_matcher *compile(const char *json) {
  mongory_value *cond = json_string_to_mongory_value(pool, json);
  TEST_ASSERT_NOT_NULL(cond);
  mongory_matcher *m = mongory_matcher_new(pool, cond, NULL);
  TEST_ASSERT_NOT_NULL_MESSAGE(m, json);
  TEST_ASSERT_NULL(pool->error);
  return m;
}

// Checks match and that trace agrees with match.
static void expect(mongory_matcher *m, const char *record_json, bool expected) {
  mongory_value *record = json_string_to_mongory_value(pool, record_json);
  TEST_ASSERT_EQUAL_MESSAGE(expected, mongory_matcher_match(m, record), record_json);
  mongory_value *trace = mongory_matcher_trace_tree(m, record);
  TEST_ASSERT_NOT_NULL(trace);
  mongory_value *status = trace->data.t->get(trace->data.t, "status");
  TEST_ASSERT_NOT_NULL(status);
  TEST_ASSERT_EQUAL_STRING_MESSAGE(expected ? "pass" : "fail", status->data.s, record_json);
}

static const char *node_kind(mongory_value *node) {
  mongory_value *kind = node->data.t->get(node->data.t, "kind");
  return kind ? kind->data.s : NULL;
}

static const char *node_op(mongory_value *node) {
  mongory_value *op = node->data.t->get(node->data.t, "operator");
  return op ? op->data.s : NULL;
}

static mongory_value *node_child(mongory_value *node, size_t i) {
  mongory_value *children = node->data.t->get(node->data.t, "children");
  TEST_ASSERT_NOT_NULL(children);
  TEST_ASSERT_TRUE(i < children->data.a->count);
  return children->data.a->get(children->data.a, i);
}

void test_null_condition_matches_missing(void) {
  const char *conds[] = {"{\"a\":null}", "{\"a\":{\"$eq\":null}}", "{\"a\":{\"$in\":[null]}}"};
  for (size_t i = 0; i < sizeof(conds) / sizeof(conds[0]); i++) {
    mongory_matcher *m = compile(conds[i]);
    expect(m, "{}", true);
    expect(m, "{\"a\":null}", true);
    expect(m, "{\"a\":[1,null]}", true);
    expect(m, "{\"a\":1}", false);
    expect(m, "{\"a\":[]}", false);
  }
}

void test_in_hash_set_with_null_matches_missing(void) {
  mongory_matcher *m = compile("{\"a\":{\"$in\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,null]}}");
  expect(m, "{}", true);
  expect(m, "{\"a\":16}", true);
  expect(m, "{\"a\":17}", false);

  mongory_matcher *no_null = compile("{\"a\":{\"$in\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16]}}");
  expect(no_null, "{}", false);
}

void test_negations_exclude_null_and_missing(void) {
  const char *conds[] = {"{\"a\":{\"$ne\":null}}", "{\"a\":{\"$nin\":[null]}}"};
  for (size_t i = 0; i < sizeof(conds) / sizeof(conds[0]); i++) {
    mongory_matcher *m = compile(conds[i]);
    expect(m, "{}", false);
    expect(m, "{\"a\":null}", false);
    expect(m, "{\"a\":[1,null]}", false);
    expect(m, "{\"a\":1}", true);
    expect(m, "{\"a\":[]}", true);
    expect(m, "null", false);
  }
}

void test_nested_null_negations_apply_to_whole_path(void) {
  const char *conds[] = {
      "{\"a.b\":{\"$ne\":null}}",
      "{\"a.b\":{\"$nin\":[7,null]}}",
      "{\"a\":{\"b\":{\"$ne\":null}}}",
      "{\"a\":{\"b\":{\"$nin\":[null]}}}",
  };
  for (size_t i = 0; i < sizeof(conds) / sizeof(conds[0]); i++) {
    mongory_matcher *m = compile(conds[i]);
    expect(m, "{}", false);
    expect(m, "{\"a\":1}", false);
    expect(m, "{\"a\":{}}", false);
    expect(m, "{\"a\":[]}", true);
    expect(m, "{\"a\":{\"b\":5}}", true);
    expect(m, "{\"a\":{\"b\":[5,null]}}", false);
    expect(m, "{\"a\":[{\"b\":5},{}]}", false);
    expect(m, "{\"a\":[{\"b\":5}]}", true);
  }
}

void test_non_null_negations_are_not_lifted(void) {
  const char *conds[] = {
      "{\"a\":{\"$ne\":5}}",
      "{\"a\":{\"$nin\":[5]}}",
      "{\"a\":{\"$not\":{\"$ne\":null}}}",
      "{\"a\":{\"$exists\":false}}",
  };
  for (size_t i = 0; i < sizeof(conds) / sizeof(conds[0]); i++) {
    mongory_matcher *m = compile(conds[i]);
    mongory_value *tree = mongory_matcher_explain_tree(m, pool);
    TEST_ASSERT_NOT_NULL(tree);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("field", node_kind(tree), conds[i]);
  }
  mongory_matcher *ne = compile("{\"a\":{\"$ne\":5}}");
  expect(ne, "{}", true);
  expect(ne, "{\"a\":5}", false);
}

void test_unlifted_ne_null_fails_on_missing(void) {
  mongory_matcher *m = compile("{\"a\":{\"$not\":{\"$ne\":null}}}");
  expect(m, "{}", true);
  expect(m, "{\"a\":null}", true);
  expect(m, "{\"a\":1}", false);

  mongory_matcher *or = compile("{\"a\":{\"$or\":[{\"$ne\":null}]}}");
  expect(or, "{}", false);
  expect(or, "{\"a\":1}", true);
}

void test_index_key_propagates_missing_to_sub_fields(void) {
  mongory_matcher *ne = compile("{\"a.0.b\":{\"$ne\":5}}");
  expect(ne, "{\"a\":[]}", true);
  expect(ne, "{\"a\":[{\"b\":5}]}", false);

  mongory_matcher *null_m = compile("{\"a.0.b\":null}");
  expect(null_m, "{\"a\":[]}", true);
  expect(null_m, "{\"a\":[1]}", true);
  expect(null_m, "{\"a\":[{\"b\":1}]}", false);

  mongory_matcher *ne_null = compile("{\"a.0.b\":{\"$ne\":null}}");
  expect(ne_null, "{\"a\":[]}", false);
  expect(ne_null, "{\"a\":[{\"b\":1}]}", true);
}

void test_nested_present_false_under_missing_parent(void) {
  mongory_matcher *m = compile("{\"profile\":{\"address\":{\"$present\":false}}}");
  expect(m, "{}", true);
  expect(m, "{\"profile\":1}", true);
  expect(m, "{\"profile\":{\"address\":{\"k\":1}}}", false);
  expect(m, "null", false);
}

void test_positive_and_negative_parts_combine(void) {
  mongory_matcher *m = compile("{\"a.b\":{\"$ne\":null,\"$gt\":1}}");
  expect(m, "{\"a\":[{\"b\":2},{}]}", false);
  expect(m, "{\"a\":[{\"b\":2},{\"b\":3}]}", true);
  expect(m, "{\"a\":[{\"b\":1}]}", false);

  mongory_matcher *sub = compile("{\"a\":{\"b\":{\"$ne\":null},\"c\":1}}");
  expect(sub, "{\"a\":{\"c\":1}}", false);
  expect(sub, "{\"a\":{\"c\":1,\"b\":5}}", true);
  expect(sub, "{\"a\":[{\"c\":1},{\"b\":5}]}", false);
  expect(sub, "{\"a\":[{\"c\":1,\"b\":5}]}", true);
}

void test_null_negation_inside_elem_match(void) {
  mongory_matcher *m = compile("{\"arr\":{\"$elemMatch\":{\"b\":{\"$ne\":null}}}}");
  expect(m, "{\"arr\":[1]}", false);
  expect(m, "{\"arr\":[{}]}", false);
  expect(m, "{\"arr\":[{\"b\":5}]}", true);
  expect(m, "{\"arr\":[{},{\"b\":6}]}", true);
}

void test_null_negation_under_field_operator(void) {
  mongory_matcher *m = compile("{\"x\":{\"$and\":[{\"b\":{\"$ne\":null}}]}}");
  expect(m, "{\"x\":1}", false);
  expect(m, "{\"x\":{}}", false);
  expect(m, "{\"x\":{\"b\":5}}", true);
}

void test_null_negation_on_non_object_root(void) {
  mongory_matcher *m = compile("{\"a\":{\"$ne\":null}}");
  expect(m, "null", false);
  expect(m, "1", false);
  expect(m, "{}", false);
  expect(m, "{\"a\":5}", true);
  expect(m, "[]", false);
}

void test_explain_shape_of_lifted_negation(void) {
  mongory_matcher *lit = compile("{\"a\":null}");
  mongory_value *lit_tree = mongory_matcher_explain_tree(lit, pool);
  TEST_ASSERT_NOT_NULL(lit_tree);
  TEST_ASSERT_EQUAL_STRING("field", node_kind(lit_tree));
  TEST_ASSERT_EQUAL_STRING("a", lit_tree->data.t->get(lit_tree->data.t, "field")->data.s);
  TEST_ASSERT_EQUAL_STRING("$eq", node_op(node_child(lit_tree, 0)));

  mongory_matcher *m = compile("{\"a\":{\"$ne\":null}}");
  mongory_value *tree = mongory_matcher_explain_tree(m, pool);
  TEST_ASSERT_NOT_NULL(tree);
  TEST_ASSERT_EQUAL_STRING("not", node_kind(tree));
  mongory_value *field = node_child(tree, 0);
  TEST_ASSERT_EQUAL_STRING("field", node_kind(field));
  TEST_ASSERT_EQUAL_STRING("a", field->data.t->get(field->data.t, "field")->data.s);
  TEST_ASSERT_EQUAL_STRING("$eq", node_op(node_child(field, 0)));

  mongory_matcher *both = compile("{\"a\":{\"$gt\":1,\"$nin\":[null]}}");
  mongory_value *and_tree = mongory_matcher_explain_tree(both, pool);
  TEST_ASSERT_NOT_NULL(and_tree);
  TEST_ASSERT_EQUAL_STRING("and", node_kind(and_tree));
  const char *first = node_kind(node_child(and_tree, 0));
  const char *second = node_kind(node_child(and_tree, 1));
  TEST_ASSERT_TRUE((strcmp(first, "field") == 0 && strcmp(second, "not") == 0) ||
                   (strcmp(first, "not") == 0 && strcmp(second, "field") == 0));
}

void test_trace_skips_inner_on_non_object_root(void) {
  mongory_matcher *m = compile("{\"a\":{\"$ne\":null}}");
  mongory_value *trace = mongory_matcher_trace_tree(m, json_string_to_mongory_value(pool, "null"));
  TEST_ASSERT_NOT_NULL(trace);
  TEST_ASSERT_EQUAL_STRING("fail", trace->data.t->get(trace->data.t, "status")->data.s);
  mongory_value *inner = node_child(trace, 0);
  TEST_ASSERT_EQUAL_STRING("skip", inner->data.t->get(inner->data.t, "status")->data.s);
}

void test_lifting_respects_depth_limit(void) {
  mongory_max_depth_set(2);
  mongory_value *deep = json_string_to_mongory_value(pool, "{\"a\":{\"b\":{\"c\":{\"d\":{\"e\":{\"$ne\":null}}}}}}");
  TEST_ASSERT_NULL(mongory_matcher_new(pool, deep, NULL));
  TEST_ASSERT_NOT_NULL(pool->error);
  TEST_ASSERT_EQUAL_PTR(&MONGORY_DEPTH_LIMIT_ERROR, pool->error);

  pool->error = NULL;
  mongory_value *mid = json_string_to_mongory_value(pool, "{\"a\":{\"b\":{\"c\":{\"$ne\":null}}}}");
  TEST_ASSERT_NULL(mongory_matcher_new(pool, mid, NULL));
  TEST_ASSERT_NOT_NULL(pool->error);
  TEST_ASSERT_EQUAL_PTR(&MONGORY_DEPTH_LIMIT_ERROR, pool->error);
}

void test_lifting_respects_node_limit(void) {
  const char *conds[] = {"{\"a\":{\"$ne\":null}}", "{\"a\":{\"$gt\":0,\"$ne\":null}}"};
  for (size_t i = 0; i < sizeof(conds) / sizeof(conds[0]); i++) {
    mongory_value *cond = json_string_to_mongory_value(pool, conds[i]);
    bool hit_limit = false;
    for (size_t limit = 1; limit < 10; limit++) {
      mongory_max_nodes_set(limit);
      pool->error = NULL;
      mongory_matcher *m = mongory_matcher_new(pool, cond, NULL);
      if (m != NULL) {
        break;
      }
      TEST_ASSERT_NOT_NULL(pool->error);
      TEST_ASSERT_EQUAL_PTR(&MONGORY_NODE_LIMIT_ERROR, pool->error);
      hit_limit = true;
    }
    TEST_ASSERT_TRUE(hit_limit);
  }
}

void test_invalid_positive_part_reports_error(void) {
  mongory_value *pos = json_string_to_mongory_value(pool, "{\"a\":{\"$ne\":null,\"$bogus\":1}}");
  TEST_ASSERT_NULL(mongory_matcher_new(pool, pos, NULL));
  TEST_ASSERT_NOT_NULL(pool->error);
}

typedef struct oom_pool_state {
  mongory_memory_pool *inner;
  size_t remaining;
  bool triggered;
} oom_pool_state;

static void *oom_pool_alloc(mongory_memory_pool *p, size_t size) {
  oom_pool_state *st = (oom_pool_state *)p->ctx;
  if (st->remaining == 0) {
    st->triggered = true;
    return NULL;
  }
  st->remaining--;
  return st->inner->alloc(st->inner, size);
}

static void oom_pool_noop(mongory_memory_pool *p) { (void)p; }

static void oom_pool_noop_trace(mongory_memory_pool *p, void *ptr, size_t size) {
  (void)p;
  (void)ptr;
  (void)size;
}

void test_lifting_oom_sweep(void) {
  mongory_value *cond = json_string_to_mongory_value(
      pool, "{\"a\":{\"b\":{\"$ne\":null,\"$gt\":1},\"c\":{\"$nin\":[1,null]},\"d\":1},\"e\":{\"$ne\":null}}");
  TEST_ASSERT_NOT_NULL(cond);
  bool compiled = false;
  for (size_t limit = 0; limit < 4000 && !compiled; limit++) {
    mongory_memory_pool *inner = mongory_memory_pool_new();
    oom_pool_state st = {inner, limit, false};
    mongory_memory_pool oom = {0};
    oom.alloc = oom_pool_alloc;
    oom.trace = oom_pool_noop_trace;
    oom.reset = oom_pool_noop;
    oom.free = oom_pool_noop;
    oom.ctx = &st;
    mongory_matcher *m = mongory_matcher_new(&oom, cond, NULL);
    if (m != NULL) {
      TEST_ASSERT_NULL(oom.error);
      compiled = true;
    } else {
      TEST_ASSERT_TRUE(st.triggered);
      TEST_ASSERT_NOT_NULL(oom.error);
    }
    inner->free(inner);
  }
  TEST_ASSERT_TRUE(compiled);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_null_condition_matches_missing);
  RUN_TEST(test_in_hash_set_with_null_matches_missing);
  RUN_TEST(test_negations_exclude_null_and_missing);
  RUN_TEST(test_nested_null_negations_apply_to_whole_path);
  RUN_TEST(test_non_null_negations_are_not_lifted);
  RUN_TEST(test_unlifted_ne_null_fails_on_missing);
  RUN_TEST(test_index_key_propagates_missing_to_sub_fields);
  RUN_TEST(test_nested_present_false_under_missing_parent);
  RUN_TEST(test_positive_and_negative_parts_combine);
  RUN_TEST(test_null_negation_inside_elem_match);
  RUN_TEST(test_null_negation_under_field_operator);
  RUN_TEST(test_null_negation_on_non_object_root);
  RUN_TEST(test_explain_shape_of_lifted_negation);
  RUN_TEST(test_trace_skips_inner_on_non_object_root);
  RUN_TEST(test_lifting_respects_depth_limit);
  RUN_TEST(test_lifting_respects_node_limit);
  RUN_TEST(test_invalid_positive_part_reports_error);
  RUN_TEST(test_lifting_oom_sweep);
  return UNITY_END();
}

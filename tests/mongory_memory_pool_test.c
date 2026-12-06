#include "../src/foundations/memory_pool.c"
#include "unity.h"
#include <mongory-core.h>
#include <stdio.h>
#include <stdlib.h>

mongory_memory_pool *pool;
mongory_memory_pool_ctx *pool_ctx;

void setUp(void) {
  pool = mongory_memory_pool_new();
  pool_ctx = (mongory_memory_pool_ctx *)pool->ctx;
  TEST_ASSERT_NOT_NULL(pool_ctx);
}

void tearDown(void) {
  if (pool != NULL) {
    pool->free(pool);
    pool = NULL;
  }
}

void test_initial_pool_size(void) { TEST_ASSERT_EQUAL(512, pool_ctx->chunk_size); }

void test_pool_allocation(void) {
  for (int i = 0; i < 1000; i++) {
    MG_ALLOC(pool, 6);
  }
  TEST_ASSERT_GREATER_THAN(0, pool_ctx->chunk_size);
}

void test_string_allocation(void) {
  char *string = (char *)MG_ALLOC(pool, 6);
  string[0] = 'a';
  string[1] = 'b';
  string[2] = 'c';
  string[3] = 'd';
  string[4] = '\0';
  TEST_ASSERT_EQUAL_STRING("abcd", string);
}

void test_reset_resets_used_and_current_to_head(void) {
  // Force pool to grow to multiple chunks via chunk-sized allocations
  (void)MG_ALLOC(pool, 512);
  (void)MG_ALLOC(pool, 512);
  (void)MG_ALLOC(pool, 16);

  TEST_ASSERT_NOT_NULL(pool_ctx->head->next);
  TEST_ASSERT_NOT_EQUAL(pool_ctx->head, pool_ctx->current);

  pool->reset(pool);

  // current 指回 head，並且所有節點 used 歸零
  TEST_ASSERT_EQUAL_PTR(pool_ctx->head, pool_ctx->current);
  mongory_memory_node *node = pool_ctx->head;
  while (node) {
    TEST_ASSERT_EQUAL(0, (int)node->used);
    node = node->next;
  }
}

void test_reset_does_not_change_chunk_size_or_nodes(void) {
  // 讓 pool 成長並記錄節點狀態
  (void)MG_ALLOC(pool, 512);
  (void)MG_ALLOC(pool, 512);
  (void)MG_ALLOC(pool, 16);

  size_t prev_chunk_size = pool_ctx->chunk_size;
  mongory_memory_node *head_before = pool_ctx->head;
  int node_count_before = 0;
  for (mongory_memory_node *n = pool_ctx->head; n; n = n->next)
    node_count_before++;

  pool->reset(pool);

  // chunk_size 與節點鏈結不應改變
  TEST_ASSERT_EQUAL(prev_chunk_size, pool_ctx->chunk_size);
  TEST_ASSERT_EQUAL_PTR(head_before, pool_ctx->head);
  int node_count_after = 0;
  for (mongory_memory_node *n = pool_ctx->head; n; n = n->next)
    node_count_after++;
  TEST_ASSERT_EQUAL(node_count_before, node_count_after);
}

void test_reset_allows_reuse_from_start(void) {
  // 先使用一些空間
  (void)MG_ALLOC(pool, 128);
  pool->reset(pool);

  // 重設後再次配置，應從 head->ptr 起始位置配置
  void *p = MG_ALLOC(pool, 16);
  TEST_ASSERT_EQUAL_PTR(pool_ctx->head->ptr, p);
  TEST_ASSERT_EQUAL(16 + (8 - (16 % 8)) % 8, (int)pool_ctx->head->used);
}

void test_multiple_resets_are_idempotent(void) {
  (void)MG_ALLOC(pool, 64);
  pool->reset(pool);
  mongory_memory_node *head_after_first = pool_ctx->head;
  size_t used_after_first = pool_ctx->head->used;

  pool->reset(pool);
  TEST_ASSERT_EQUAL_PTR(head_after_first, pool_ctx->head);
  TEST_ASSERT_EQUAL(used_after_first, pool_ctx->head->used);
}

void test_reset_does_not_clear_traced_memory(void) {
  // 建立外部配置並追蹤
  char *ext = (char *)malloc(32);
  TEST_ASSERT_NOT_NULL(ext);
  pool->trace(pool, ext, 32);
  TEST_ASSERT_NOT_NULL(pool_ctx->extra);

  mongory_memory_node *extra_before = pool_ctx->extra;
  pool->reset(pool);

  // reset 不應清除 extra 的追蹤
  TEST_ASSERT_EQUAL_PTR(extra_before, pool_ctx->extra);
}

void test_large_alloc_preserves_current_chunk_and_resets_cleanly(void) {
  (void)MG_ALLOC(pool, 64);
  void *large = MG_ALLOC(pool, 2048); // > chunk_size * 2 (1024)
  TEST_ASSERT_NOT_NULL(large);

  // Large allocation must live on ctx->large without advancing current or doubling chunk_size.
  TEST_ASSERT_NOT_NULL(pool_ctx->large);
  TEST_ASSERT_NULL(pool_ctx->head->next);
  TEST_ASSERT_EQUAL_PTR(pool_ctx->head, pool_ctx->current);
  TEST_ASSERT_EQUAL_UINT(512, pool_ctx->chunk_size);
  TEST_ASSERT_EQUAL_UINT(512 + 2048, pool_ctx->total_bytes);

  // Subsequent small allocation still reuses remaining balance in head chunk.
  (void)MG_ALLOC(pool, 64);
  TEST_ASSERT_NULL(pool_ctx->head->next);
  TEST_ASSERT_EQUAL_UINT(128, pool_ctx->head->used);

  // reset() frees large nodes and reclaims total_bytes back to arena chunks.
  pool->reset(pool);
  TEST_ASSERT_NULL(pool_ctx->large);
  TEST_ASSERT_EQUAL_UINT(512, pool_ctx->total_bytes);

  // Boundary: size == chunk_size * 2 (1024) must use normal grow(), not ctx->large.
  void *grown = MG_ALLOC(pool, 1024);
  TEST_ASSERT_NOT_NULL(grown);
  TEST_ASSERT_NULL(pool_ctx->large);
  TEST_ASSERT_NOT_NULL(pool_ctx->head->next);
  TEST_ASSERT_EQUAL_UINT(1024, pool_ctx->chunk_size);
  TEST_ASSERT_EQUAL_UINT(512 + 1024, pool_ctx->total_bytes);
}

int main(void) {
  UNITY_BEGIN();
  mongory_init();
  RUN_TEST(test_initial_pool_size);
  RUN_TEST(test_pool_allocation);
  RUN_TEST(test_string_allocation);
  RUN_TEST(test_reset_resets_used_and_current_to_head);
  RUN_TEST(test_reset_does_not_change_chunk_size_or_nodes);
  RUN_TEST(test_reset_allows_reuse_from_start);
  RUN_TEST(test_multiple_resets_are_idempotent);
  RUN_TEST(test_reset_does_not_clear_traced_memory);
  RUN_TEST(test_large_alloc_preserves_current_chunk_and_resets_cleanly);
  mongory_cleanup();
  return UNITY_END();
}

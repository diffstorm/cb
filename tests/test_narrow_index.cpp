#include <gtest/gtest.h>
#include <vector>
#include "cb.h"
#include "cb.hpp"
#include "cb_pool.h"

// Regression tests for narrow CbAtomicIndex targets (e.g. 8-bit on classic AVR/ATmega
// and 16-bit on Cortex-M0/M0+/M23) reproduced on a host PC.

TEST(NarrowIndexTest, TypeLimitsMatchExpectedWidth) {
    EXPECT_TRUE(CB_ATOMIC_INDEX_IS_UNSIGNED);
    const CbIndex expected_max =
        (sizeof(CbAtomicIndex) == 1) ? 255U :
        (sizeof(CbAtomicIndex) == 2) ? 65535U : (CbIndex)-1;
    EXPECT_EQ(CB_ATOMIC_INDEX_MAX, expected_max);
}

TEST(NarrowIndexTest, RefusesSizesAboveAtomicIndexCapacity) {
    const CbIndex max_length = CB_ATOMIC_INDEX_MAX + (CbIndex)1;
    std::vector<CbItem> storage(static_cast<size_t>(max_length + 16), 0);
    cb buffer;

    // One past the maximum representable length must be rejected
    EXPECT_EQ(cb_init_ex(&buffer, storage.data(), max_length + (CbIndex)1),
              CB_ERROR_INVALID_SIZE);
    EXPECT_EQ(cb_get_last_error(&buffer).code, CB_ERROR_INVALID_SIZE);
    EXPECT_EQ(buffer.size, (CbIndex)0);
    EXPECT_FALSE(cb_insert(&buffer, 0x42));

    // Simple void cb_init() must also leave the buffer safely unusable when oversized
    cb_init(&buffer, storage.data(), max_length + (CbIndex)10);
    EXPECT_EQ(buffer.size, (CbIndex)0);
    EXPECT_FALSE(cb_insert(&buffer, 0x42));

    // Pool buffer creation must also reject oversized requests
    cb_pool_t pool;
    ASSERT_EQ(cb_pool_init(&pool, storage.data(), static_cast<CbIndex>(storage.size())),
              CB_POOL_SUCCESS);
    cb *pooled = nullptr;
    EXPECT_EQ(cb_pool_create_buffer(&pool, &pooled, max_length + (CbIndex)1),
              CB_POOL_ERROR_INVALID_SIZE);
    EXPECT_EQ(pooled, nullptr);
}

TEST(NarrowIndexTest, AcceptsExactMaximumSizeWithoutDataLoss) {
    const CbIndex max_length = CB_ATOMIC_INDEX_MAX + (CbIndex)1;
    const CbIndex max_items  = CB_ATOMIC_INDEX_MAX;
    std::vector<CbItem> storage(static_cast<size_t>(max_length), 0);
    cb buffer;

    ASSERT_EQ(cb_init_ex(&buffer, storage.data(), max_length), CB_SUCCESS);
    EXPECT_EQ(cb_freeSpace(&buffer), max_items);
    EXPECT_EQ(cb_dataSize(&buffer), (CbIndex)0);

    // Fill to full capacity (max_items = 255 for uint8_t, 65535 for uint16_t)
    for (CbIndex i = 0; i < max_items; ++i) {
        ASSERT_TRUE(cb_insert(&buffer, static_cast<CbItem>(i & 0xFFU)))
            << "Failed at item " << i;
    }
    EXPECT_TRUE(cb_is_full(&buffer));
    EXPECT_EQ(cb_dataSize(&buffer), max_items);
    EXPECT_FALSE(cb_insert(&buffer, 0xAA));

    // Remove half, then insert half again so indices wrap across CB_ATOMIC_INDEX_MAX -> 0
    const CbIndex half = max_items / 2;
    for (CbIndex i = 0; i < half; ++i) {
        CbItem out = 0;
        ASSERT_TRUE(cb_remove(&buffer, &out));
        ASSERT_EQ(out, static_cast<CbItem>(i & 0xFFU));
    }
    EXPECT_EQ(cb_dataSize(&buffer), max_items - half);

    for (CbIndex i = 0; i < half; ++i) {
        ASSERT_TRUE(cb_insert(&buffer, static_cast<CbItem>((i + 37U) & 0xFFU)));
    }
    EXPECT_EQ(cb_dataSize(&buffer), max_items);
    EXPECT_TRUE(cb_sanity_check(&buffer));

    // Peek across the wrap boundary
    CbItem peeked = 0;
    ASSERT_TRUE(cb_peek(&buffer, max_items - 1, &peeked));
    EXPECT_EQ(peeked, static_cast<CbItem>(((half - 1) + 37U) & 0xFFU));

    // Drain everything and verify zero items were lost
    for (CbIndex i = half; i < max_items; ++i) {
        CbItem out = 0;
        ASSERT_TRUE(cb_remove(&buffer, &out));
        ASSERT_EQ(out, static_cast<CbItem>(i & 0xFFU));
    }
    for (CbIndex i = 0; i < half; ++i) {
        CbItem out = 0;
        ASSERT_TRUE(cb_remove(&buffer, &out));
        ASSERT_EQ(out, static_cast<CbItem>((i + 37U) & 0xFFU));
    }
    EXPECT_TRUE(cb_is_empty(&buffer));
}

TEST(NarrowIndexTest, BulkOperationsAtMaximumSizeWrapCleanly) {
    const CbIndex max_length = CB_ATOMIC_INDEX_MAX + (CbIndex)1;
    std::vector<CbItem> storage(static_cast<size_t>(max_length), 0);
    cb buffer;
    ASSERT_EQ(cb_init_ex(&buffer, storage.data(), max_length), CB_SUCCESS);

    // Advance indices near the upper boundary (max_length - 4)
    const CbIndex pre_advance = max_length - 4;
    for (CbIndex i = 0; i < pre_advance; ++i) {
        CbItem tmp = 0;
        ASSERT_TRUE(cb_insert(&buffer, 1));
        ASSERT_TRUE(cb_remove(&buffer, &tmp));
    }

    // Bulk insert 16 items across the max_length -> 0 wrap boundary
    CbItem in_items[16];
    CbItem out_items[16] = {0};
    for (int i = 0; i < 16; ++i) {
        in_items[i] = static_cast<CbItem>(0x10 + i);
    }
    EXPECT_EQ(cb_insert_bulk(&buffer, in_items, 16), (CbIndex)16);
    EXPECT_TRUE(cb_sanity_check(&buffer));
    EXPECT_EQ(cb_remove_bulk(&buffer, out_items, 16), (CbIndex)16);
    for (int i = 0; i < 16; ++i) {
        EXPECT_EQ(out_items[i], in_items[i]);
    }
}

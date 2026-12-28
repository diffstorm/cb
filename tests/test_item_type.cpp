#include <gtest/gtest.h>
#include <cstdint>
#include "cb.h"
#include "cb.hpp"

// Verifies build-wide CB_ITEM_TYPE=uint32_t across cb.c and C/C++ callers
// (regression test for 0x12345678 truncation when CB_ITEM_TYPE did not reach cb.c).

TEST(CustomItemTypeTest, PreservesFull32BitValues) {
    static_assert(sizeof(CbItem) == sizeof(uint32_t), "CbItem must be uint32_t");

    CbItem storage[8];
    cb buffer;
    ASSERT_EQ(cb_init_ex(&buffer, storage, 8), CB_SUCCESS);

    const uint32_t expected = 0x12345678U;
    ASSERT_TRUE(cb_insert(&buffer, expected));

    CbItem out = 0;
    ASSERT_TRUE(cb_remove(&buffer, &out));
    EXPECT_EQ(out, expected);

    const uint32_t bulk_in[4] = {0xDEADBEEFU, 0xCAFEBABEU, 0x01020304U, 0xFFFFFFFFU};
    uint32_t bulk_out[4] = {0};
    EXPECT_EQ(cb_insert_bulk(&buffer, bulk_in, 4), (CbIndex)4);
    EXPECT_EQ(cb_remove_bulk(&buffer, bulk_out, 4), (CbIndex)4);
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(bulk_out[i], bulk_in[i]);
    }

    cbpp::CircularBuffer<uint32_t, 8> cpp_buf;
    ASSERT_TRUE(cpp_buf.push(0x89ABCDEFU));
    uint32_t cpp_out = 0;
    ASSERT_TRUE(cpp_buf.pop(cpp_out));
    EXPECT_EQ(cpp_out, 0x89ABCDEFU);
}

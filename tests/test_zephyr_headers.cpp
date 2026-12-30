#include <gtest/gtest.h>
#include <type_traits>
#include "cb.h"

// Verifies compilation and operation with modern Zephyr headers (<zephyr/sys/...>)
// when tested against Zephyr's raw include directory outside a full Zephyr build.

extern "C" bool cb_zephyr_c11_coexistence_check(void);

TEST(ZephyrHeadersTest, UsesZephyrAtomicTypeAndOperatesCleanly) {
    static_assert(std::is_same<CbAtomicIndex, atomic_t>::value,
                  "CbAtomicIndex must resolve to Zephyr atomic_t");
    EXPECT_TRUE(cb_zephyr_c11_coexistence_check());

    CbItem storage[16] = {0};
    cb buffer;
    ASSERT_EQ(cb_init_ex(&buffer, storage, 16), CB_SUCCESS);

    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(cb_insert(&buffer, static_cast<CbItem>(i + 1)));
    }
    EXPECT_EQ(cb_dataSize(&buffer), (CbIndex)10);

    for (int i = 0; i < 10; ++i) {
        CbItem out = 0;
        ASSERT_TRUE(cb_remove(&buffer, &out));
        EXPECT_EQ(out, static_cast<CbItem>(i + 1));
    }
    EXPECT_TRUE(cb_is_empty(&buffer));
}

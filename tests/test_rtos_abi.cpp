#include <gtest/gtest.h>
#include <cstddef>
#include <cstdint>

// Simulate an application translation unit that includes FreeRTOS (with 16-bit ticks),
// CMSIS, ThreadX, embOS, or uC/OS headers BEFORE cb.h, while cb.c itself was compiled
// without any of those headers.
#define FREERTOS_H
#define INC_FREERTOS_H
#define configUSE_16_BIT_TICKS 1
#define __CORTEX_M 4
#define TX_VERSION_ID 0x06010000
#define OS_EMBOS_H
#define OS_CFG_H

#include "cb.h"

extern "C" {
size_t cb_ref_sizeof_cb(void);
size_t cb_ref_sizeof_atomic_index(void);
}

TEST(RtosHeaderAbiTest, StructLayoutMatchesLibraryWithoutOverrun) {
    EXPECT_EQ(sizeof(CbAtomicIndex), cb_ref_sizeof_atomic_index());
    EXPECT_EQ(sizeof(cb), cb_ref_sizeof_cb());

    struct GuardedCb {
        cb buffer;
        uint32_t canary[4];
    };

    GuardedCb guarded;
    for (int i = 0; i < 4; ++i) {
        guarded.canary[i] = 0xDEADBEEFU;
    }

    CbItem storage[16] = {0};
    cb_init(&guarded.buffer, storage, 16);

    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(guarded.canary[i], 0xDEADBEEFU) << "Memory overrun at canary[" << i << "]";
    }

    ASSERT_TRUE(cb_insert(&guarded.buffer, 0x5A));
    CbItem out = 0;
    ASSERT_TRUE(cb_remove(&guarded.buffer, &out));
    EXPECT_EQ(out, 0x5A);

    cb_reset(&guarded.buffer);
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(guarded.canary[i], 0xDEADBEEFU);
    }
}

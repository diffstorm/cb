#include "test_common.h"
#include <thread>
#include <chrono>
#include <atomic>
#include <random>

// Define TimeoutTest fixture
class TimeoutTest : public ::testing::Test {
protected:
    cb buffer;
    CbItem storage[TEST_BUFFER_SIZE_SMALL];
    cb_sleep_fn_t saved_sleep_fn;
    
    void SetUp() override {
        saved_sleep_fn = cb_get_sleep_fn();
        cb_init(&buffer, storage, TEST_BUFFER_SIZE_SMALL);
    }
    
    void TearDown() override {
        cb_set_sleep_fn(saved_sleep_fn);
        // Reset buffer statistics
        cb_reset_stats(&buffer);
    }
};

// Test immediate success with timeout functions
TEST_F(TimeoutTest, ImmediateSuccess) {
    // Insert should succeed immediately
    EXPECT_TRUE(cb_insert_timeout(&buffer, 42, 0));
    
    // Remove should succeed immediately
    CbItem item;
    EXPECT_TRUE(cb_remove_timeout(&buffer, &item, 0));
    EXPECT_EQ(item, 42);
}

// Test immediate failure with timeout=0
TEST_F(TimeoutTest, DISABLED_ImmediateFailure) {
    // Remove from empty buffer with timeout=0 should fail immediately
    CbItem item;
    EXPECT_FALSE(cb_remove_timeout(&buffer, &item, 0));
    
    // Fill the buffer
    for (int i = 0; i < TEST_BUFFER_SIZE_SMALL - 1; i++) {
        EXPECT_TRUE(cb_insert(&buffer, i));
    }
    
    // Insert to full buffer with timeout=0 should fail immediately
    EXPECT_FALSE(cb_insert_timeout(&buffer, 42, 0));
}

// Test successful timeout operation
TEST_F(TimeoutTest, SuccessfulTimeout) {
    // Fill the buffer
    for (int i = 0; i < TEST_BUFFER_SIZE_SMALL - 1; i++) {
        EXPECT_TRUE(cb_insert(&buffer, i));
    }
    
    // Start a thread that will remove an item after a delay
    std::thread consumer([this]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CbItem item;
        EXPECT_TRUE(cb_remove(&buffer, &item));
    });
    
    // This should succeed after the consumer thread removes an item
    EXPECT_TRUE(cb_insert_timeout(&buffer, 42, 100));
    
    consumer.join();
}

// Test timeout expiration
TEST_F(TimeoutTest, DISABLED_TimeoutExpiration) {
    // Fill the buffer
    for (int i = 0; i < TEST_BUFFER_SIZE_SMALL - 1; i++) {
        EXPECT_TRUE(cb_insert(&buffer, i));
    }
    
    // This should timeout after 50ms
    auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(cb_insert_timeout(&buffer, 42, 50));
    auto end = std::chrono::steady_clock::now();
    
    // Verify that we waited at least 50ms
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    EXPECT_GE(duration, 50);
    
    // Verify the error was a timeout
    cb_error_info_t error = cb_get_last_error(&buffer);
    EXPECT_EQ(error.code, CB_ERROR_TIMEOUT);
}

// Test extended API
TEST_F(TimeoutTest, ExtendedAPI) {
    // Test insert_timeout_ex
    cb_result_t result = cb_insert_timeout_ex(&buffer, 42, 0);
    EXPECT_EQ(result, CB_SUCCESS);
    
    // Test remove_timeout_ex
    CbItem item;
    result = cb_remove_timeout_ex(&buffer, &item, 0);
    EXPECT_EQ(result, CB_SUCCESS);
    EXPECT_EQ(item, 42);
    
    // Test timeout expiration with extended API
    result = cb_remove_timeout_ex(&buffer, &item, 50);
    EXPECT_EQ(result, CB_ERROR_TIMEOUT);
}

// Test error information
TEST_F(TimeoutTest, ErrorInfo) {
    // Clear any previous errors
    cb_clear_error(&buffer);
    
    // Cause a timeout error
    CbItem item;
    EXPECT_FALSE(cb_remove_timeout(&buffer, &item, 50));
    
    // Check error information
    cb_error_info_t error = cb_get_last_error(&buffer);
    EXPECT_EQ(error.code, CB_ERROR_TIMEOUT);
    EXPECT_STREQ(error.function, "cb_remove_timeout");
    EXPECT_STREQ(error.parameter, "timeout_ms");
    EXPECT_GT(error.line, 0);
}

// Test bare-metal behavior when no OS or custom sleep function is available
TEST_F(TimeoutTest, NoSleepBackendReturnsNotSupported) {
    cb_set_sleep_fn(nullptr);
    EXPECT_EQ(cb_get_sleep_fn(), nullptr);

    // Immediate operations that do not need to wait still succeed
    EXPECT_EQ(cb_insert_timeout_ex(&buffer, 77, 50), CB_SUCCESS);
    CbItem item = 0;
    EXPECT_EQ(cb_remove_timeout_ex(&buffer, &item, 50), CB_SUCCESS);
    EXPECT_EQ(item, 77);

    // Non-waiting calls (timeout_ms == 0) return empty/full without needing sleep
    EXPECT_EQ(cb_remove_timeout_ex(&buffer, &item, CB_NO_WAIT), CB_ERROR_BUFFER_EMPTY);

    // Waiting on an empty buffer without a sleep function fails with CB_ERROR_NOT_SUPPORTED
    EXPECT_EQ(cb_remove_timeout_ex(&buffer, &item, 50), CB_ERROR_NOT_SUPPORTED);
    EXPECT_EQ(cb_get_last_error(&buffer).code, CB_ERROR_NOT_SUPPORTED);

    EXPECT_FALSE(cb_remove_timeout(&buffer, &item, 50));
    EXPECT_EQ(cb_get_last_error(&buffer).code, CB_ERROR_NOT_SUPPORTED);

    // Fill the buffer and check insert timeout without a sleep function
    for (int i = 0; i < TEST_BUFFER_SIZE_SMALL - 1; i++) {
        EXPECT_TRUE(cb_insert(&buffer, (CbItem)i));
    }
    EXPECT_EQ(cb_insert_timeout_ex(&buffer, 99, 50), CB_ERROR_NOT_SUPPORTED);
    EXPECT_FALSE(cb_insert_timeout(&buffer, 99, 50));
    EXPECT_EQ(cb_get_last_error(&buffer).code, CB_ERROR_NOT_SUPPORTED);
}

namespace {
uint32_t g_mock_sleep_calls = 0;
cb *g_mock_isr_buffer = nullptr;
uint32_t g_mock_isr_trigger_tick = 0;

void mock_bare_metal_sleep_ms(uint32_t ms) {
    g_mock_sleep_calls += ms;
    if (g_mock_isr_buffer && g_mock_sleep_calls == g_mock_isr_trigger_tick) {
        cb_insert(g_mock_isr_buffer, 0x5A);
    }
}
} // namespace

// Test custom bare-metal sleep hook (simulating SysTick / HAL_Delay + ISR wakeup)
TEST_F(TimeoutTest, CustomSleepHook) {
    g_mock_sleep_calls = 0;
    g_mock_isr_buffer = nullptr;
    g_mock_isr_trigger_tick = 0;
    cb_set_sleep_fn(mock_bare_metal_sleep_ms);

    // Timeout after exact number of simulated ms ticks when no ISR fires
    CbItem item = 0;
    EXPECT_EQ(cb_remove_timeout_ex(&buffer, &item, 12), CB_ERROR_TIMEOUT);
    EXPECT_EQ(g_mock_sleep_calls, 12U);

    // Wake up early when simulated ISR inserts an item at tick 5
    g_mock_sleep_calls = 0;
    g_mock_isr_buffer = &buffer;
    g_mock_isr_trigger_tick = 5;
    EXPECT_EQ(cb_remove_timeout_ex(&buffer, &item, 20), CB_SUCCESS);
    EXPECT_EQ(item, 0x5A);
    EXPECT_EQ(g_mock_sleep_calls, 5U);
}

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

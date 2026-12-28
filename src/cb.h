/**
    @file        cb.h / cb.c
    @brief       Lock-free circular buffer (ring buffer) library
    @details
     - Portable, MISRA-aligned implementation of a circular (ring) buffer.
     - Supports concurrent usage with ISR-safe and lock-free access patterns.
     - `cb_insert` and `cb_remove` use volatile atomic index updates.
     - No dynamic memory, works in bare-metal, RTOS, or OS environments.
     - Configurable platform-aware atomic index type (`CbAtomicIndex`).
     - Buffer operates with one writer and one reader without locks.
     - Platform-aware atomic index selection.
     - Configurable item type via CB_ITEM_TYPE define (set for the whole build).
     - Optional C11 atomics support when available.

     Performance Modes:
       - Mode 0 (Balanced): Full memory barriers for multi-core safety (default)
       - Mode 1 (High Perf): Reduced barriers for single-core systems
       - Mode 2 (Max Perf): Minimal barriers, requires CB_SIZE_POWER_OF_2

     Custom types:
       - `CbItem`         : item type (default: uint8_t, define CB_ITEM_TYPE for whole build)
       - `CbIndex`        : platform-sized index type
       - `CbAtomicIndex`  : platform-safe atomic index (sig_atomic_t, LONG, etc.)

     Public API:
       - `cb_init()`       : Initialize buffer with static storage
       - `cb_insert()`     : Add item (non-blocking, returns false if full)
       - `cb_remove()`     : Retrieve item (non-blocking, returns false if empty)
       - `cb_freeSpace()`  : Get number of free slots
       - `cb_dataSize()`   : Get number of occupied slots
       - `cb_sanity_check()`: Validate buffer integrity
       - `cb_peek()`       : Read item without removal
       - `cb_insert_bulk()`: Insert multiple items
       - `cb_remove_bulk()`: Remove multiple items
       - `cb_set_overwrite()`: Enable/disable overwrite mode
       - `cb_insert_timeout()`: Add item with timeout
       - `cb_remove_timeout()`: Retrieve item with timeout

    @note This implementation is suitable for 1-producer, 1-consumer scenarios.
         Index types and memory fencing are adapted per platform for correctness.

    @warning Overwrite mode is NOT lock-free safe with a concurrent consumer: when the
         buffer is full, the producer advances the consumer's index ('out'), so producer
         and consumer would both write it. Use overwrite mode only when producer and
         consumer run in the same thread/context, or protect both with a lock.

    @warning Statistics (CB_ENABLE_STATISTICS) are NOT thread-safe: producer and consumer
         update shared counters without synchronization, so counts may be inaccurate
         under concurrent use. They are a debugging aid and are disabled by default.

    @warning cb_reset() is NOT concurrent-safe: call it only while no other operation
         on the buffer is running.

    @note Requires compiler barriers for correct memory ordering in
         multi-threaded environments. Current implementation includes
         barriers for GCC-compatible compilers. For other compilers,
         use appropriate memory ordering intrinsics _ReadWriteBarrier(), __memory_changed() etc.

    @date 2025-07-16
    @version 1.5
    @author Eray Ozturk | erayozturk1@gmail.com
    @url github.com/diffstorm
    @license MIT License
*/

#ifndef CB_H
#define CB_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Check for C11 atomics support */
#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L) && !defined(__STDC_NO_ATOMICS__)
    #define CB_HAS_C11_ATOMICS 1
    #include <stdatomic.h>
#else
    #define CB_HAS_C11_ATOMICS 0
#endif

/* ======================== PERFORMANCE MODE CONFIGURATION ======================== */
/* 
 * Performance modes (can be overridden before including cb.h):
 *   0 = Balanced (default) - Full safety with memory barriers
 *   1 = High Performance - Reduced barriers (single-core safe)
 *   2 = Maximum Performance - Minimal barriers (single-thread only)
 */
#ifndef CB_PERFORMANCE_MODE
    #define CB_PERFORMANCE_MODE 0
#endif

/* Performance mode 2 requires power-of-2 size */
#if CB_PERFORMANCE_MODE >= 2
    #ifndef CB_SIZE_POWER_OF_2
        #define CB_SIZE_POWER_OF_2
    #endif
    #if defined(__GNUC__) || defined(__clang__)
        #warning "Performance mode 2: Single-thread only. Memory barriers disabled."
    #elif defined(_MSC_VER)
        #pragma message("Performance mode 2: Single-thread only. Memory barriers disabled.")
    #endif
#endif

#include "cb_wordsize_detect.h"
#include "cb_atomicindex_detect.h"
#include "cb_memorybarrier_detect.h"
#include "cb_atomic_access.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Configurable item type.
 * Must be defined for the whole build (e.g. -DCB_ITEM_TYPE=uint32_t) so that
 * cb.c and all translation units including cb.h use the same item size. */
#ifndef CB_ITEM_TYPE
    #define CB_ITEM_TYPE uint8_t
#endif

/* Power-of-2 size optimization - use bitmask instead of modulo */
#ifdef CB_SIZE_POWER_OF_2
    #define CB_MODULO(cb, val) ((val) & ((cb)->size - 1))
#else
    #define CB_MODULO(cb, val) ((val) % (cb)->size)
#endif

/* Use memcpy for block operations larger than this threshold */
#ifndef CB_MEMCPY_THRESHOLD
    #define CB_MEMCPY_THRESHOLD 8
#endif

typedef CB_WORD_INDEX_TYPE     CbIndex;
typedef CB_ATOMIC_INDEX_TYPE   CbAtomicIndex;
typedef CB_ITEM_TYPE           CbItem;

/* Maximum index value representable by CbAtomicIndex (handles signed and unsigned types).
 * Valid buffer indices are 0 .. size - 1, so bufferLength - 1 must not exceed this value. */
#define CB_ATOMIC_INDEX_IS_UNSIGNED ((CbAtomicIndex)-1 > (CbAtomicIndex)0)
#define CB_ATOMIC_INDEX_MAX \
    (CB_ATOMIC_INDEX_IS_UNSIGNED \
        ? (CbIndex)(CbAtomicIndex)-1 \
        : ((((CbIndex)1 << (sizeof(CbAtomicIndex) * 8U - 2U)) - (CbIndex)1) * (CbIndex)2 + (CbIndex)1))

/* Timeout value for non-blocking operations */
#define CB_NO_WAIT 0

/* Utility macros for common operations */
#define cb_is_full(cb_ptr)   ((cb_freeSpace(cb_ptr) == 0))
#define cb_is_empty(cb_ptr)  ((cb_dataSize(cb_ptr) == 0))

/* Error codes for enhanced error handling */
typedef enum {
    CB_SUCCESS = 0,                 // Operation completed successfully
    CB_ERROR_NULL_POINTER,          // Null pointer passed as argument
    CB_ERROR_INVALID_SIZE,          // Invalid buffer size (zero or too large)
    CB_ERROR_BUFFER_FULL,           // Buffer is full and overwrite is disabled
    CB_ERROR_BUFFER_EMPTY,          // Buffer is empty
    CB_ERROR_INVALID_OFFSET,        // Peek offset is beyond available data
    CB_ERROR_INVALID_COUNT,         // Invalid count parameter for bulk operations
    CB_ERROR_BUFFER_CORRUPTED,      // Buffer integrity check failed
    CB_ERROR_TIMEOUT,               // Operation timed out
    CB_ERROR_INVALID_PARAMETER,     // Invalid parameter value
    CB_ERROR_NOT_SUPPORTED          // Operation not supported (e.g. timeout without sleep function)
} cb_result_t;

/* Error context information */
typedef struct {
    cb_result_t code;               // Error code
    const char* function;           // Function where error occurred
    const char* parameter;          // Parameter that caused the error (if applicable)
    int line;                       // Line number where error occurred
} cb_error_info_t;

/* Ensure atomic index size does not exceed index size */
#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
    _Static_assert(sizeof(CbAtomicIndex) <= sizeof(CbIndex),
                   "CbAtomicIndex must not be larger than CbIndex");
#elif defined(__cplusplus) && (__cplusplus >= 201103L)
    static_assert(sizeof(CbAtomicIndex) <= sizeof(CbIndex),
                  "CbAtomicIndex must not be larger than CbIndex");
#else
    /* Fallback: will produce unused typedef error if the condition fails */
    typedef char cb_index_size_check[
        (sizeof(CbAtomicIndex) <= sizeof(CbIndex)) ? 1 : -1];
#endif

/* C and C++ must see the same cb layout. C++ (and C without C11 atomics) uses the
 * plain types, C11 uses _Atomic() of the same types, so they must not change
 * size or alignment when made atomic. */
#if CB_HAS_C11_ATOMICS
    _Static_assert(sizeof(_Atomic(CbAtomicIndex)) == sizeof(CbAtomicIndex) &&
                   _Alignof(_Atomic(CbAtomicIndex)) == _Alignof(CbAtomicIndex),
                   "_Atomic(CbAtomicIndex) must match CbAtomicIndex layout (C/C++ ABI)");
    _Static_assert(sizeof(_Atomic(uint8_t)) == 1 && _Alignof(_Atomic(uint8_t)) == 1,
                   "_Atomic(uint8_t) must match uint8_t layout (C/C++ ABI)");
#endif

/* Buffer structure.
 * Deliberately NOT packed: the atomic indices must keep their natural alignment
 * to stay lock-free/atomic on all targets. (The overwrite flag corruption that
 * packing was meant to address was caused by a 4-byte access to the 1-byte
 * overwrite flag, which is fixed in cb.c.) */
typedef struct
{
    CbItem *buf;
    CbIndex size;
    
#if CB_HAS_C11_ATOMICS
    _Atomic(CbAtomicIndex) in;
    _Atomic(CbAtomicIndex) out;
    _Atomic(uint8_t) overwrite;
#else
    /* Same underlying types as the C11 branch so C and C++ agree on the layout */
    volatile CbAtomicIndex in;
    volatile CbAtomicIndex out;
    volatile uint8_t overwrite;  // Overwrite mode flag (1-byte for correct atomic access)
#endif

    /* Last error information */
    cb_error_info_t last_error;
} cb;

/* Initialization */
void cb_init(cb *const cb_ptr, CbItem bufferStorage[], CbIndex bufferLength);
cb_result_t cb_init_ex(cb *const cb_ptr, CbItem bufferStorage[], CbIndex bufferLength);

/* Buffer management (call only while no other operation on cb_ptr is running) */
void cb_reset(cb *const cb_ptr);

/* State */
CbIndex cb_freeSpace(cb *const cb_ptr);
CbIndex cb_dataSize(cb *const cb_ptr);
bool cb_sanity_check(const cb *cb_ptr);

/* Enhanced state functions with error codes */
cb_result_t cb_freeSpace_ex(cb *const cb_ptr, CbIndex *freeSpace);
cb_result_t cb_dataSize_ex(cb *const cb_ptr, CbIndex *dataSize);
cb_result_t cb_sanity_check_ex(const cb *cb_ptr, bool *isValid);

/* Operations */
bool cb_insert(cb *const cb_ptr, CbItem const item);
bool cb_remove(cb *const cb_ptr, CbItem *itemOut);
bool cb_peek(const cb *cb_ptr, CbIndex offset, CbItem *itemOut);

/* Enhanced operations with error codes */
cb_result_t cb_insert_ex(cb *const cb_ptr, CbItem const item);
cb_result_t cb_remove_ex(cb *const cb_ptr, CbItem *itemOut);
cb_result_t cb_peek_ex(const cb *cb_ptr, CbIndex offset, CbItem *itemOut);

/* Custom millisecond sleep callback for timeout operations on bare-metal / RTOS targets */
typedef void (*cb_sleep_fn_t)(uint32_t ms);
void cb_set_sleep_fn(cb_sleep_fn_t fn);
cb_sleep_fn_t cb_get_sleep_fn(void);

/* Timeout operations */
bool cb_insert_timeout(cb *const cb_ptr, CbItem const item, uint32_t timeout_ms);
bool cb_remove_timeout(cb *const cb_ptr, CbItem *itemOut, uint32_t timeout_ms);
cb_result_t cb_insert_timeout_ex(cb *const cb_ptr, CbItem const item, uint32_t timeout_ms);
cb_result_t cb_remove_timeout_ex(cb *const cb_ptr, CbItem *itemOut, uint32_t timeout_ms);

/* Bulk operations */
CbIndex cb_insert_bulk(cb *cb_ptr, const CbItem *items, CbIndex count);
CbIndex cb_remove_bulk(cb *cb_ptr, CbItem *items, CbIndex count);

/* Enhanced bulk operations with error codes */
cb_result_t cb_insert_bulk_ex(cb *cb_ptr, const CbItem *items, CbIndex count, CbIndex *inserted);
cb_result_t cb_remove_bulk_ex(cb *cb_ptr, CbItem *items, CbIndex count, CbIndex *removed);

/* Overwrite control */
void cb_set_overwrite(cb *cb_ptr, bool enable);
bool cb_get_overwrite(const cb *cb_ptr);

/* Enhanced overwrite control with error codes */
cb_result_t cb_set_overwrite_ex(cb *cb_ptr, bool enable);
cb_result_t cb_get_overwrite_ex(const cb *cb_ptr, bool *enabled);

/* Error handling utilities */
const char* cb_error_string(cb_result_t error);
cb_error_info_t cb_get_last_error(const cb *cb_ptr);
void cb_clear_error(cb *cb_ptr);

/* Statistics */
typedef struct {
    CbIndex peak_usage;             // Maximum number of items in buffer
    CbIndex total_inserts;          // Total number of successful inserts
    CbIndex total_removes;          // Total number of successful removes
    CbIndex overflow_count;         // Number of failed inserts due to buffer full
    CbIndex underflow_count;        // Number of failed removes due to buffer empty
} cb_stats_t;

/* Statistics functions */
void cb_reset_stats(cb *cb_ptr);
cb_stats_t cb_get_stats(const cb *cb_ptr);

#ifdef __cplusplus
}
#endif

#endif /* CB_H */
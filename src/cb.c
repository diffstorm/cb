/*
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
     - Configurable item type via CB_ITEM_TYPE define.
     - Optional C11 atomics support when available.

     Custom types:
       - `CbItem`         : item type (default: uint8_t, configurable via CB_ITEM_TYPE)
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

    @note Requires compiler barriers for correct memory ordering in
         multi-threaded environments. Current implementation includes
         barriers for GCC-compatible compilers. For other compilers,
         use appropriate memory ordering intrinsics _ReadWriteBarrier(), __memory_changed() etc.

    @date 2025-07-16
    @version 1.2
    @author Eray Ozturk | erayozturk1@gmail.com
    @url github.com/diffstorm
    @license MIT License
*/

#if (defined(__unix__) || defined(__linux__) || defined(__gnu_linux__) || defined(__QNX__)) && \
    !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE) && !defined(_DEFAULT_SOURCE)
    #define _POSIX_C_SOURCE 199309L
#endif

#include "cb.h"
#include <string.h>  // For memset, memcpy
#if defined(_WIN32) || defined(_WIN64)
    #include <windows.h>  // For Sleep() (not pulled in by cb.h when C11 atomics are used)
#elif defined(__APPLE__) || defined(__unix__) || defined(__linux__) || defined(__gnu_linux__) || \
      defined(__QNX__) || defined(__VXWORKS__)
    #include <time.h>     // For nanosleep()
#elif (defined(CONFIG_ZEPHYR) || defined(__ZEPHYR__)) && defined(__has_include)
    /* Only include <zephyr/kernel.h> in a configured Zephyr build where generated
     * syscall headers exist; raw Zephyr header trees without a build lack them. */
    #if __has_include(<zephyr/kernel.h>) && __has_include(<zephyr/syscalls/kernel.h>)
        #include <zephyr/kernel.h>
        #define CB_HAS_ZEPHYR_SLEEP 1
    #endif
#endif

/* ======================== PERFORMANCE MODE IMPLEMENTATION ======================== */
/* 
 * Performance mode configuration:
 *   Mode 0 (Balanced): Full memory barriers for multi-core safety
 *   Mode 1 (High Perf): Reduced barriers for single-core
 *   Mode 2 (Max Perf): Minimal barriers, power-of-2 required
 */

#if CB_PERFORMANCE_MODE == 0  // Balanced (default)
    #define CB_PERF_MEMORY_BARRIER() CB_MEMORY_BARRIER()
    #define CB_PERF_ATOMIC_LOAD(ptr) CB_ATOMIC_LOAD(ptr)
    #define CB_PERF_ATOMIC_STORE(ptr, val) CB_ATOMIC_STORE(ptr, val)
    #define CB_PERF_MODULO(cb, val) ((val) % (cb)->size)
#elif CB_PERFORMANCE_MODE == 1  // High Performance
    #define CB_PERF_MEMORY_BARRIER() CB_MEMORY_BARRIER()
    #define CB_PERF_ATOMIC_LOAD(ptr) CB_ATOMIC_LOAD(ptr)
    #define CB_PERF_ATOMIC_STORE(ptr, val) CB_ATOMIC_STORE(ptr, val)
    #define CB_PERF_MODULO(cb, val) CB_MODULO(cb, val)
#else  // Mode 2: Maximum Performance
    #define CB_PERF_MEMORY_BARRIER() ((void)0)
    #define CB_PERF_ATOMIC_LOAD(ptr) (*(ptr))
    #define CB_PERF_ATOMIC_STORE(ptr, val) (*(ptr) = (val))
    #define CB_PERF_MODULO(cb, val) CB_MODULO(cb, val)
#endif

/* Internal helper macros for error handling */
#define CB_SET_ERROR(cb_ptr, err_code, err_func, err_param, err_line) \
    do { \
        if (cb_ptr) { \
            (cb_ptr)->last_error.code = (err_code); \
            (cb_ptr)->last_error.function = (err_func); \
            (cb_ptr)->last_error.parameter = (err_param); \
            (cb_ptr)->last_error.line = (err_line); \
        } \
    } while(0)

#define CB_RETURN_ERROR(cb_ptr, err_code, err_param) \
    do { \
        CB_SET_ERROR(cb_ptr, err_code, __func__, err_param, __LINE__); \
        return err_code; \
    } while(0)

/* Atomic operations wrappers for C11 atomics.
 * The fields are declared with their real atomic types (atomic_uint / atomic_bool),
 * so access them directly. Going through CB_ATOMIC_LOAD/STORE would cast every
 * field to a fixed-width atomic type; for the 1-byte 'overwrite' flag that meant a
 * 4-byte access that read and clobbered the adjacent last_error bytes. */
#if CB_HAS_C11_ATOMICS
    /* Casts only drop const (for const cb* callers); the object types are unchanged */
    #define CB_ATOMIC_LOAD_IN(cb_ptr)  atomic_load_explicit((_Atomic(CbAtomicIndex) *)&(cb_ptr)->in, memory_order_relaxed)
    #define CB_ATOMIC_LOAD_OUT(cb_ptr) atomic_load_explicit((_Atomic(CbAtomicIndex) *)&(cb_ptr)->out, memory_order_relaxed)
    #define CB_ATOMIC_LOAD_OW(cb_ptr)  atomic_load_explicit((_Atomic(uint8_t) *)&(cb_ptr)->overwrite, memory_order_relaxed)
    
    #define CB_ATOMIC_STORE_IN(cb_ptr, val)  atomic_store_explicit(&(cb_ptr)->in, (CbAtomicIndex)(val), memory_order_relaxed)
    #define CB_ATOMIC_STORE_OUT(cb_ptr, val) atomic_store_explicit(&(cb_ptr)->out, (CbAtomicIndex)(val), memory_order_relaxed)
    #define CB_ATOMIC_STORE_OW(cb_ptr, val)  atomic_store_explicit(&(cb_ptr)->overwrite, (uint8_t)((val) != 0), memory_order_relaxed)
#else
    #define CB_ATOMIC_LOAD_IN(cb_ptr)  CB_PERF_ATOMIC_LOAD(&(cb_ptr)->in)
    #define CB_ATOMIC_LOAD_OUT(cb_ptr) CB_PERF_ATOMIC_LOAD(&(cb_ptr)->out)
    #define CB_ATOMIC_LOAD_OW(cb_ptr)  (*(volatile uint8_t*)&(cb_ptr)->overwrite)
    
    #define CB_ATOMIC_STORE_IN(cb_ptr, val)  CB_PERF_ATOMIC_STORE(&(cb_ptr)->in, (CbAtomicIndex)(val))
    #define CB_ATOMIC_STORE_OUT(cb_ptr, val) CB_PERF_ATOMIC_STORE(&(cb_ptr)->out, (CbAtomicIndex)(val))
    #define CB_ATOMIC_STORE_OW(cb_ptr, val)  ((void)(*(volatile uint8_t*)&(cb_ptr)->overwrite = (uint8_t)(val)))
#endif

/* Statistics storage - one per buffer */
typedef struct {
    CbIndex peak_usage;
    CbIndex total_inserts;
    CbIndex total_removes;
    CbIndex overflow_count;
    CbIndex underflow_count;
} cb_internal_stats_t;

/* Global statistics storage - limited to 8 buffers for simplicity */
#define CB_MAX_BUFFERS 8

#if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
static cb_internal_stats_t cb_stats[CB_MAX_BUFFERS] = {0};
static cb* cb_instances[CB_MAX_BUFFERS] = {NULL};
static int cb_instance_count = 0;

/* Helper function to find or register a buffer for statistics */
static int cb_find_or_register_buffer(cb *const cb_ptr) {
    int i;
    
    /* First, check if this buffer is already registered */
    for (i = 0; i < cb_instance_count; i++) {
        if (cb_instances[i] == cb_ptr) {
            return i;
        }
    }
    
    /* If not registered and we have space, register it */
    if (cb_instance_count < CB_MAX_BUFFERS) {
        i = cb_instance_count++;
        cb_instances[i] = cb_ptr;
        memset(&cb_stats[i], 0, sizeof(cb_internal_stats_t));
        return i;
    }
    
    /* No space for new buffer, return -1 */
    return -1;
}

/* Helper function to update statistics (n = number of items for successful ops) */
static void cb_update_stats_n(cb *const cb_ptr, CbIndex data_size, bool is_insert, bool is_success, CbIndex n) {
    int idx = cb_find_or_register_buffer(cb_ptr);
    if (idx < 0) return;
    
    if (is_insert) {
        if (is_success) {
            cb_stats[idx].total_inserts += n;
            if (data_size > cb_stats[idx].peak_usage) {
                cb_stats[idx].peak_usage = data_size;
            }
        } else {
            cb_stats[idx].overflow_count++;
        }
    } else {
        if (is_success) {
            cb_stats[idx].total_removes += n;
        } else {
            cb_stats[idx].underflow_count++;
        }
    }
}

static void cb_update_stats(cb *const cb_ptr, CbIndex data_size, bool is_insert, bool is_success) {
    cb_update_stats_n(cb_ptr, data_size, is_insert, is_success, 1);
}
#else
/* Stub functions when statistics are disabled */
static int cb_find_or_register_buffer(cb *const cb_ptr) {
    (void)cb_ptr; /* Unused parameter */
    return -1;
}

static void cb_update_stats(cb *const cb_ptr, CbIndex data_size, bool is_insert, bool is_success) {
    (void)cb_ptr;      /* Unused parameter */
    (void)data_size;   /* Unused parameter */
    (void)is_insert;   /* Unused parameter */
    (void)is_success;  /* Unused parameter */
}

#endif /* CB_ENABLE_STATISTICS */

static bool cb_size_exceeds_atomic_index(CbIndex length) {
    /* Valid stored indices are 0 .. length - 1, which must fit in CbAtomicIndex.
     * Comparing max_idx against max_word first avoids -Wtype-limits when both types
     * have the same unsigned range and prevents max_idx + 1 from wrapping. */
    const CbIndex max_idx  = CB_ATOMIC_INDEX_MAX;
    const CbIndex max_word = (CbIndex)-1;
    if (max_idx >= max_word) {
        return false;
    }
    return length > (max_idx + (CbIndex)1);
}

void cb_init(cb *const cb_ptr, CbItem bufferStorage[], CbIndex bufferLength) {
    cb_init_ex(cb_ptr, bufferStorage, bufferLength);
}

cb_result_t cb_init_ex(cb *const cb_ptr, CbItem bufferStorage[], CbIndex bufferLength) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    /* Initialize all fields to a safe empty state first so callers that ignore
     * the return value (or call cb_init) cannot use an uninitialized structure. */
    cb_ptr->buf = NULL;
    cb_ptr->size = 0;
    CB_ATOMIC_STORE_IN(cb_ptr, 0);
    CB_ATOMIC_STORE_OUT(cb_ptr, 0);
    CB_ATOMIC_STORE_OW(cb_ptr, 0);
    cb_ptr->last_error.code = CB_SUCCESS;
    cb_ptr->last_error.function = NULL;
    cb_ptr->last_error.parameter = NULL;
    cb_ptr->last_error.line = 0;
    
    if (!bufferStorage) {
        CB_SET_ERROR(cb_ptr, CB_ERROR_NULL_POINTER, __func__, "bufferStorage", __LINE__);
        return CB_ERROR_NULL_POINTER;
    }
    
    if (bufferLength == 0 || cb_size_exceeds_atomic_index(bufferLength)) {
        cb_ptr->buf = bufferStorage;
        CB_SET_ERROR(cb_ptr, CB_ERROR_INVALID_SIZE, __func__, "bufferLength", __LINE__);
        return CB_ERROR_INVALID_SIZE;
    }

#ifdef CB_SIZE_POWER_OF_2
    /* Bitmask modulo requires power-of-2 buffer size - validate at runtime */
    if ((bufferLength & (bufferLength - (CbIndex)1)) != 0) {
        cb_ptr->buf = bufferStorage;
        CB_SET_ERROR(cb_ptr, CB_ERROR_INVALID_SIZE, __func__, "bufferLength", __LINE__);
        return CB_ERROR_INVALID_SIZE;
    }
#endif
    
    /* Register for statistics */
    cb_find_or_register_buffer(cb_ptr);
    
    cb_ptr->buf = bufferStorage;
    cb_ptr->size = bufferLength;
    
    return CB_SUCCESS;
}

void cb_reset(cb *const cb_ptr) {
    if (!cb_ptr) {
        return;
    }
    
    /* Not concurrent-safe: call only while no other operation on cb_ptr is running */
    CB_ATOMIC_STORE_IN(cb_ptr, 0);
    CB_ATOMIC_STORE_OUT(cb_ptr, 0);
    
    cb_clear_error(cb_ptr);
}

CbIndex cb_freeSpace(cb *const cb_ptr) {
    if (!cb_ptr || cb_ptr->size == 0) return 0;
    
    CbIndex in = CB_ATOMIC_LOAD_IN(cb_ptr);
    CbIndex out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    
    if (in >= out) {
        return (cb_ptr->size - 1) - (in - out);
    }
    return out - in - 1;
}

cb_result_t cb_freeSpace_ex(cb *const cb_ptr, CbIndex *freeSpace) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!freeSpace) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (cb_ptr->size == 0) {
        *freeSpace = 0;
        return CB_ERROR_INVALID_SIZE;
    }
    
    CbIndex in = CB_ATOMIC_LOAD_IN(cb_ptr);
    CbIndex out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    
    if (in >= out) {
        *freeSpace = (cb_ptr->size - 1) - (in - out);
    } else {
        *freeSpace = out - in - 1;
    }
    
    return CB_SUCCESS;
}

CbIndex cb_dataSize(cb *const cb_ptr) {
    if (!cb_ptr || cb_ptr->size == 0) return 0;
    
    CbIndex in = CB_ATOMIC_LOAD_IN(cb_ptr);
    CbIndex out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    
    if (in >= out) {
        return in - out;
    }
    return cb_ptr->size - out + in;
}

cb_result_t cb_dataSize_ex(cb *const cb_ptr, CbIndex *dataSize) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!dataSize) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (cb_ptr->size == 0) {
        *dataSize = 0;
        return CB_ERROR_INVALID_SIZE;
    }
    
    CbIndex in = CB_ATOMIC_LOAD_IN(cb_ptr);
    CbIndex out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    
    if (in >= out) {
        *dataSize = in - out;
    } else {
        *dataSize = cb_ptr->size - out + in;
    }
    
    return CB_SUCCESS;
}

bool cb_sanity_check(const cb *cb_ptr) {
    if (!cb_ptr) return false;
    if (!cb_ptr->buf) return false;
    if (cb_ptr->size == 0) return false;
    
    CbIndex in = CB_ATOMIC_LOAD_IN(cb_ptr);
    CbIndex out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    
    if (in >= cb_ptr->size) return false;
    if (out >= cb_ptr->size) return false;
    
    CbIndex data_size = (in >= out) ? (in - out) : (cb_ptr->size - out + in);
    if (data_size >= cb_ptr->size) return false;
    
    return true;
}

cb_result_t cb_sanity_check_ex(const cb *cb_ptr, bool *isValid) {
    if (!isValid) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!cb_ptr) {
        *isValid = false;
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!cb_ptr->buf) {
        *isValid = false;
        return CB_ERROR_BUFFER_CORRUPTED;
    }
    
    if (cb_ptr->size == 0) {
        *isValid = false;
        return CB_ERROR_INVALID_SIZE;
    }
    
    CbIndex in = CB_ATOMIC_LOAD_IN(cb_ptr);
    CbIndex out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    
    if (in >= cb_ptr->size || out >= cb_ptr->size) {
        *isValid = false;
        return CB_ERROR_BUFFER_CORRUPTED;
    }
    
    CbIndex data_size = (in >= out) ? (in - out) : (cb_ptr->size - out + in);
    if (data_size >= cb_ptr->size) {
        *isValid = false;
        return CB_ERROR_BUFFER_CORRUPTED;
    }
    
    *isValid = true;
    return CB_SUCCESS;
}

bool cb_insert(cb *const cb_ptr, CbItem const item) {
    return cb_insert_ex(cb_ptr, item) == CB_SUCCESS;
}

cb_result_t cb_insert_ex(cb *const cb_ptr, CbItem const item) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (cb_ptr->size == 0) {
        return CB_ERROR_INVALID_SIZE;
    }
    
    CbIndex current_in = CB_ATOMIC_LOAD_IN(cb_ptr);
    CbIndex next_in = CB_PERF_MODULO(cb_ptr, current_in + 1);
    CbIndex current_out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    /* Order the read of the consumer's index before writing the slot it released */
    CB_PERF_MEMORY_BARRIER();
    
    if (next_in == current_out) {
        if (CB_ATOMIC_LOAD_OW(cb_ptr)) {
            // Advance out pointer (overwrite oldest item)
            CB_ATOMIC_STORE_OUT(cb_ptr, CB_PERF_MODULO(cb_ptr, current_out + 1));
            CB_PERF_MEMORY_BARRIER();
        } else {
            #if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
            CbIndex data_size = cb_dataSize(cb_ptr);
            cb_update_stats(cb_ptr, data_size, true, false);
            #endif
            return CB_ERROR_BUFFER_FULL;
        }
    }
    
    cb_ptr->buf[current_in] = item;
    CB_PERF_MEMORY_BARRIER();
    CB_ATOMIC_STORE_IN(cb_ptr, next_in);
    
    #if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
    CbIndex data_size = cb_dataSize(cb_ptr);
    cb_update_stats(cb_ptr, data_size, true, true);
    #endif
        
    return CB_SUCCESS;
}

bool cb_remove(cb *const cb_ptr, CbItem *itemOut) {
    return cb_remove_ex(cb_ptr, itemOut) == CB_SUCCESS;
}

cb_result_t cb_remove_ex(cb *const cb_ptr, CbItem *itemOut) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!itemOut) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (cb_ptr->size == 0) {
        return CB_ERROR_INVALID_SIZE;
    }
    
    CbIndex current_out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    CbIndex current_in = CB_ATOMIC_LOAD_IN(cb_ptr);
    
    if (current_out == current_in) {
        #if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
        cb_update_stats(cb_ptr, 0, false, false);
        #endif
        return CB_ERROR_BUFFER_EMPTY;
    }
    
    CB_PERF_MEMORY_BARRIER();
    *itemOut = cb_ptr->buf[current_out];
    CB_ATOMIC_STORE_OUT(cb_ptr, CB_PERF_MODULO(cb_ptr, current_out + 1));
    CB_PERF_MEMORY_BARRIER();
    
    #if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
    CbIndex data_size = cb_dataSize(cb_ptr);
    cb_update_stats(cb_ptr, data_size, false, true);
    #endif
    
    return CB_SUCCESS;
}

bool cb_peek(const cb *cb_ptr, CbIndex offset, CbItem *itemOut) {
    return cb_peek_ex(cb_ptr, offset, itemOut) == CB_SUCCESS;
}

cb_result_t cb_peek_ex(const cb *cb_ptr, CbIndex offset, CbItem *itemOut) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!itemOut) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (cb_ptr->size == 0) {
        return CB_ERROR_INVALID_SIZE;
    }
    
    CbIndex current_out = CB_ATOMIC_LOAD_OUT(cb_ptr);
    CbIndex current_in = CB_ATOMIC_LOAD_IN(cb_ptr);
    
    CB_PERF_MEMORY_BARRIER();
    
    CbIndex available = (current_in >= current_out) ? 
        (current_in - current_out) : 
        (cb_ptr->size - current_out + current_in);
    
    if (offset >= available) {
        return CB_ERROR_INVALID_OFFSET;
    }
    
    CbIndex tail = cb_ptr->size - current_out;
    CbIndex pos = (offset < tail) ? (current_out + offset) : (offset - tail);
    *itemOut = cb_ptr->buf[pos];
    return CB_SUCCESS;
}

CbIndex cb_insert_bulk(cb *cb_ptr, const CbItem *items, CbIndex count) {
    CbIndex inserted = 0;
    cb_insert_bulk_ex(cb_ptr, items, count, &inserted);
    return inserted;
}

/* Use memcpy for block operations larger than this threshold */
#ifndef CB_MEMCPY_THRESHOLD
    #define CB_MEMCPY_THRESHOLD 8
#endif

cb_result_t cb_insert_bulk_ex(cb *cb_ptr, const CbItem *items, CbIndex count, CbIndex *inserted) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!items && count > 0) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!inserted) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (cb_ptr->size == 0) {
        *inserted = 0;
        return CB_ERROR_INVALID_SIZE;
    }
    
    if (count == 0) {
        *inserted = 0;
        return CB_ERROR_INVALID_COUNT;
    }
    
    /* For large blocks, use memcpy for better performance (except in mode 2 which has no barriers) */
#if CB_PERFORMANCE_MODE < 2
    if (count >= CB_MEMCPY_THRESHOLD && count <= cb_ptr->size) {
        CbIndex current_in = CB_ATOMIC_LOAD_IN(cb_ptr);
        CbIndex current_out = CB_ATOMIC_LOAD_OUT(cb_ptr);
        /* Order the read of the consumer's index before writing the slots it released */
        CB_PERF_MEMORY_BARRIER();
        CbIndex free_space;
        
        if (current_in >= current_out) {
            free_space = (cb_ptr->size - 1) - (current_in - current_out);
        } else {
            free_space = current_out - current_in - 1;
        }
        
        if (free_space >= count) {
            /* Fast path: enough space, copy data without index addition overflow */
            CbIndex tail = cb_ptr->size - current_in;
            CbIndex next_in;
            
            if (count <= tail) {
                /* Single contiguous copy */
                memcpy(&cb_ptr->buf[current_in], items, count * sizeof(CbItem));
                next_in = (count == tail) ? 0 : (current_in + count);
            } else {
                /* Wrap-around copy */
                memcpy(&cb_ptr->buf[current_in], items, tail * sizeof(CbItem));
                memcpy(&cb_ptr->buf[0], &items[tail], (count - tail) * sizeof(CbItem));
                next_in = count - tail;
            }
            
            /* Update index atomically */
            CB_PERF_MEMORY_BARRIER();
            CB_ATOMIC_STORE_IN(cb_ptr, next_in);
            
            #if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
            cb_update_stats_n(cb_ptr, cb_dataSize(cb_ptr), true, true, count);
            #endif
            
            *inserted = count;
            return CB_SUCCESS;
        }
        
        /* Not enough space, fall through to element-by-element */
        /* Overwrite check happens in element-by-element loop */
    }
#endif
    
    *inserted = 0;
    bool overwrite_enabled = CB_ATOMIC_LOAD_OW(cb_ptr);
    cb_result_t last_error = CB_SUCCESS;
    
    while (*inserted < count) {
        cb_result_t result = cb_insert_ex(cb_ptr, items[*inserted]);
        
        if (result == CB_SUCCESS) {
            (*inserted)++;
            CB_PERF_MEMORY_BARRIER();
        } else if (result == CB_ERROR_BUFFER_FULL && !overwrite_enabled) {
            last_error = CB_ERROR_BUFFER_FULL;
            break;
        } else {
            last_error = result;
            break;
        }
    }
    
    return (*inserted > 0) ? CB_SUCCESS : last_error;
}

CbIndex cb_remove_bulk(cb *cb_ptr, CbItem *items, CbIndex count) {
    CbIndex removed = 0;
    cb_remove_bulk_ex(cb_ptr, items, count, &removed);
    return removed;
}

cb_result_t cb_remove_bulk_ex(cb *cb_ptr, CbItem *items, CbIndex count, CbIndex *removed) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!items && count > 0) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!removed) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (cb_ptr->size == 0) {
        *removed = 0;
        return CB_ERROR_INVALID_SIZE;
    }
    
    if (count == 0) {
        *removed = 0;
        return CB_ERROR_INVALID_COUNT;
    }
    
    /* For large blocks, use memcpy for better performance (except in mode 2 which has no barriers) */
#if CB_PERFORMANCE_MODE < 2
    if (count >= CB_MEMCPY_THRESHOLD) {
        CbIndex current_out = CB_ATOMIC_LOAD_OUT(cb_ptr);
        CbIndex current_in = CB_ATOMIC_LOAD_IN(cb_ptr);
        CB_PERF_MEMORY_BARRIER();
        CbIndex data_size;
        
        if (current_in >= current_out) {
            data_size = current_in - current_out;
        } else {
            data_size = cb_ptr->size - current_out + current_in;
        }
        
        if (data_size >= count) {
            /* Fast path: enough data, copy items without index addition overflow */
            CbIndex tail = cb_ptr->size - current_out;
            CbIndex next_out;
            
            if (count <= tail) {
                /* Single contiguous copy */
                memcpy(items, &cb_ptr->buf[current_out], count * sizeof(CbItem));
                next_out = (count == tail) ? 0 : (current_out + count);
            } else {
                /* Wrap-around copy */
                memcpy(items, &cb_ptr->buf[current_out], tail * sizeof(CbItem));
                memcpy(&items[tail], &cb_ptr->buf[0], (count - tail) * sizeof(CbItem));
                next_out = count - tail;
            }
            
            /* Update index atomically */
            CB_PERF_MEMORY_BARRIER();
            CB_ATOMIC_STORE_OUT(cb_ptr, next_out);
            
            #if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
            cb_update_stats_n(cb_ptr, cb_dataSize(cb_ptr), false, true, count);
            #endif
            
            *removed = count;
            return CB_SUCCESS;
        }
        
        /* Not enough data, fall through to element-by-element */
    }
#endif
    
    *removed = 0;
    cb_result_t last_error = CB_SUCCESS;
    
    while (*removed < count) {
        cb_result_t result = cb_remove_ex(cb_ptr, &items[*removed]);
        
        if (result == CB_SUCCESS) {
            (*removed)++;
            CB_PERF_MEMORY_BARRIER();
        } else if (result == CB_ERROR_BUFFER_EMPTY) {
            last_error = CB_ERROR_BUFFER_EMPTY;
            break;
        } else {
            last_error = result;
            break;
        }
    }
    
    return (*removed > 0) ? CB_SUCCESS : last_error;
}

void cb_set_overwrite(cb *cb_ptr, bool enable) {
    cb_set_overwrite_ex(cb_ptr, enable);
}

cb_result_t cb_set_overwrite_ex(cb *cb_ptr, bool enable) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    CB_PERF_MEMORY_BARRIER();
    CB_ATOMIC_STORE_OW(cb_ptr, enable ? 1 : 0);
    return CB_SUCCESS;
}

bool cb_get_overwrite(const cb *cb_ptr) {
    bool enabled = false;
    cb_get_overwrite_ex(cb_ptr, &enabled);
    return enabled;
}

cb_result_t cb_get_overwrite_ex(const cb *cb_ptr, bool *enabled) {
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!enabled) {
        return CB_ERROR_NULL_POINTER;
    }
    
    *enabled = (CB_ATOMIC_LOAD_OW(cb_ptr) != 0);
    return CB_SUCCESS;
}

const char* cb_error_string(cb_result_t error) {
    switch (error) {
        case CB_SUCCESS:
            return "Success";
        case CB_ERROR_NULL_POINTER:
            return "Null pointer argument";
        case CB_ERROR_INVALID_SIZE:
            return "Invalid buffer size";
        case CB_ERROR_BUFFER_FULL:
            return "Buffer is full";
        case CB_ERROR_BUFFER_EMPTY:
            return "Buffer is empty";
        case CB_ERROR_INVALID_OFFSET:
            return "Invalid offset";
        case CB_ERROR_INVALID_COUNT:
            return "Invalid count parameter";
        case CB_ERROR_BUFFER_CORRUPTED:
            return "Buffer integrity check failed";
        case CB_ERROR_TIMEOUT:
            return "Operation timed out";
        case CB_ERROR_INVALID_PARAMETER:
            return "Invalid parameter value";
        case CB_ERROR_NOT_SUPPORTED:
            return "Operation not supported";
        default:
            return "Unknown error";
    }
}

/* Millisecond sleep backend for timeout operations.
 * Built-in backends exist for CB_SLEEP_MS, Windows, POSIX, and Zephyr; on bare-metal
 * targets without an OS, the application must supply CB_SLEEP_MS or cb_set_sleep_fn().
 * Without a sleep function, non-zero timeout waits fail with CB_ERROR_NOT_SUPPORTED
 * instead of spinning through a no-op loop and returning at once. */
#if defined(CB_SLEEP_MS)
static void cb_platform_sleep_ms(uint32_t ms) {
    CB_SLEEP_MS(ms);
}
#define CB_HAS_PLATFORM_SLEEP 1
#elif defined(_WIN32) || defined(_WIN64)
static void cb_platform_sleep_ms(uint32_t ms) {
    Sleep((DWORD)ms);
}
#define CB_HAS_PLATFORM_SLEEP 1
#elif defined(__APPLE__) || defined(__unix__) || defined(__linux__) || defined(__gnu_linux__) || \
      defined(__QNX__) || defined(__VXWORKS__)
static void cb_platform_sleep_ms(uint32_t ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000U);
    ts.tv_nsec = (long)((ms % 1000U) * 1000000UL);
    nanosleep(&ts, NULL);
}
#define CB_HAS_PLATFORM_SLEEP 1
#elif defined(CB_HAS_ZEPHYR_SLEEP)
static void cb_platform_sleep_ms(uint32_t ms) {
    k_msleep((int32_t)ms);
}
#define CB_HAS_PLATFORM_SLEEP 1
#else
#define CB_HAS_PLATFORM_SLEEP 0
#endif

#if CB_HAS_PLATFORM_SLEEP
static cb_sleep_fn_t cb_active_sleep_fn = cb_platform_sleep_ms;
#else
static cb_sleep_fn_t cb_active_sleep_fn = NULL;
#endif

void cb_set_sleep_fn(cb_sleep_fn_t fn) {
    cb_active_sleep_fn = fn;
}

cb_sleep_fn_t cb_get_sleep_fn(void) {
    return cb_active_sleep_fn;
}

bool cb_insert_timeout(cb *const cb_ptr, CbItem const item, uint32_t timeout_ms) {
    cb_result_t result;
    uint32_t elapsed_ms = 0;
    const uint32_t sleep_interval_ms = 1; /* 1ms sleep interval */
    cb_sleep_fn_t sleep_fn;
    
    /* Try immediate insert first */
    result = cb_insert_ex(cb_ptr, item);
    if (result == CB_SUCCESS) {
        return true;
    }
    
    /* If timeout is 0 or not a buffer full error, return immediately */
    if (timeout_ms == CB_NO_WAIT || result != CB_ERROR_BUFFER_FULL) {
        return false;
    }
    
    sleep_fn = cb_active_sleep_fn;
    if (!sleep_fn) {
        CB_SET_ERROR(cb_ptr, CB_ERROR_NOT_SUPPORTED, __func__, "timeout_ms", __LINE__);
        return false;
    }
    
    /* Keep trying until timeout */
    while (elapsed_ms < timeout_ms) {
        sleep_fn(sleep_interval_ms);
        elapsed_ms += sleep_interval_ms;
        
        result = cb_insert_ex(cb_ptr, item);
        if (result == CB_SUCCESS) {
            return true;
        }
        
        if (result != CB_ERROR_BUFFER_FULL) {
            return false;
        }
    }
    
    /* Timeout occurred */
    CB_SET_ERROR(cb_ptr, CB_ERROR_TIMEOUT, __func__, "timeout_ms", __LINE__);
    return false;
}

bool cb_remove_timeout(cb *const cb_ptr, CbItem *itemOut, uint32_t timeout_ms) {
    cb_result_t result;
    uint32_t elapsed_ms = 0;
    const uint32_t sleep_interval_ms = 1; /* 1ms sleep interval */
    cb_sleep_fn_t sleep_fn;
    
    /* Try immediate remove first */
    result = cb_remove_ex(cb_ptr, itemOut);
    if (result == CB_SUCCESS) {
        return true;
    }
    
    /* If timeout is 0 or not a buffer empty error, return immediately */
    if (timeout_ms == CB_NO_WAIT || result != CB_ERROR_BUFFER_EMPTY) {
        return false;
    }
    
    sleep_fn = cb_active_sleep_fn;
    if (!sleep_fn) {
        CB_SET_ERROR(cb_ptr, CB_ERROR_NOT_SUPPORTED, __func__, "timeout_ms", __LINE__);
        return false;
    }
    
    /* Keep trying until timeout */
    while (elapsed_ms < timeout_ms) {
        sleep_fn(sleep_interval_ms);
        elapsed_ms += sleep_interval_ms;
        
        result = cb_remove_ex(cb_ptr, itemOut);
        if (result == CB_SUCCESS) {
            return true;
        }
        
        if (result != CB_ERROR_BUFFER_EMPTY) {
            return false;
        }
    }
    
    /* Timeout occurred */
    CB_SET_ERROR(cb_ptr, CB_ERROR_TIMEOUT, __func__, "timeout_ms", __LINE__);
    return false;
}

cb_result_t cb_insert_timeout_ex(cb *const cb_ptr, CbItem const item, uint32_t timeout_ms) {
    cb_result_t result;
    uint32_t elapsed_ms = 0;
    const uint32_t sleep_interval_ms = 1; /* 1ms sleep interval */
    cb_sleep_fn_t sleep_fn;
    
    /* Validate parameters */
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    /* Try immediate insert first */
    result = cb_insert_ex(cb_ptr, item);
    if (result == CB_SUCCESS || timeout_ms == CB_NO_WAIT || result != CB_ERROR_BUFFER_FULL) {
        return result;
    }
    
    sleep_fn = cb_active_sleep_fn;
    if (!sleep_fn) {
        CB_SET_ERROR(cb_ptr, CB_ERROR_NOT_SUPPORTED, __func__, "timeout_ms", __LINE__);
        return CB_ERROR_NOT_SUPPORTED;
    }
    
    /* Keep trying until timeout */
    while (elapsed_ms < timeout_ms) {
        sleep_fn(sleep_interval_ms);
        elapsed_ms += sleep_interval_ms;
        
        result = cb_insert_ex(cb_ptr, item);
        if (result == CB_SUCCESS || result != CB_ERROR_BUFFER_FULL) {
            return result;
        }
    }
    
    /* Timeout occurred */
    CB_SET_ERROR(cb_ptr, CB_ERROR_TIMEOUT, __func__, "timeout_ms", __LINE__);
    return CB_ERROR_TIMEOUT;
}

cb_result_t cb_remove_timeout_ex(cb *const cb_ptr, CbItem *itemOut, uint32_t timeout_ms) {
    cb_result_t result;
    uint32_t elapsed_ms = 0;
    const uint32_t sleep_interval_ms = 1; /* 1ms sleep interval */
    cb_sleep_fn_t sleep_fn;
    
    /* Validate parameters */
    if (!cb_ptr) {
        return CB_ERROR_NULL_POINTER;
    }
    
    if (!itemOut) {
        CB_SET_ERROR(cb_ptr, CB_ERROR_NULL_POINTER, __func__, "itemOut", __LINE__);
        return CB_ERROR_NULL_POINTER;
    }
    
    /* Try immediate remove first */
    result = cb_remove_ex(cb_ptr, itemOut);
    if (result == CB_SUCCESS || timeout_ms == CB_NO_WAIT || result != CB_ERROR_BUFFER_EMPTY) {
        return result;
    }
    
    sleep_fn = cb_active_sleep_fn;
    if (!sleep_fn) {
        CB_SET_ERROR(cb_ptr, CB_ERROR_NOT_SUPPORTED, __func__, "timeout_ms", __LINE__);
        return CB_ERROR_NOT_SUPPORTED;
    }
    
    /* Keep trying until timeout */
    while (elapsed_ms < timeout_ms) {
        sleep_fn(sleep_interval_ms);
        elapsed_ms += sleep_interval_ms;
        
        result = cb_remove_ex(cb_ptr, itemOut);
        if (result == CB_SUCCESS || result != CB_ERROR_BUFFER_EMPTY) {
            return result;
        }
    }
    
    /* Timeout occurred */
    CB_SET_ERROR(cb_ptr, CB_ERROR_TIMEOUT, __func__, "timeout_ms", __LINE__);
    return CB_ERROR_TIMEOUT;
}

cb_error_info_t cb_get_last_error(const cb *cb_ptr) {
    static const cb_error_info_t empty_error = {
        .code = CB_SUCCESS,
        .function = NULL,
        .parameter = NULL,
        .line = 0
    };
    
    if (!cb_ptr) {
        return empty_error;
    }
    
    return cb_ptr->last_error;
}

void cb_clear_error(cb *cb_ptr) {
    if (!cb_ptr) {
        return;
    }
    
    cb_ptr->last_error.code = CB_SUCCESS;
    cb_ptr->last_error.function = NULL;
    cb_ptr->last_error.parameter = NULL;
    cb_ptr->last_error.line = 0;
}

void cb_reset_stats(cb *cb_ptr) {
#if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
    int idx = cb_find_or_register_buffer(cb_ptr);
    if (idx < 0) return;
    
    memset(&cb_stats[idx], 0, sizeof(cb_internal_stats_t));
#else
    (void)cb_ptr; /* Unused parameter */
#endif
}

cb_stats_t cb_get_stats(const cb *cb_ptr) {
    cb_stats_t stats = {0};
    
#if defined(CB_ENABLE_STATISTICS) && CB_ENABLE_STATISTICS
    int idx;
    
    if (!cb_ptr) {
        return stats;
    }
    
    /* Find the buffer in our registry */
    for (idx = 0; idx < cb_instance_count; idx++) {
        if (cb_instances[idx] == cb_ptr) {
            stats.peak_usage = cb_stats[idx].peak_usage;
            stats.total_inserts = cb_stats[idx].total_inserts;
            stats.total_removes = cb_stats[idx].total_removes;
            stats.overflow_count = cb_stats[idx].overflow_count;
            stats.underflow_count = cb_stats[idx].underflow_count;
            break;
        }
    }
#else
    (void)cb_ptr; /* Unused parameter */
#endif
    
    return stats;
}

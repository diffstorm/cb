#ifndef CB_ATOMIC_ACCESS_H
#define CB_ATOMIC_ACCESS_H

/**
   @file cb_atomic_access.h
   @brief Atomic load/store implementations for circular buffer indices
  
   @note Provides architecture-specific implementations for atomic memory operations
         with relaxed memory ordering (no synchronization, just atomicity guarantee)
 
   Memory Ordering:
     Uses relaxed memory ordering for maximum performance since:
       - Circular buffer indices are modified by only one thread each (producer/consumer)
       - Memory barriers are handled separately in cb_memorybarrier_detect.h
  
   Fallback Strategy:
     1. C11 standard atomics
     2. Compiler intrinsics (GCC, Clang, MSVC, IAR, etc)
     3. RTOS-specific atomics
     4. Architecture-specific inline assembly (GNU-compatible only)
     5. Volatile access (last resort)

   @date 2025-07-16
   @version 1.2
   @author Eray Ozturk | erayozturk1@gmail.com
   @url github.com/diffstorm
   @license MIT License
 */

/* ======================== C11 Standard Atomics ======================== */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_ATOMICS__)
    #include <stdatomic.h>
    /* ptr must point to an _Atomic object (the cb indices are declared _Atomic in this mode) */
    #define CB_ATOMIC_LOAD(ptr) atomic_load_explicit((ptr), memory_order_relaxed)
    #define CB_ATOMIC_STORE(ptr, val) atomic_store_explicit((ptr), (val), memory_order_relaxed)

/* ====================== GCC/Clang Intrinsics ========================= */
#elif defined(__GNUC__) || defined(__clang__)
    #define CB_ATOMIC_LOAD(ptr) __atomic_load_n((ptr), __ATOMIC_RELAXED)
    #define CB_ATOMIC_STORE(ptr, val) __atomic_store_n((ptr), (val), __ATOMIC_RELAXED)

/* ========================== MSVC Intrinsics =========================== */
#elif defined(_MSC_VER)
    #include <intrin.h>
    #if defined(_M_IX86) || defined(_M_X64)
        #define CB_ATOMIC_LOAD(ptr) (*(ptr))
        #define CB_ATOMIC_STORE(ptr, val) (*(ptr) = (val))
    #elif defined(_M_ARM) || defined(_M_ARM64)
        /* Pick the access width from the object size (index may be 8-, 16-, 32-, or 64-bit) */
        #define CB_ATOMIC_LOAD(ptr) \
            ((sizeof(*(ptr)) == 8) \
                ? (uint64_t)__iso_volatile_load64((volatile const __int64*)(ptr)) \
                : (sizeof(*(ptr)) == 4) \
                    ? (uint64_t)(uint32_t)__iso_volatile_load32((volatile const __int32*)(ptr)) \
                    : (sizeof(*(ptr)) == 2) \
                        ? (uint64_t)(uint16_t)__iso_volatile_load16((volatile const __int16*)(ptr)) \
                        : (uint64_t)(uint8_t)__iso_volatile_load8((volatile const __int8*)(ptr)))
        #define CB_ATOMIC_STORE(ptr, val) \
            ((sizeof(*(ptr)) == 8) \
                ? __iso_volatile_store64((volatile __int64*)(ptr), (__int64)(val)) \
                : (sizeof(*(ptr)) == 4) \
                    ? __iso_volatile_store32((volatile __int32*)(ptr), (__int32)(val)) \
                    : (sizeof(*(ptr)) == 2) \
                        ? __iso_volatile_store16((volatile __int16*)(ptr), (__int16)(val)) \
                        : __iso_volatile_store8((volatile __int8*)(ptr), (__int8)(val)))
    #else
        #define CB_ATOMIC_LOAD(ptr) (*(ptr))
        #define CB_ATOMIC_STORE(ptr, val) (*(ptr) = (val))
    #endif

/* ========================= IAR Compiler ============================== */
#elif defined(__IAR_SYSTEMS_ICC__)
    #include <intrinsics.h>
    #if defined(__ATOMIC_SUPPORT__)
        #define CB_ATOMIC_LOAD(ptr) __iar_Atom_load_n((ptr), __ATOMIC_RELAXED)
        #define CB_ATOMIC_STORE(ptr, val) __iar_Atom_store_n((ptr), (val), __ATOMIC_RELAXED)
    #else
        /* Fallback to volatile access preserving the pointed-to object's width */
        #define CB_ATOMIC_LOAD(ptr) (*(ptr))
        #define CB_ATOMIC_STORE(ptr, val) ((void)(*(ptr) = (val)))
    #endif

/* ====================== RTOS-Specific Atomics ======================== */
#elif defined(CONFIG_ZEPHYR) || defined(__ZEPHYR__)
    #if defined(__has_include)
        #if __has_include(<zephyr/sys/atomic.h>) && \
            (defined(CONFIG_ATOMIC_OPERATIONS_BUILTIN) || \
             defined(CONFIG_ATOMIC_OPERATIONS_ARCH) || \
             defined(CONFIG_ATOMIC_OPERATIONS_C))
            #include <zephyr/sys/atomic.h>
            #define CB_ATOMIC_LOAD(ptr) atomic_get((const atomic_t*)(ptr))
            #define CB_ATOMIC_STORE(ptr, val) ((void)atomic_set((atomic_t*)(ptr), (atomic_val_t)(val)))
        #elif !__has_include(<zephyr/sys/atomic.h>) && __has_include(<sys/atomic.h>)
            #include <sys/atomic.h>
            #define CB_ATOMIC_LOAD(ptr) atomic_get((const atomic_t*)(ptr))
            #define CB_ATOMIC_STORE(ptr, val) ((void)atomic_set((atomic_t*)(ptr), (atomic_val_t)(val)))
        #endif
    #else
        #include <zephyr/sys/atomic.h>
        #define CB_ATOMIC_LOAD(ptr) atomic_get((const atomic_t*)(ptr))
        #define CB_ATOMIC_STORE(ptr, val) ((void)atomic_set((atomic_t*)(ptr), (atomic_val_t)(val)))
    #endif

#elif defined(__VXWORKS__)
    #include <vxAtomicLib.h>
    #define CB_ATOMIC_LOAD(ptr) vxAtomicRead((vx_atomic_t*)(ptr))
    #define CB_ATOMIC_STORE(ptr, val) vxAtomicSet((vx_atomic_t*)(ptr), (val))

#elif defined(OS_EMBOS_H) || defined(USE_EMBOS)  /* SEGGER embOS */
    #if !defined(OS_EMBOS_H)
        #include <RTOS.h>
    #endif
    #define CB_ATOMIC_LOAD(ptr) OS_GetAtomic((OS_ATOMIC*)(ptr))
    #define CB_ATOMIC_STORE(ptr, val) OS_SetAtomic((OS_ATOMIC*)(ptr), (val))

/* ================== Architecture-Specific Assembly =================== */
/* Only for GNU-compatible compilers that support statement expressions */
#elif (defined(__GNUC__) || defined(__clang__)) && !defined(__cplusplus)
    #if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || \
        defined(__ARM_ARCH_8M_MAIN__) || defined(__aarch64__)
        /* ARM: LDA/STL instructions provide atomicity */
        #define CB_ATOMIC_LOAD(ptr) ({ \
            uintptr_t val; \
            __asm__ volatile("lda %0, [%1]" : "=r"(val) : "r"(ptr) : "memory"); \
            val; \
        })
        #define CB_ATOMIC_STORE(ptr, val) \
            __asm__ volatile("stl %0, [%1]" :: "r"(val), "r"(ptr) : "memory")

    #elif defined(__riscv)
        /* RISC-V: Atomic extension (A) instructions */
        #if __riscv_xlen == 32
            #define CB_ATOMIC_LOAD(ptr) ({ \
                uint32_t val; \
                __asm__ volatile("amoadd.w zero, zero, %0" : "=r"(val) : "r"(ptr) : "memory"); \
                val; \
            })
            #define CB_ATOMIC_STORE(ptr, val) \
                __asm__ volatile("amoswap.w zero, %0, %1" :: "r"(val), "r"(ptr) : "memory")
        #else
            #define CB_ATOMIC_LOAD(ptr) ({ \
                uint64_t val; \
                __asm__ volatile("amoadd.d zero, zero, %0" : "=r"(val) : "r"(ptr) : "memory"); \
                val; \
            })
            #define CB_ATOMIC_STORE(ptr, val) \
                __asm__ volatile("amoswap.d zero, %0, %1" :: "r"(val), "r"(ptr) : "memory")
        #endif

    #elif defined(__xtensa__) || defined(ESP_PLATFORM)
        /* Xtensa (ESP32): MEMW instruction ensures completion */
        #define CB_ATOMIC_LOAD(ptr) ({ \
            uint32_t val; \
            __asm__ volatile("memw\n l32i %0, %1, 0" : "=r"(val) : "r"(ptr) : "memory"); \
            val; \
        })
        #define CB_ATOMIC_STORE(ptr, val) \
            __asm__ volatile("memw\n s32i %0, %1, 0" :: "r"(val), "r"(ptr) : "memory")
    #endif
#endif

/* ====================== Fallback Implementations ====================== */
#if !defined(CB_ATOMIC_LOAD) || !defined(CB_ATOMIC_STORE)
    /* Generic fallback - preserve the pointed-to volatile field's exact width */
    #define CB_ATOMIC_LOAD(ptr) (*(ptr))
    #define CB_ATOMIC_STORE(ptr, val) ((void)(*(ptr) = (val)))
    
    #if !defined(__cplusplus)
        #warning "Using volatile fallback for atomic operations - verify platform atomicity"
    #endif
#endif

#endif /* CB_ATOMIC_ACCESS_H */
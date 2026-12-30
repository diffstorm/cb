#ifndef CB_ATOMICINDEX_DETECT_H
#define CB_ATOMICINDEX_DETECT_H

/**
   @file cb_atomicindex_detect.h
   @brief Platform-specific atomic type selection for circular buffer indices
  
   @note This header selects the optimal atomic type for circular buffer indices
         that meets these requirements:
         1. Naturally atomic on the target architecture
         2. Same size or smaller than CB_WORD_INDEX_TYPE
         3. Optimal for lock-free operation
  
   Detection priority:
   1. RTOS-specific atomic types
   2. Architecture-specific atomic guarantees
   3. Compiler-specific atomic implementations
   4. Size-based fallbacks

   @note The selection must NOT depend on the language (C vs C++), on C11 atomics
         support, or on header include guards (such as FREERTOS_H, TX_VERSION_ID,
         OS_EMBOS_H, OS_CFG_H, or CMSIS __CORTEX_M). Only compiler-predefined or
         build-wide macros may be tested here, so cb.c and every C/C++ translation
         unit always agree on sizeof(cb). When C11 atomics are available, cb.h wraps
         this type in _Atomic() and checks at compile time that size/alignment match.

   @date 2025-07-16
   @version 1.2
   @author Eray Ozturk | erayozturk1@gmail.com
   @url github.com/diffstorm
   @license MIT License
 */

#ifndef CB_ATOMIC_INDEX_TYPE

/* ========================= RTOS-SPECIFIC TYPES ======================== */
#if defined(CONFIG_ZEPHYR) || defined(__ZEPHYR__)
    #if defined(__has_include)
        #if __has_include(<zephyr/sys/atomic_types.h>)
            #include <zephyr/sys/atomic_types.h>
        #elif __has_include(<zephyr/sys/atomic.h>)
            #include <zephyr/sys/atomic.h>
        #else
            #include <sys/atomic.h>
        #endif
    #else
        #include <zephyr/sys/atomic.h>
    #endif
    #define CB_ATOMIC_INDEX_TYPE atomic_t

#elif defined(__VXWORKS__)
    #include <vxAtomicLib.h>
    #define CB_ATOMIC_INDEX_TYPE vx_atomic_t

/* ================== ARCHITECTURE-SPECIFIC ATOMICS ==================== */
#elif defined(__aarch64__) || defined(__ARM_ARCH_8A__)
    /* ARMv8-A guarantees atomic 32/64-bit aligned accesses */
    #define CB_ATOMIC_INDEX_TYPE uint32_t

#elif defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || \
      defined(__ARM_ARCH_8M_MAIN__) || defined(__ARM_ARCH_8_1M_MAIN__)
    /* Cortex-M3/M4/M7/M33/M55/M85: Atomic 32-bit */
    #define CB_ATOMIC_INDEX_TYPE uint32_t

#elif defined(__ARM_ARCH_6M__) || defined(__ARM_ARCH_8M_BASE__)
    /* Cortex-M0/M0+/M23: Atomic 16-bit (no hardware divider) */
    #define CB_ATOMIC_INDEX_TYPE uint16_t

#elif defined(__riscv)
    /* RISC-V: Atomic 32-bit for RV32, 64-bit for RV64 */
    #if __riscv_xlen == 64
        #define CB_ATOMIC_INDEX_TYPE uint64_t
    #else
        #define CB_ATOMIC_INDEX_TYPE uint32_t
    #endif

#elif defined(__xtensa__) || defined(ESP_PLATFORM)
    /* Xtensa (ESP32): Atomic 32-bit accesses */
    #define CB_ATOMIC_INDEX_TYPE uint32_t

#elif defined(__mips__)
    /* MIPS: Atomic 32-bit for O32, 64-bit for N64 */
    #if defined(_ABI64) || defined(__mips64)
        #define CB_ATOMIC_INDEX_TYPE uint64_t
    #else
        #define CB_ATOMIC_INDEX_TYPE uint32_t
    #endif

#elif defined(__AVR__)
    /* AVR: 8-bit atomic by default, 16-bit for modern AVRs */
    #if __AVR_ARCH__ >= 100 /* Modern AVR (AVRxt) */
        #define CB_ATOMIC_INDEX_TYPE uint16_t
    #else
        #define CB_ATOMIC_INDEX_TYPE uint8_t
    #endif

#elif defined(__MSP430__)
    /* MSP430: 16-bit atomic */
    #define CB_ATOMIC_INDEX_TYPE uint16_t

#elif defined(__TMS320C28X__) || defined(_TMS320C28X)
    /* TI C28x DSPs: 16-bit atomic */
    #define CB_ATOMIC_INDEX_TYPE uint16_t

/* ===================== OS-SPECIFIC IMPLEMENTATIONS ==================== */
#elif defined(__linux__) || defined(__gnu_linux__)
    #include <signal.h>
    #define CB_ATOMIC_INDEX_TYPE sig_atomic_t

#elif defined(_WIN32) || defined(_WIN64)
    #include <windows.h>
    #if defined(_WIN64)
        #define CB_ATOMIC_INDEX_TYPE LONG64
    #else
        #define CB_ATOMIC_INDEX_TYPE LONG
    #endif

#elif defined(__APPLE__)
    #include <libkern/OSAtomic.h>
    #define CB_ATOMIC_INDEX_TYPE int32_t

#elif defined(__QNX__)
    #include <sys/neutrino.h>
    #define CB_ATOMIC_INDEX_TYPE uintptr_t

/* ===================== COMPILER-SPECIFIC ATOMICS ===================== */
#elif defined(__IAR_SYSTEMS_ICC__)
    /* IAR Compiler */
    #if defined(__ATOMIC_SUPPORT__)
        #define CB_ATOMIC_INDEX_TYPE __iar_atomic_uintptr_t
    #else
        /* Fallback to largest atomic size */
        #if __INT_WIDTH__ >= 32
            #define CB_ATOMIC_INDEX_TYPE uint32_t
        #else
            #define CB_ATOMIC_INDEX_TYPE uint16_t
        #endif
    #endif

#elif defined(__GNUC__) || defined(__clang__)
    /* GCC/Clang: pointer-sized unsigned integer */
    #if defined(__SIZEOF_POINTER__)
        #if __SIZEOF_POINTER__ == 8
            #define CB_ATOMIC_INDEX_TYPE uint64_t
        #else
            #define CB_ATOMIC_INDEX_TYPE uint32_t
        #endif
    #else
        /* Conservative fallback */
        #define CB_ATOMIC_INDEX_TYPE unsigned int
    #endif

#elif defined(_MSC_VER)
    /* MSVC */
    #if defined(_WIN64)
        #define CB_ATOMIC_INDEX_TYPE uint64_t
    #else
        #define CB_ATOMIC_INDEX_TYPE uint32_t
    #endif

/* ===================== SIZE-BASED FALLBACKS ========================== */
#elif defined(UINTPTR_MAX)
    /* Size-based selection when no other info available */
    #if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFF
        #define CB_ATOMIC_INDEX_TYPE uint64_t
    #elif UINTPTR_MAX == 0xFFFFFFFF
        #define CB_ATOMIC_INDEX_TYPE uint32_t
    #elif UINTPTR_MAX == 0xFFFF
        #define CB_ATOMIC_INDEX_TYPE uint16_t
    #else
        #define CB_ATOMIC_INDEX_TYPE uint8_t
    #endif

/* ====================== GENERIC FALLBACK ============================= */
#else
    #define CB_ATOMIC_INDEX_TYPE CB_WORD_INDEX_TYPE
    #warning "Using word index type as atomic fallback - verify atomicity"
#endif

#endif /* CB_ATOMIC_INDEX_TYPE */

#endif /* CB_ATOMICINDEX_DETECT_H */
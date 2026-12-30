#ifndef ZEPHYR_INCLUDE_SYS_ATOMIC_H_
#define ZEPHYR_INCLUDE_SYS_ATOMIC_H_

#include <zephyr/sys/atomic_types.h>

/* Reproduces modern Zephyr's <zephyr/sys/atomic.h>, which errors when included
 * outside a configured Zephyr build (without CONFIG_ATOMIC_OPERATIONS_*). */
#if !defined(CONFIG_ATOMIC_OPERATIONS_BUILTIN) && \
    !defined(CONFIG_ATOMIC_OPERATIONS_ARCH) && \
    !defined(CONFIG_ATOMIC_OPERATIONS_C)
#error "CONFIG_ATOMIC_OPERATIONS_* not defined"
#endif

static inline atomic_val_t atomic_get(const atomic_t *target) {
    return *target;
}

static inline atomic_val_t atomic_set(atomic_t *target, atomic_val_t value) {
    atomic_val_t prev = *target;
    *target = value;
    return prev;
}

#endif /* ZEPHYR_INCLUDE_SYS_ATOMIC_H_ */

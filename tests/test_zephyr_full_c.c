#define CONFIG_ATOMIC_OPERATIONS_BUILTIN 1
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/barrier.h>
#include "cb.h"

bool cb_zephyr_c11_coexistence_check(void);

bool cb_zephyr_c11_coexistence_check(void) {
    CbItem storage[4] = {0};
    cb buf;
    if (cb_init_ex(&buf, storage, 4) != CB_SUCCESS) {
        return false;
    }
    if (!cb_insert(&buf, 42)) {
        return false;
    }
    CbItem out = 0;
    return cb_remove(&buf, &out) && (out == 42);
}

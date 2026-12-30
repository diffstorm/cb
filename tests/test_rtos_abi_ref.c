#include <stddef.h>
#include "cb.h"

size_t cb_ref_sizeof_cb(void);
size_t cb_ref_sizeof_atomic_index(void);

size_t cb_ref_sizeof_cb(void) {
    return sizeof(cb);
}

size_t cb_ref_sizeof_atomic_index(void) {
    return sizeof(CbAtomicIndex);
}

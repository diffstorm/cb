#ifndef ZEPHYR_INCLUDE_KERNEL_H_
#define ZEPHYR_INCLUDE_KERNEL_H_

/* Reproduces modern Zephyr's <zephyr/kernel.h>, which includes generated syscall
 * headers that do not exist when compiling against raw Zephyr headers alone. */
#include <zephyr/syscalls/kernel.h>

#endif /* ZEPHYR_INCLUDE_KERNEL_H_ */

# Circular Buffer (cb) Library [![Awesome](https://awesome.re/badge.svg)](https://github.com/diffstorm/cb)

[![Build Status](https://github.com/diffstorm/cb/actions/workflows/c-cpp.yml/badge.svg)](https://github.com/diffstorm/cb/actions)
[![License](https://img.shields.io/github/license/diffstorm/cb)](https://github.com/diffstorm/cb/blob/main/LICENSE)
[![Language](https://img.shields.io/github/languages/top/diffstorm/cb)](https://github.com/diffstorm/cb)
[![Code Coverage](https://codecov.io/gh/diffstorm/cb/branch/main/graph/badge.svg)](https://codecov.io/gh/diffstorm/cb)
![GitHub Stars](https://img.shields.io/github/stars/diffstorm/cb?style=social)
![Platforms](https://img.shields.io/badge/platforms-Linux%20|%20Windows%20|%20macOS%20|%20Embedded-lightgrey)
![Version](https://img.shields.io/badge/version-1.5-blue)

A lock-free circular buffer for embedded systems, real-time applications, and multi-threaded environments. This library provides a thread-safe ring buffer with ISR-safe operations and comprehensive error handling.

## Table of Contents

- [Features](#features)
- [Getting Started](#getting-started)
- [API Reference](#api-reference)
- [Usage Examples](#usage-examples)
- [Configuration Options](#configuration-options)
- [Platform Support](#platform-support)
- [Performance](#performance)
- [Support](#support)

## Features

- **Lock-free design**: Works safely with one producer and one consumer
- **Dual API**: Simple boolean returns or detailed error codes ([see API Reference](API_REFERENCE.md#api-design-philosophy))
- **Cross-platform**: Runs on Linux, Windows, macOS, and embedded systems
- **Zero dynamic memory**: Uses only static buffer allocation
- **ISR-safe**: Safe for interrupt service routines
- **Configurable performance modes**: Balance safety vs speed (default 0=balanced, 1=high-perf, 2=max-perf)
- **Thoroughly tested**: 37 tests with 100% pass rate
- **Bulk operations**: Efficiently transfer multiple items at once
- **Overwrite mode**: Optional automatic overwrite of oldest data (single-context or externally locked use only)
- **Peek functionality**: Read data without removing it
- **Buffer validation**: Integrity checks to detect corruption
- **Memory pool support**: Share memory across multiple buffers ([see src/cb_pool.h](src/cb_pool.h))
- **C++ template wrapper**: Type-safe C++ interface, `cbpp::CircularBuffer<T, N>` ([see src/cb.hpp](src/cb.hpp))
- **Static analysis support**: Compiler hints for static analyzers ([see src/cb.h](src/cb.h))

## Getting Started

### Prerequisites

- C compiler (GCC, Clang, MSVC, or embedded toolchain)
- CMake (>= 3.10; >= 3.14 to download GoogleTest automatically)
- GoogleTest (for running tests; downloaded automatically if not installed)

### Building

```bash
# Clone the repository
git clone https://github.com/diffstorm/cb.git
cd cb

# Create build directory
mkdir build && cd build

# Configure and build
cmake ..
make
```

### Demos

```bash
# Run lock-free demo
./demo

# Run mutex-protected demo
./demo_mutex

# Run bulk operations demo
./demo_bulk

# Run overwrite mode demo
./demo_overwrite

# Run enhanced error handling demo
./demo_enhanced

# Run statistics demo (requires -DCB_ENABLE_STATISTICS=ON)
./demo_stats

# Run timeout operations demo
./demo_timeout
```

### Tests

```bash
# Run basic tests
./tests/test_basic

# Run advanced tests
./tests/test_advanced

# Run error handling tests
./tests/test_error

# Run timeout functionality tests
./tests/test_timeout

# Run statistics tests (built only with -DCB_ENABLE_STATISTICS=ON)
./tests/test_stats
```

## API Reference

For detailed API documentation, please see the [API Reference](API_REFERENCE.md) file.

The library provides two complementary APIs:

### Simple API vs Detailed API

| Simple API | Detailed API |
|------------|--------------|
| Returns `true`/`false` | Returns specific error codes |
| Minimal overhead | Comprehensive error information |
| Good for embedded systems | Good for production systems |
| Best for prototyping | Best for safety-critical applications |

For guidance on when to use each API style, see the [API Design Philosophy](API_REFERENCE.md#api-design-philosophy) section in the API Reference.

### Core Functions Overview

The library provides functions in these categories:

- **Initialization**: Initialize buffer with static storage
- **Basic Operations**: Insert, remove, and peek operations
- **Bulk Operations**: Efficiently transfer multiple items at once
- **State Information**: Get buffer status and validate integrity
- **Overwrite Control**: Configure automatic overwrite behavior
- **Error Handling**: Get human-readable error messages

Each function has both a simple version (e.g., `cb_insert()`) and a detailed version with error codes (e.g., `cb_insert_ex()`).

See the [API Reference](API_REFERENCE.md) for complete function signatures and detailed documentation.

## Usage Examples

The following examples demonstrate basic usage patterns. For more advanced usage patterns including thread-safe producer-consumer scenarios, ISR-safe usage, and batch processing, see the [Usage Patterns](API_REFERENCE.md#usage-patterns) section in the API Reference.

### Simple Example

```c
#include "cb.h"

#define BUFFER_SIZE 128
CbItem storage[BUFFER_SIZE];
cb my_buffer;

// Initialize buffer
cb_init(&my_buffer, storage, BUFFER_SIZE);

// Producer: Add data
if (cb_insert(&my_buffer, sensor_reading)) {
    // Success
} else {
    // Buffer full
}

// Consumer: Get data
CbItem data;
if (cb_remove(&my_buffer, &data)) {
    process_data(data);
}
```

### Production Example

```c
#include "cb.h"

#define BUFFER_SIZE 128
CbItem storage[BUFFER_SIZE];
cb my_buffer;

// Initialize with error checking
cb_result_t result = cb_init_ex(&my_buffer, storage, BUFFER_SIZE);
if (result != CB_SUCCESS) {
    log_error("Buffer init failed: %s", cb_error_string(result));
    return -1;
}

// Producer with detailed error handling
result = cb_insert_ex(&my_buffer, sensor_reading);
switch (result) {
    case CB_SUCCESS:
        break;
    case CB_ERROR_BUFFER_FULL:
        // Drop the oldest item and retry. Overwrite mode moves the consumer's
        // index, so only do this when producer and consumer share a context
        // (or are externally locked) - see Thread Safety below.
        cb_set_overwrite(&my_buffer, true);
        cb_insert_ex(&my_buffer, sensor_reading);
        break;
    default:
        log_error("Insert failed: %s", cb_error_string(result));
        break;
}
```

## Thread Safety

The circular buffer is designed for single-producer, single-consumer scenarios:
- One thread/ISR can safely call insert functions
- Another thread/ISR can safely call remove functions
- Both can happen concurrently without locks

Exceptions:
- **`cb_reset()`** is not concurrent-safe: call it only while no other operation on the buffer is running.
- **Overwrite mode** is not safe with a concurrent consumer: when full, the producer advances the consumer's index. Use it only when producer and consumer run in the same thread/context, or lock both sides.
- **Statistics** (`CB_ENABLE_STATISTICS`, off by default) are not thread-safe; counts may be inaccurate under concurrent use.

For detailed thread safety guidelines and limitations, see the [Thread Safety Considerations](API_REFERENCE.md#thread-safety-considerations) section in the API Reference.

## Configuration Options

Compile-time options affect `cb.c` as well as `cb.h`, so define them **for the whole build** (via CMake options or compiler `-D` flags):

- **Item Type**: Customize with `-DCB_ITEM_TYPE=<type>` for the whole build (default `uint8_t`)
- **Memory Barriers**: Enable/disable with `-DCB_USE_MEMORY_BARRIERS=0` or `1`
- **Overwrite Mode**: Control at runtime with `cb_set_overwrite()`
- **Timeout Sleep Hook (Bare-Metal / RTOS)**: Register a millisecond delay with `cb_set_sleep_fn()` or `-DCB_SLEEP_MS=<fn>`
- **Statistics**: CMake option `CB_ENABLE_STATISTICS` (default `OFF`, not thread-safe)

See the [API Reference](API_REFERENCE.md) for detailed configuration information.

## Platform Support
- Linux, Windows, macOS
- Embedded systems (ARM Cortex, AVR, MSP430, RISC-V)
- RTOS environments (FreeRTOS, Zephyr, VxWorks)
- Multiple compilers (GCC, Clang, MSVC, IAR, Keil)

For platform-specific considerations, see the [Memory Barriers](API_REFERENCE.md#memory-barriers) and [Thread Safety Considerations](API_REFERENCE.md#thread-safety-considerations) sections in the API Reference.

## Performance

| Operation | x86 (ns) | ARM Cortex-M (ns) | RISC-V (ns) |
|-----------|----------|-------------------|-------------|
| Insert    | 15-25    | 40-60             | 50-80       |
| Remove    | 12-22    | 35-55             | 45-75       |
| Bulk (16) | 80-120   | 200-300           | 250-400     |

*Measured on 128-byte buffer, 3.2GHz x86, 72MHz ARM Cortex-M4, 100MHz RISC-V*

### Performance Modes

The library provides configurable performance modes:

| Mode | Barriers | Use Case | Safety |
|------|----------|----------|--------|
| 0 (default) | Full | Multi-core, RTOS | Full |
| 1 | Reduced | Single-core | High |
| 2 | None | Single-thread, power-of-2 | Limited |

**Usage:**
Pass `-DCB_PERFORMANCE_MODE=1` for the whole build so `cb.c` and all callers use the same mode.

For details, see the [Performance Considerations](API_REFERENCE.md#performance-considerations) section in the API Reference.

## :snowman: Author

Eray Öztürk ([@diffstorm](https://github.com/diffstorm))

## License

MIT License - see the [LICENSE](LICENSE) file for details.

## Contributing

Contributions welcome! Fork the repository, create a feature branch, and open a pull request.

## Support

For questions or issues, please [open an issue](https://github.com/diffstorm/cb/issues).

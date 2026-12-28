cmake_minimum_required(VERSION 3.10)
project(cb VERSION 1.5 LANGUAGES C CXX)

# Set C/C++ standards
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Configuration options
# Statistics are a debugging aid and are NOT thread-safe (producer and consumer
# update shared counters without synchronization), so they are off by default.
option(CB_ENABLE_STATISTICS "Enable statistics tracking in circular buffer (not thread-safe)" OFF)
set(CB_ITEM_TYPE "" CACHE STRING "Custom buffer item type for the whole build (default: uint8_t)")

# Add compile definitions based on options
if(CB_ENABLE_STATISTICS)
    add_compile_definitions(CB_ENABLE_STATISTICS=1)
else()
    add_compile_definitions(CB_ENABLE_STATISTICS=0)
endif()

# Compiler flags
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra")
endif()

# Main library
add_library(cb
    src/cb.c
    src/cb.h
    src/cb_wordsize_detect.h
    src/cb_atomicindex_detect.h
    src/cb_memorybarrier_detect.h
    src/cb_atomic_access.h
    src/cb_pool.c
)

target_include_directories(cb
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(CB_ITEM_TYPE)
    target_compile_definitions(cb PUBLIC CB_ITEM_TYPE=${CB_ITEM_TYPE})
endif()

# Demo programs
add_executable(demo_bulk demo/demo_bulk.c)
target_link_libraries(demo_bulk PRIVATE cb)

add_executable(demo_overwrite demo/demo_overwrite.c)
target_link_libraries(demo_overwrite PRIVATE cb)

add_executable(demo_enhanced demo/demo_enhanced.c)
target_link_libraries(demo_enhanced PRIVATE cb)

# These demos use pthreads / unistd.h and are only built on POSIX systems
if(UNIX)
    add_executable(demo demo/demo.c)
    target_link_libraries(demo PRIVATE cb pthread)

    add_executable(demo_mutex demo/demo_mutex.c)
    target_link_libraries(demo_mutex PRIVATE cb pthread)

    add_executable(demo_stats demo/demo_stats.c)
    target_link_libraries(demo_stats PRIVATE cb)

    add_executable(demo_timeout demo/demo_timeout.c)
    target_link_libraries(demo_timeout PRIVATE cb pthread)
endif()

# Enable testing and add tests directory (optional)
option(CB_BUILD_TESTS "Build tests (requires GTest)" ON)
if(CB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

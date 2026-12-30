cmake_minimum_required(VERSION 3.10)

# Use an installed GoogleTest if available, otherwise download it.
find_package(GTest QUIET)
if(NOT GTest_FOUND)
    if(CMAKE_VERSION VERSION_LESS 3.14)
        message(FATAL_ERROR "GoogleTest not found. Install it, or use CMake >= 3.14 to download it automatically, or configure with -DCB_BUILD_TESTS=OFF.")
    endif()
    message(STATUS "GoogleTest not found - downloading v1.15.2")
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
    )
    # Match the project's MSVC runtime (/MD) and keep GoogleTest out of 'install'
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
endif()

# Target names differ between GoogleTest's own targets / newer FindGTest
# (GTest::gtest, GTest::gtest_main) and older FindGTest (GTest::GTest, GTest::Main).
if(TARGET GTest::gtest_main)
    set(CB_GTEST_LIBS GTest::gtest GTest::gtest_main)
else()
    set(CB_GTEST_LIBS GTest::GTest GTest::Main)
endif()

set(CB_TESTS test_basic test_advanced test_error test_timeout)
# Statistics tests only make sense when statistics are compiled in
if(CB_ENABLE_STATISTICS)
    list(APPEND CB_TESTS test_stats)
endif()

foreach(t ${CB_TESTS})
    add_executable(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE cb ${CB_GTEST_LIBS})
    add_test(NAME ${t} COMMAND ${t})
endforeach()

# Standalone builds testing narrow atomic index types (ATmega 8-bit, Cortex-M0/M0+/M23 16-bit)
# and build-wide CB_ITEM_TYPE=uint32_t across both cb.c and test translation units.
set(CB_LIB_SOURCES
    ${CMAKE_SOURCE_DIR}/src/cb.c
    ${CMAKE_SOURCE_DIR}/src/cb_pool.c
)

add_executable(test_index_8bit test_narrow_index.cpp ${CB_LIB_SOURCES})
target_include_directories(test_index_8bit PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_index_8bit PRIVATE CB_ATOMIC_INDEX_TYPE=uint8_t)
target_link_libraries(test_index_8bit PRIVATE ${CB_GTEST_LIBS})
add_test(NAME test_index_8bit COMMAND test_index_8bit)

add_executable(test_index_16bit test_narrow_index.cpp ${CB_LIB_SOURCES})
target_include_directories(test_index_16bit PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_index_16bit PRIVATE CB_ATOMIC_INDEX_TYPE=uint16_t)
target_link_libraries(test_index_16bit PRIVATE ${CB_GTEST_LIBS})
add_test(NAME test_index_16bit COMMAND test_index_16bit)

add_executable(test_item_type_u32 test_item_type.cpp ${CB_LIB_SOURCES})
target_include_directories(test_item_type_u32 PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_item_type_u32 PRIVATE CB_ITEM_TYPE=uint32_t)
target_link_libraries(test_item_type_u32 PRIVATE ${CB_GTEST_LIBS})
add_test(NAME test_item_type_u32 COMMAND test_item_type_u32)

# Verify struct layout matches between cb.c (no RTOS headers) and a caller that
# includes FreeRTOS (configUSE_16_BIT_TICKS=1), CMSIS, ThreadX, embOS, or uC/OS headers.
add_executable(test_rtos_abi test_rtos_abi.cpp test_rtos_abi_ref.c)
target_link_libraries(test_rtos_abi PRIVATE cb ${CB_GTEST_LIBS})
add_test(NAME test_rtos_abi COMMAND test_rtos_abi)

# Verify compilation against modern Zephyr headers (<zephyr/sys/...>) outside a full Zephyr project.
add_executable(test_zephyr_headers test_zephyr_headers.cpp test_zephyr_full_c.c ${CB_LIB_SOURCES})
target_include_directories(test_zephyr_headers PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/mock_zephyr_include
)
target_compile_definitions(test_zephyr_headers PRIVATE __ZEPHYR__=1 CONFIG_ZEPHYR=1)
target_link_libraries(test_zephyr_headers PRIVATE ${CB_GTEST_LIBS})
add_test(NAME test_zephyr_headers COMMAND test_zephyr_headers)

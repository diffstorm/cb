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

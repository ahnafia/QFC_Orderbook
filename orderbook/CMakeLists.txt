cmake_minimum_required(VERSION 3.14)
project(LowLatencyOrderbook VERSION 1.0.0 LANGUAGES CXX)

# C++17 required
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Compiler flags for performance
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -DNDEBUG -flto")
set(CMAKE_CXX_FLAGS_DEBUG "-g -O0 -Wall -Wextra -Wpedantic")

# Default to Release build
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

# Include directories
include_directories(${CMAKE_SOURCE_DIR}/include)

# Core library
add_library(orderbook_core STATIC
    src/orderbook.cpp
)

target_include_directories(orderbook_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# Server executable
add_executable(trading_server
    src/main.cpp
)

target_link_libraries(trading_server
    orderbook_core
    pthread
)

# Benchmark executable
add_executable(benchmark_runner
    examples/benchmark_runner.cpp
)

target_link_libraries(benchmark_runner
    orderbook_core
    pthread
)

# Example bot
add_executable(example_bot
    examples/example_bot.cpp
)

target_link_libraries(example_bot
    orderbook_core
    pthread
)

# Market maker bot
add_executable(market_maker_bot
    examples/market_maker.cpp
)

target_link_libraries(market_maker_bot
    orderbook_core
    pthread
)

# Unit tests
enable_testing()

add_executable(orderbook_tests
    tests/test_orderbook.cpp
)

target_link_libraries(orderbook_tests
    orderbook_core
    pthread
)

add_test(NAME OrderbookTests COMMAND orderbook_tests)

# Install targets
install(TARGETS orderbook_core trading_server
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
    RUNTIME DESTINATION bin
)

install(DIRECTORY include/
    DESTINATION include
    FILES_MATCHING PATTERN "*.hpp"
)

# Print configuration summary
message(STATUS "")
message(STATUS "=== Low Latency Orderbook Configuration ===")
message(STATUS "  Version:      ${PROJECT_VERSION}")
message(STATUS "  Build type:   ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++ Standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "  Compiler:     ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "")

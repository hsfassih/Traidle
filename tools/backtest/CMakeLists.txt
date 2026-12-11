cmake_minimum_required(VERSION 3.16)
project(traidle_backtest CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(Threads REQUIRED)

set(TRAIDLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(BACKTEST_SOURCES
    src/sha256.cpp
    src/timeframes.cpp
    src/inventory.cpp
    src/csv_reader.cpp
    src/history_store.cpp
    src/split.cpp
    src/replay.cpp
    src/run_report.cpp
    src/pipeline_visualization_stub.cpp
    "${TRAIDLE_ROOT}/src/utils/indicators.cpp"
    "${TRAIDLE_ROOT}/src/utils/candlesticks.cpp"
    "${TRAIDLE_ROOT}/src/utils/candle_builder.cpp"
    "${TRAIDLE_ROOT}/src/utils/pipeline_common.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/ny_time.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/swings.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/fair_value_gaps.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/break_of_structure.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/change_of_character.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/order_blocks.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/liquidity.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/previous_levels.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/kill_zones.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/premium_discount.cpp"
    "${TRAIDLE_ROOT}/src/smc-ict/smc_engine.cpp"
)

add_library(backtest_core STATIC ${BACKTEST_SOURCES})
target_include_directories(backtest_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${TRAIDLE_ROOT}/src"
)
target_link_libraries(backtest_core PUBLIC
    nlohmann_json::nlohmann_json
    Threads::Threads
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties("${TRAIDLE_ROOT}/src/utils/pipeline_common.cpp"
        PROPERTIES COMPILE_OPTIONS "-ffunction-sections;-fdata-sections")
    target_link_options(backtest_core INTERFACE "-Wl,--gc-sections")
endif()

add_executable(traidle_backtest main.cpp)
target_link_libraries(traidle_backtest PRIVATE backtest_core)

add_executable(backtest_replay_test tests/backtest_replay_test.cpp)
target_link_libraries(backtest_replay_test PRIVATE backtest_core)

enable_testing()
add_test(NAME backtest_replay_test COMMAND backtest_replay_test)
set_tests_properties(backtest_replay_test PROPERTIES
    WORKING_DIRECTORY "${TRAIDLE_ROOT}"
)

cmake_minimum_required(VERSION 3.16)
project(pump_monitor_server LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/W3 /EHsc)
else()
    add_compile_options(-Wall -Wextra -pthread)
endif()

include(FetchContent)

FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.14.1
)
FetchContent_MakeAvailable(spdlog)

FetchContent_Declare(
    prometheus_cpp
    GIT_REPOSITORY https://github.com/jupp0r/prometheus-cpp.git
    GIT_TAG v1.2.4
)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ENABLE_PULL ON CACHE BOOL "" FORCE)
set(ENABLE_PUSH OFF CACHE BOOL "" FORCE)
set(ENABLE_COMPRESSION OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(prometheus_cpp)

find_package(Threads REQUIRED)

set(UWS_DIR "${CMAKE_SOURCE_DIR}/third_party/uWebSockets" CACHE PATH "uWebSockets path")
set(CH_DIR "${CMAKE_SOURCE_DIR}/third_party/clickhouse-cpp" CACHE PATH "clickhouse-cpp path")
set(NLOHMANN_DIR "${CMAKE_SOURCE_DIR}/third_party/nlohmann" CACHE PATH "nlohmann json path")
set(MQTT_DIR "${CMAKE_SOURCE_DIR}/third_party/mqtt-cpp" CACHE PATH "mqtt-cpp path")

set(INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/backend/include
    ${NLOHMANN_DIR}/include
    ${UWS_DIR}/src
    ${UWS_DIR}/uSockets/src
    ${CH_DIR}/include
    ${CH_DIR}/contrib/cctz/include
)

set(SOURCE_FILES
    backend/src/main.cpp
    backend/src/ethercat_driver.cpp
    backend/src/fault_diagnoser.cpp
    backend/src/lifetime_predictor.cpp
    backend/src/alarm_agent.cpp
    backend/src/clickhouse_writer.cpp
    backend/src/ws_broadcast.cpp
    backend/src/health_scorer.cpp
    backend/src/adaptive_thresholder.cpp
    backend/src/transient_analyzer.cpp
    backend/src/knowledge_base.cpp
    backend/src/multi_pump_compare.cpp
    backend/src/spare_parts_linker.cpp
)

add_executable(pump_server ${SOURCE_FILES})

target_include_directories(pump_server PRIVATE ${INCLUDE_DIRS})

target_link_libraries(pump_server PRIVATE
    Threads::Threads
    spdlog::spdlog
    prometheus-cpp::pull
)

if(WIN32)
    target_link_libraries(pump_server PRIVATE ws2_32)
endif()

if(UNIX)
    target_link_libraries(pump_server PRIVATE ssl crypto)
endif()

file(COPY ${CMAKE_SOURCE_DIR}/backend/config/model_config.json
     DESTINATION ${CMAKE_BINARY_DIR}/config)

set(TEST_SOURCE_FILES
    tests/test_main.cpp
    tests/test_health_scorer.cpp
    tests/test_adaptive_thresholder.cpp
    tests/test_transient_analyzer.cpp
    tests/test_knowledge_base.cpp
    tests/test_multi_pump_compare.cpp
    tests/test_spare_parts_linker.cpp
    backend/src/health_scorer.cpp
    backend/src/adaptive_thresholder.cpp
    backend/src/transient_analyzer.cpp
    backend/src/knowledge_base.cpp
    backend/src/multi_pump_compare.cpp
    backend/src/spare_parts_linker.cpp
)

set(TEST_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/backend/include
    ${CMAKE_SOURCE_DIR}/tests
    ${NLOHMANN_DIR}/include
)

add_executable(pump_tests ${TEST_SOURCE_FILES})

target_include_directories(pump_tests PRIVATE ${TEST_INCLUDE_DIRS})

target_link_libraries(pump_tests PRIVATE
    Threads::Threads
    spdlog::spdlog
)

if(WIN32)
    target_link_libraries(pump_tests PRIVATE ws2_32)
endif()

if(UNIX)
    target_link_libraries(pump_tests PRIVATE ssl crypto)
endif()

enable_testing()
add_test(NAME pump_tests COMMAND pump_tests)

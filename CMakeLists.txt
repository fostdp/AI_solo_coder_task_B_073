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
)

add_executable(pump_server ${SOURCE_FILES})

target_include_directories(pump_server PRIVATE ${INCLUDE_DIRS})

target_link_libraries(pump_server PRIVATE
    Threads::Threads
)

if(WIN32)
    target_link_libraries(pump_server PRIVATE ws2_32)
endif()

if(UNIX)
    target_link_libraries(pump_server PRIVATE ssl crypto)
endif()

file(COPY ${CMAKE_SOURCE_DIR}/backend/config/model_config.json
     DESTINATION ${CMAKE_BINARY_DIR}/config)

cmake_minimum_required(VERSION 3.16)
project(distributed-sensor-gateway VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -O2")

find_package(Threads REQUIRED)

add_subdirectory(common)
add_subdirectory(protocol)
add_subdirectory(device_simulator)
add_subdirectory(gateway_server)
add_subdirectory(monitor)

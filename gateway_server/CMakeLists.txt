add_executable(gateway_server
    gateway_server.cpp
    main.cpp
)
target_link_libraries(gateway_server PRIVATE protocol Threads::Threads)

# Enable epoll on Linux; on macOS use kqueue; on Windows use IOCP stubs
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(gateway_server PRIVATE HAS_EPOLL)
endif()

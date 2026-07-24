add_executable(device_simulator
    virtual_device.cpp
    device_simulator.cpp
)
target_link_libraries(device_simulator PRIVATE protocol Threads::Threads)

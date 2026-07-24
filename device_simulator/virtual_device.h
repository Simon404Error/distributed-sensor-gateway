#pragma once
#include <cstdint>
#include <string>
#include <atomic>
#include <thread>
#include <random>
#include <vector>
#include "sensor_protocol.h"

struct DeviceConfig {
    uint32_t device_id;
    DeviceType dev_type;
    std::string gateway_host;
    uint16_t gateway_port;
    int min_interval_ms;  // minimum send interval
    int max_interval_ms;  // maximum send interval
};

struct DeviceStats {
    std::atomic<uint64_t> packets_sent{0};
    std::atomic<uint64_t> bytes_sent{0};
    std::atomic<uint64_t> send_errors{0};
    std::atomic<uint64_t> reconnect_count{0};
};

class VirtualDevice {
public:
    explicit VirtualDevice(const DeviceConfig& cfg);
    ~VirtualDevice();

    VirtualDevice(const VirtualDevice&) = delete;
    VirtualDevice& operator=(const VirtualDevice&) = delete;

    void start();
    void stop();
    void join();

    uint32_t id() const { return cfg_.device_id; }
    const DeviceStats& stats() const { return stats_; }
    bool is_running() const { return running_.load(); }

private:
    void run_loop();
    bool connect_to_gateway(int& sockfd);
    void send_sensor_data(int sockfd);
    void generate_payload(SensorType type, std::vector<uint8_t>& payload);
    SensorType pick_sensor_type();

    DeviceConfig cfg_;
    DeviceStats stats_;
    std::atomic<bool> running_{false};
    std::thread worker_;

    // Per-device random state for realistic sensor drift
    std::mt19937 rng_;
    float temp_base_;
    float hum_base_;
    float pres_base_;
};

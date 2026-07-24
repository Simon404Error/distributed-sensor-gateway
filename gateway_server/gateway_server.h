#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <thread>
#include <queue>
#include "sensor_protocol.h"

// Per-device session state
struct DeviceSession {
    int fd;
    uint32_t device_id;
    DeviceType dev_type;
    std::vector<uint8_t> recv_buf;
    uint64_t packets_received;
    uint64_t bytes_received;
    uint64_t crc_errors;
    uint64_t last_active_ts;
    SensorType last_sensor_type;
    float last_value;
};

// Aggregated sensor data point for the monitor
struct AggregatedSensorData {
    SensorType type;
    float min_val;
    float max_val;
    float avg_val;
    float latest_val;
    uint32_t sample_count;
    uint32_t timestamp;
};

// Global gateway statistics
struct GatewayStats {
    std::atomic<uint64_t> total_connections{0};
    std::atomic<uint64_t> active_connections{0};
    std::atomic<uint64_t> total_packets{0};
    std::atomic<uint64_t> total_bytes{0};
    std::atomic<uint64_t> crc_errors{0};
    std::atomic<uint64_t> protocol_errors{0};
    std::atomic<uint32_t> uptime_seconds{0};

    // Per-sensor-type aggregated data, protected by mutex
    std::mutex data_mutex;
    std::vector<AggregatedSensorData> sensor_aggregates;

    // Per-device session map
    std::mutex session_mutex;
    std::unordered_map<int, DeviceSession> sessions;
};

class GatewayServer {
public:
    GatewayServer(uint16_t tcp_port, uint16_t http_port);
    ~GatewayServer();

    GatewayServer(const GatewayServer&) = delete;
    GatewayServer& operator=(const GatewayServer&) = delete;

    void start();
    void stop();

    const GatewayStats& stats() const { return stats_; }

private:
    void tcp_event_loop();
    void http_event_loop();
    void stats_reporter_loop();
    void handle_new_connection(int listen_fd, int epoll_fd);
    void handle_client_data(int fd, int epoll_fd);
    void process_packet(int fd, const SensorPacketHeader& header,
                        const std::vector<uint8_t>& payload);
    void cleanup_connection(int fd, int epoll_fd);

    uint16_t tcp_port_;
    uint16_t http_port_;
    std::atomic<bool> running_{false};

    std::thread tcp_thread_;
    std::thread http_thread_;
    std::thread stats_thread_;

    GatewayStats stats_;

    // Rolling buffer for per-sensor recent values (for moving average)
    struct SensorWindow {
        static constexpr size_t WINDOW_SIZE = 100;
        float values[WINDOW_SIZE];
        size_t idx = 0;
        size_t count = 0;
        float sum = 0.0f;
        float min_val = 1e9f;
        float max_val = -1e9f;

        void push(float v) {
            if (count == WINDOW_SIZE) {
                sum -= values[idx];
            } else {
                count++;
            }
            values[idx] = v;
            sum += v;
            idx = (idx + 1) % WINDOW_SIZE;
            if (v < min_val) min_val = v;
            if (v > max_val) max_val = v;
        }

        float avg() const { return count > 0 ? sum / count : 0.0f; }
        float min_v() const { return count > 0 ? min_val : 0.0f; }
        float max_v() const { return count > 0 ? max_val : 0.0f; }

        void reset() {
            idx = 0; count = 0; sum = 0.0f;
            min_val = 1e9f; max_val = -1e9f;
        }
    };

    std::mutex window_mutex_;
    std::unordered_map<uint8_t, SensorWindow> sensor_windows_;
};

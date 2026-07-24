#include "virtual_device.h"
#include "logger.h"

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #pragma comment(lib, "ws2_32.lib")
    #define SOCKET_ERR SOCKET_ERROR
    #define close closesocket
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #define SOCKET_ERR -1
#endif

#include <cstring>
#include <chrono>

VirtualDevice::VirtualDevice(const DeviceConfig& cfg)
    : cfg_(cfg)
    , rng_(static_cast<uint32_t>(cfg.device_id * 12345 + std::time(nullptr)))
{
    // Each device gets slightly different baseline values to simulate
    // real-world sensor calibration variance
    std::uniform_real_distribution<float> temp_offset(-3.0f, 3.0f);
    std::uniform_real_distribution<float> hum_offset(-8.0f, 8.0f);
    std::uniform_real_distribution<float> pres_offset(-10.0f, 10.0f);

    temp_base_ = 25.0f + temp_offset(rng_);   // baseline ~22-28 C
    hum_base_  = 60.0f + hum_offset(rng_);    // baseline ~52-68 %
    pres_base_ = 1013.0f + pres_offset(rng_); // baseline ~1003-1023 hPa
}

VirtualDevice::~VirtualDevice() {
    stop();
    if (worker_.joinable()) worker_.join();
}

void VirtualDevice::start() {
    running_ = true;
    worker_ = std::thread(&VirtualDevice::run_loop, this);
}

void VirtualDevice::stop() {
    running_ = false;
}

void VirtualDevice::join() {
    if (worker_.joinable()) worker_.join();
}

void VirtualDevice::run_loop() {
    std::uniform_int_distribution<int> interval_dist(
        cfg_.min_interval_ms, cfg_.max_interval_ms);

    LOG_INFO("Device {} ({}) starting", cfg_.device_id,
             cfg_.dev_type == DeviceType::STM32 ? "STM32" : "ESP8266");

    int sockfd = -1;
    bool connected = false;

    while (running_) {
        if (!connected) {
            connected = connect_to_gateway(sockfd);
            if (!connected) {
                // Wait before retry
                std::this_thread::sleep_for(std::chrono::seconds(3));
                continue;
            }
            LOG_DEBUG("Device {} connected to gateway", cfg_.device_id);
        }

        try {
            send_sensor_data(sockfd);
        } catch (...) {
            stats_.send_errors++;
            close(sockfd);
            sockfd = -1;
            connected = false;
            stats_.reconnect_count++;
            continue;
        }

        // Random interval between sends
        int sleep_ms = interval_dist(rng_);
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }

    if (sockfd >= 0) close(sockfd);
    LOG_INFO("Device {} stopped", cfg_.device_id);
}

bool VirtualDevice::connect_to_gateway(int& sockfd) {
    sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd == SOCKET_ERR) return false;

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg_.gateway_port);
    inet_pton(AF_INET, cfg_.gateway_host.c_str(), &addr.sin_addr);

    // Set TCP_NODELAY for low-latency IoT traffic
    int flag = 1;
    setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY,
               reinterpret_cast<char*>(&flag), sizeof(flag));

    if (connect(sockfd, reinterpret_cast<struct sockaddr*>(&addr),
                sizeof(addr)) == SOCKET_ERR) {
        close(sockfd);
        sockfd = -1;
        return false;
    }

    return true;
}

void VirtualDevice::send_sensor_data(int sockfd) {
    SensorType type = pick_sensor_type();
    std::vector<uint8_t> payload;
    generate_payload(type, payload);

    uint32_t ts = static_cast<uint32_t>(std::time(nullptr));
    auto packet = serialize_packet(cfg_.device_id, cfg_.dev_type,
                                    type, payload.data(),
                                    static_cast<uint16_t>(payload.size()), ts);

    ssize_t sent = send(sockfd,
                        reinterpret_cast<const char*>(packet.data()),
                        packet.size(), 0);
    if (sent != static_cast<ssize_t>(packet.size())) {
        throw std::runtime_error("send failed");
    }

    stats_.packets_sent++;
    stats_.bytes_sent += sent;
}

SensorType VirtualDevice::pick_sensor_type() {
    // Weighted random: temperature most common, vibration least
    static const SensorType types[] = {
        SensorType::TEMPERATURE, SensorType::TEMPERATURE,
        SensorType::HUMIDITY,    SensorType::HUMIDITY,
        SensorType::PRESSURE,
        SensorType::GAS,
        SensorType::VIBRATION
    };
    std::uniform_int_distribution<int> dist(0, 6);
    return types[dist(rng_)];
}

void VirtualDevice::generate_payload(SensorType type, std::vector<uint8_t>& payload) {
    payload.clear();

    switch (type) {
        case SensorType::TEMPERATURE: {
            // Simulate diurnal temperature pattern + noise
            float hour_factor = std::sin(
                (std::time(nullptr) % 86400) / 86400.0f * 2.0f * 3.14159f);
            std::normal_distribution<float> noise(0.0f, 0.3f);
            float val = temp_base_ + hour_factor * 2.5f + noise(rng_);
            payload.resize(sizeof(float));
            memcpy(payload.data(), &val, sizeof(float));
            break;
        }
        case SensorType::HUMIDITY: {
            std::normal_distribution<float> noise(0.0f, 1.5f);
            float val = hum_base_ + noise(rng_);
            val = std::max(0.0f, std::min(100.0f, val));
            payload.resize(sizeof(float));
            memcpy(payload.data(), &val, sizeof(float));
            break;
        }
        case SensorType::PRESSURE: {
            std::normal_distribution<float> noise(0.0f, 1.0f);
            float val = pres_base_ + noise(rng_);
            payload.resize(sizeof(float));
            memcpy(payload.data(), &val, sizeof(float));
            break;
        }
        case SensorType::VIBRATION: {
            // 3-axis vibration: mostly near zero with occasional spikes
            std::normal_distribution<float> noise(0.0f, 0.05f);
            float data[3];
            data[0] = noise(rng_);
            data[1] = noise(rng_);
            data[2] = noise(rng_);
            // 5% chance of vibration spike
            std::uniform_real_distribution<float> spike(0.0f, 1.0f);
            if (spike(rng_) < 0.05f) {
                std::normal_distribution<float> spike_val(2.0f, 0.5f);
                data[0] += spike_val(rng_);
                data[1] += spike_val(rng_);
                data[2] += spike_val(rng_);
            }
            payload.resize(3 * sizeof(float));
            memcpy(payload.data(), data, sizeof(data));
            break;
        }
        case SensorType::GAS: {
            // CO2-like values in ppm, slow drift
            std::normal_distribution<float> noise(0.0f, 5.0f);
            float val = 420.0f + noise(rng_);
            val = std::max(300.0f, std::min(2000.0f, val));
            payload.resize(sizeof(float));
            memcpy(payload.data(), &val, sizeof(float));
            break;
        }
        default:
            break;
    }
}

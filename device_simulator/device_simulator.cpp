#include "virtual_device.h"
#include "logger.h"
#include <iostream>
#include <csignal>
#include <vector>
#include <memory>
#include <chrono>

// Global flag for graceful shutdown
static std::atomic<bool> g_running{true};
static std::vector<std::unique_ptr<VirtualDevice>> g_devices;

void signal_handler(int sig) {
    LOG_INFO("Received signal {}, shutting down...", sig);
    g_running = false;
}

void print_stats() {
    uint64_t total_packets = 0;
    uint64_t total_bytes = 0;
    uint64_t total_errors = 0;
    uint64_t total_reconnects = 0;
    int running_count = 0;

    for (auto& dev : g_devices) {
        total_packets += dev->stats().packets_sent.load();
        total_bytes += dev->stats().bytes_sent.load();
        total_errors += dev->stats().send_errors.load();
        total_reconnects += dev->stats().reconnect_count.load();
        if (dev->is_running()) running_count++;
    }

    double mb_sent = total_bytes / (1024.0 * 1024.0);
    LOG_INFO("Stats: {} running | {} packets | {:.2f} MB | {} errors | {} reconnects",
             running_count, total_packets, mb_sent, total_errors, total_reconnects);
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "Usage: device_simulator <gateway_port> [num_devices] [host]\n"
                  << "  gateway_port: TCP port of the gateway server\n"
                  << "  num_devices:  number of virtual devices (default 1000)\n"
                  << "  host:         gateway host (default 127.0.0.1)\n";
        return 1;
    }

    uint16_t port = static_cast<uint16_t>(std::stoi(argv[1]));
    int num_devices = (argc >= 3) ? std::stoi(argv[2]) : 1000;
    std::string host = (argc >= 4) ? argv[3] : "127.0.0.1";

    Logger::instance().set_level(LogLevel::INFO);

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    LOG_INFO("Starting {} virtual devices -> {}:{}", num_devices, host, port);

    // Pre-allocate devices
    g_devices.reserve(num_devices);

    std::mt19937 rng(42); // fixed seed for reproducibility
    std::uniform_int_distribution<int> type_dist(0, 1);

    // Create devices in batches to avoid overwhelming the gateway
    const int BATCH_SIZE = 50;
    const int BATCH_DELAY_MS = 200;

    for (int i = 1; i <= num_devices; ++i) {
        DeviceConfig cfg;
        cfg.device_id = i;
        cfg.dev_type = (type_dist(rng) == 0) ? DeviceType::STM32 : DeviceType::ESP8266;
        cfg.gateway_host = host;
        cfg.gateway_port = port;
        cfg.min_interval_ms = 1000;
        cfg.max_interval_ms = 5000;

        auto dev = std::make_unique<VirtualDevice>(cfg);
        dev->start();
        g_devices.push_back(std::move(dev));

        // Staggered start to avoid TCP SYN flood
        if (i % BATCH_SIZE == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(BATCH_DELAY_MS));
            LOG_INFO("Launched {}/{} devices", i, num_devices);
        }
    }

    LOG_INFO("All {} devices launched", num_devices);

    // Stats reporting loop
    while (g_running) {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        print_stats();
    }

    // Graceful shutdown
    LOG_INFO("Stopping all devices...");
    for (auto& dev : g_devices) {
        dev->stop();
    }
    for (auto& dev : g_devices) {
        dev->join();
    }

    print_stats();
    LOG_INFO("Device simulator exited");
    return 0;
}

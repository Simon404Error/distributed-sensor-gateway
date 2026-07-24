#include "gateway_server.h"
#include "logger.h"
#include <iostream>
#include <csignal>

static std::atomic<bool> g_running{true};

void signal_handler(int sig) {
    LOG_INFO("Signal {} received, shutting down...", sig);
    g_running = false;
}

int main(int argc, char* argv[]) {
    uint16_t tcp_port = 9000;
    uint16_t http_port = 8080;

    if (argc >= 2) tcp_port = static_cast<uint16_t>(std::stoi(argv[1]));
    if (argc >= 3) http_port = static_cast<uint16_t>(std::stoi(argv[2]));

    std::cout << "=== Distributed Sensor Gateway ===\n"
              << "TCP port:  " << tcp_port << " (device connections)\n"
              << "HTTP port: " << http_port << " (monitor dashboard)\n"
              << "================================\n\n";

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    GatewayServer server(tcp_port, http_port);
    server.start();

    LOG_INFO("Gateway running. Press Ctrl+C to stop.");

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    LOG_INFO("Shutting down gateway...");
    server.stop();
    LOG_INFO("Gateway stopped.");

    return 0;
}

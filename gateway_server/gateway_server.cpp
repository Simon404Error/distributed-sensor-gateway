#include "gateway_server.h"
#include "logger.h"

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #pragma comment(lib, "ws2_32.lib")
    #define SOCKET_ERR SOCKET_ERROR
    #define close closesocket
    typedef int socklen_t;
#else
    #include <sys/socket.h>
    #include <sys/epoll.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #include <fcntl.h>
    #define SOCKET_ERR -1
#endif

#include <cstring>
#include <sstream>
#include <algorithm>

// ── Helper: make socket non-blocking ──
static bool set_nonblocking(int fd) {
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
#endif
}

// ── Helper: create bound listening socket ──
static int create_listen_socket(uint16_t port, int backlog) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == SOCKET_ERR) {
        LOG_ERROR("socket() failed");
        return -1;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&opt), sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERR) {
        LOG_ERROR("bind() on port {} failed", port);
        close(fd);
        return -1;
    }

    if (listen(fd, backlog) == SOCKET_ERR) {
        LOG_ERROR("listen() failed");
        close(fd);
        return -1;
    }

    set_nonblocking(fd);
    return fd;
}

GatewayServer::GatewayServer(uint16_t tcp_port, uint16_t http_port)
    : tcp_port_(tcp_port), http_port_(http_port) {}

GatewayServer::~GatewayServer() {
    stop();
}

void GatewayServer::start() {
    running_ = true;
    tcp_thread_ = std::thread(&GatewayServer::tcp_event_loop, this);
    http_thread_ = std::thread(&GatewayServer::http_event_loop, this);
    stats_thread_ = std::thread(&GatewayServer::stats_reporter_loop, this);
    LOG_INFO("Gateway server started on TCP:{}, HTTP:{}", tcp_port_, http_port_);
}

void GatewayServer::stop() {
    running_ = false;
    if (tcp_thread_.joinable()) tcp_thread_.join();
    if (http_thread_.joinable()) http_thread_.join();
    if (stats_thread_.joinable()) stats_thread_.join();
}

void GatewayServer::tcp_event_loop() {
#ifdef _WIN32
    LOG_ERROR("TCP event loop requires Linux epoll. Running on Windows - TCP disabled.");
    return;
#else
    int listen_fd = create_listen_socket(tcp_port_, SOMAXCONN);
    if (listen_fd < 0) {
        LOG_ERROR("Failed to create TCP listen socket");
        return;
    }

    int epoll_fd = epoll_create1(0);
    if (epoll_fd < 0) {
        LOG_ERROR("epoll_create1() failed");
        close(listen_fd);
        return;
    }

    struct epoll_event ev;
    ev.events = EPOLLIN;
    ev.data.fd = listen_fd;
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, listen_fd, &ev);

    const int MAX_EVENTS = 2048;
    struct epoll_event events[MAX_EVENTS];

    LOG_INFO("TCP event loop started, listening on port {}", tcp_port_);

    while (running_) {
        int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, 1000);
        if (nfds < 0) {
            if (errno == EINTR) continue;
            LOG_ERROR("epoll_wait() error: {}", errno);
            break;
        }

        for (int i = 0; i < nfds; ++i) {
            int fd = events[i].data.fd;

            if (fd == listen_fd) {
                handle_new_connection(listen_fd, epoll_fd);
            } else if (events[i].events & (EPOLLERR | EPOLLHUP)) {
                cleanup_connection(fd, epoll_fd);
            } else if (events[i].events & EPOLLIN) {
                handle_client_data(fd, epoll_fd);
            }
        }
    }

    close(epoll_fd);
    close(listen_fd);
    LOG_INFO("TCP event loop stopped");
#endif
}

void GatewayServer::handle_new_connection(int listen_fd, int epoll_fd) {
    struct sockaddr_in client_addr;
    socklen_t addr_len = sizeof(client_addr);

    while (true) {
        int client_fd = accept(listen_fd,
                                reinterpret_cast<struct sockaddr*>(&client_addr),
                                &addr_len);
        if (client_fd == SOCKET_ERR) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            LOG_ERROR("accept() error");
            break;
        }

        set_nonblocking(client_fd);

        // TCP_NODELAY for low-latency sensor data
        int flag = 1;
        setsockopt(client_fd, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

        struct epoll_event ev;
        ev.events = EPOLLIN | EPOLLET;  // edge-triggered
        ev.data.fd = client_fd;

        if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, client_fd, &ev) < 0) {
            LOG_ERROR("epoll_ctl ADD failed");
            close(client_fd);
            continue;
        }

        // Initialize session (device_id will be set from first packet)
        DeviceSession session;
        session.fd = client_fd;
        session.device_id = 0;
        session.dev_type = DeviceType::STM32;
        session.packets_received = 0;
        session.bytes_received = 0;
        session.crc_errors = 0;
        session.last_active_ts = static_cast<uint64_t>(time(nullptr));
        session.last_value = 0.0f;

        {
            std::lock_guard<std::mutex> lock(stats_.session_mutex);
            stats_.sessions[client_fd] = session;
        }

        stats_.total_connections++;
        stats_.active_connections++;

        char ip_str[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &client_addr.sin_addr, ip_str, sizeof(ip_str));
        LOG_DEBUG("New connection fd={} from {}:{}",
                  client_fd, ip_str, ntohs(client_addr.sin_port));
    }
}

void GatewayServer::handle_client_data(int fd, int epoll_fd) {
    DeviceSession* session = nullptr;
    {
        std::lock_guard<std::mutex> lock(stats_.session_mutex);
        auto it = stats_.sessions.find(fd);
        if (it == stats_.sessions.end()) return;
        session = &it->second;
    }

    // Read into buffer
    uint8_t tmp[4096];
    ssize_t n;

    while (true) {
        n = recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            session->recv_buf.insert(session->recv_buf.end(), tmp, tmp + n);
            session->bytes_received += n;
        } else if (n == 0) {
            cleanup_connection(fd, epoll_fd);
            return;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            cleanup_connection(fd, epoll_fd);
            return;
        }
    }

    // Parse complete packets from buffer
    while (session->recv_buf.size() >= SensorPacketHeader::SIZE) {
        SensorPacketHeader header;
        std::vector<uint8_t> payload;

        bool ok = deserialize_packet(session->recv_buf.data(),
                                      session->recv_buf.size(),
                                      header, payload);
        if (!ok) {
            // Could be partial packet or corrupted data
            // Try to resync by scanning for magic bytes
            auto it = std::search(
                session->recv_buf.begin() + 1, session->recv_buf.end(),
                reinterpret_cast<const uint8_t*>(&PROTOCOL_MAGIC),
                reinterpret_cast<const uint8_t*>(&PROTOCOL_MAGIC) + 2);
            if (it != session->recv_buf.end()) {
                size_t skip = std::distance(session->recv_buf.begin(), it);
                session->recv_buf.erase(session->recv_buf.begin(), it);
                stats_.protocol_errors++;
                continue;
            }
            // No magic found, clear buffer
            session->recv_buf.clear();
            stats_.protocol_errors++;
            break;
        }

        // Valid packet received
        process_packet(fd, header, payload);

        // Update session
        if (session->device_id == 0) {
            session->device_id = header.device_id;
            session->dev_type = static_cast<DeviceType>(header.device_type);
            LOG_INFO("Device {} ({}) identified on fd={}",
                     header.device_id, header.device_type_name(), fd);
        }
        session->packets_received++;
        session->last_active_ts = header.timestamp;
        session->last_sensor_type = static_cast<SensorType>(header.sensor_type);

        if (static_cast<SensorType>(header.sensor_type) == SensorType::VIBRATION) {
            // For vibration, use magnitude
            float x, y, z;
            read_vibration_payload(payload, x, y, z);
            session->last_value = std::sqrt(x*x + y*y + z*z);
        } else {
            session->last_value = read_float_payload(payload);
        }

        // Remove processed data from buffer
        size_t consumed = SensorPacketHeader::SIZE + header.data_length;
        session->recv_buf.erase(session->recv_buf.begin(),
                                session->recv_buf.begin() + consumed);

        stats_.total_packets++;
        stats_.total_bytes += consumed;
    }
}

void GatewayServer::process_packet(int fd, const SensorPacketHeader& header,
                                    const std::vector<uint8_t>& payload) {
    float value = 0.0f;
    if (static_cast<SensorType>(header.sensor_type) == SensorType::VIBRATION) {
        float x, y, z;
        read_vibration_payload(payload, x, y, z);
        value = std::sqrt(x*x + y*y + z*z);
    } else {
        value = read_float_payload(payload);
    }

    // Update rolling window for this sensor type
    {
        std::lock_guard<std::mutex> lock(window_mutex_);
        sensor_windows_[header.sensor_type].push(value);
    }

    LOG_DEBUG("Dev#{} [{}|{}] val={:.3f}",
              header.device_id, header.device_type_name(),
              header.sensor_type_name(), value);
}

void GatewayServer::cleanup_connection(int fd, int epoll_fd) {
    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, nullptr);
    close(fd);

    {
        std::lock_guard<std::mutex> lock(stats_.session_mutex);
        auto it = stats_.sessions.find(fd);
        if (it != stats_.sessions.end()) {
            LOG_DEBUG("Device {} disconnected (fd={}), {} packets received",
                      it->second.device_id, fd, it->second.packets_received);
            stats_.sessions.erase(it);
        }
    }

    if (stats_.active_connections > 0) stats_.active_connections--;
}

// ── HTTP event loop: serves JSON API and dashboard ──
void GatewayServer::http_event_loop() {
    int listen_fd = create_listen_socket(http_port_, 128);
    if (listen_fd < 0) {
        LOG_ERROR("Failed to create HTTP listen socket");
        return;
    }

    LOG_INFO("HTTP monitor started on port {}", http_port_);

    while (running_) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);

        // Use select for simplicity (HTTP is low-frequency)
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(listen_fd, &readfds);

        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 500000; // 500ms timeout

        int ret = select(listen_fd + 1, &readfds, nullptr, nullptr, &tv);
        if (ret < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ret == 0) continue;

        int client_fd = accept(listen_fd,
                                reinterpret_cast<struct sockaddr*>(&client_addr),
                                &addr_len);
        if (client_fd == SOCKET_ERR) continue;

        // Read HTTP request (simple, single recv)
        char req_buf[4096];
        ssize_t n = recv(client_fd, req_buf, sizeof(req_buf) - 1, 0);
        if (n <= 0) {
            close(client_fd);
            continue;
        }
        req_buf[n] = '\0';

        std::string request(req_buf);
        std::string response;

        if (request.find("GET /api/stats") != std::string::npos) {
            // ── JSON API: gateway statistics ──
            std::ostringstream json;
            json << "{\n";
            json << "  \"uptime_seconds\": " << stats_.uptime_seconds.load() << ",\n";
            json << "  \"active_connections\": " << stats_.active_connections.load() << ",\n";
            json << "  \"total_connections\": " << stats_.total_connections.load() << ",\n";
            json << "  \"total_packets\": " << stats_.total_packets.load() << ",\n";
            json << "  \"total_bytes\": " << stats_.total_bytes.load() << ",\n";
            json << "  \"crc_errors\": " << stats_.crc_errors.load() << ",\n";
            json << "  \"protocol_errors\": " << stats_.protocol_errors.load() << ",\n";

            // Per-sensor-type windows
            json << "  \"sensors\": {\n";
            {
                std::lock_guard<std::mutex> lock(window_mutex_);
                bool first = true;
                for (auto& [type, window] : sensor_windows_) {
                    if (!first) json << ",\n";
                    first = false;
                    const char* name = "UNKN";
                    switch (static_cast<SensorType>(type)) {
                        case SensorType::TEMPERATURE: name = "temperature"; break;
                        case SensorType::HUMIDITY:    name = "humidity"; break;
                        case SensorType::PRESSURE:    name = "pressure"; break;
                        case SensorType::VIBRATION:   name = "vibration"; break;
                        case SensorType::GAS:         name = "gas"; break;
                        default: break;
                    }
                    json << "    \"" << name << "\": {";
                    json << "\"avg\": " << window.avg() << ", ";
                    json << "\"min\": " << window.min_v() << ", ";
                    json << "\"max\": " << window.max_v() << ", ";
                    json << "\"samples\": " << window.count << "}";
                }
            }
            json << "\n  }\n}";

            std::ostringstream http;
            http << "HTTP/1.1 200 OK\r\n";
            http << "Content-Type: application/json\r\n";
            http << "Access-Control-Allow-Origin: *\r\n";
            http << "Content-Length: " << json.str().length() << "\r\n";
            http << "\r\n";
            http << json.str();
            response = http.str();

        } else if (request.find("GET /api/devices") != std::string::npos) {
            // ── JSON API: device list (top 50 most active) ──
            std::ostringstream json;
            json << "{\n  \"devices\": [\n";
            {
                std::lock_guard<std::mutex> lock(stats_.session_mutex);
                int count = 0;
                for (auto& [fd, sess] : stats_.sessions) {
                    if (count++ >= 50) break;
                    if (count > 1) json << ",\n";
                    json << "    {\"id\": " << sess.device_id
                         << ", \"type\": \"" << (sess.dev_type == DeviceType::STM32 ? "STM32" : "ESP8266")
                         << "\", \"sensor\": \"";
                    switch (sess.last_sensor_type) {
                        case SensorType::TEMPERATURE: json << "TEMP"; break;
                        case SensorType::HUMIDITY:    json << "HUM"; break;
                        case SensorType::PRESSURE:    json << "PRES"; break;
                        case SensorType::VIBRATION:   json << "VIB"; break;
                        case SensorType::GAS:         json << "GAS"; break;
                        default: json << "UNKN"; break;
                    }
                    json << "\", \"value\": " << sess.last_value
                         << ", \"packets\": " << sess.packets_received << "}";
                }
            }
            json << "\n  ]\n}";

            std::ostringstream http;
            http << "HTTP/1.1 200 OK\r\n";
            http << "Content-Type: application/json\r\n";
            http << "Access-Control-Allow-Origin: *\r\n";
            http << "Content-Length: " << json.str().length() << "\r\n";
            http << "\r\n";
            http << json.str();
            response = http.str();

        } else {
            // ── Serve dashboard HTML ──
            // Inline the dashboard HTML (read from a string constant)
            // For production, this would read from a file
            response = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                "<html><body><h1>Dashboard</h1>"
                "<p>Dashboard served. Open monitor/dashboard.html directly "
                "or build with CMake to embed it.</p></body></html>";
        }

        send(client_fd, response.c_str(), response.length(), 0);
        close(client_fd);
    }

    close(listen_fd);
    LOG_INFO("HTTP event loop stopped");
}

void GatewayServer::stats_reporter_loop() {
    while (running_) {
        std::this_thread::sleep_for(std::chrono::seconds(30));
        stats_.uptime_seconds += 30;

        size_t session_count;
        {
            std::lock_guard<std::mutex> lock(stats_.session_mutex);
            session_count = stats_.sessions.size();
        }

        double mb = stats_.total_bytes.load() / (1024.0 * 1024.0);
        LOG_INFO("Gateway: {} sessions | {} packets | {:.2f} MB | "
                 "CRC err: {} | Proto err: {}",
                 session_count, stats_.total_packets.load(), mb,
                 stats_.crc_errors.load(), stats_.protocol_errors.load());
    }
}

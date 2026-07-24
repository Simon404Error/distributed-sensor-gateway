# Distributed Sensor Data Acquisition & Simulation Gateway

Simulate 1000 virtual STM32/ESP8266 IoT devices sending sensor data through a custom high-efficiency binary protocol to a central gateway server, with a real-time monitoring dashboard.

## Architecture

```
┌─────────────────────────────────────────────────────┐
│                 1000 Virtual Devices                 │
│  ┌──────┐ ┌──────┐ ┌──────┐       ┌──────┐         │
│  │Dev #1│ │Dev #2│ │Dev #3│  ...  │Dev#N │         │
│  │STM32 │ │ESP8266│ │STM32 │       │ESP8266│        │
│  └──┬───┘ └──┬───┘ └──┬───┘       └──┬───┘         │
│     │        │        │              │              │
│     └────────┴─────┬──┴──────────────┘              │
│                    │ TCP (custom binary protocol)    │
└────────────────────┼────────────────────────────────┘
                     │
              ┌──────▼──────┐
              │   Gateway    │  epoll + edge-triggered
              │   Server     │  Packet parsing + CRC16
              └──────┬──────┘
                     │
         ┌───────────┼───────────┐
         │           │           │
    ┌────▼────┐ ┌───▼────┐ ┌───▼────┐
    │JSON API │ │ Stats  │ │ Session│
    │:8080    │ │ Engine │ │ Manager│
    └────┬────┘ └────────┘ └────────┘
         │
    ┌────▼─────┐
    │ Monitor  │  Browser dashboard
    │ Dashboard│  Real-time charts
    └──────────┘
```

## Project Structure

```
distributed-sensor-gateway/
├── CMakeLists.txt              # Root build config
├── common/
│   └── logger.h                # Thread-safe logging
├── protocol/
│   ├── sensor_protocol.h       # Binary protocol definition
│   └── sensor_protocol.cpp     # CRC16, serialize/deserialize
├── device_simulator/
│   ├── virtual_device.h/cpp    # Per-device sensor simulation
│   └── device_simulator.cpp    # Main: spawns 1000 devices
├── gateway_server/
│   ├── gateway_server.h/cpp    # Epoll TCP server + HTTP API
│   └── main.cpp                # Entry point
└── monitor/
    └── dashboard.html          # Real-time monitoring panel
```

## Custom Binary Protocol

| Offset | Field       | Size  | Description              |
|--------|-------------|-------|--------------------------|
| 0      | magic       | 2 B   | Frame sync: `0xDEAD`    |
| 2      | device_id   | 4 B   | Unique device identifier |
| 6      | device_type | 1 B   | `0x10`=STM32, `0x20`=ESP8266 |
| 7      | sensor_type | 1 B   | Sensor type enum         |
| 8      | data_length | 2 B   | Payload bytes            |
| 10     | timestamp   | 4 B   | Unix timestamp           |
| 14     | checksum    | 2 B   | CRC16-CCITT of payload   |
| 16     | payload     | N B   | Sensor-specific data     |

**Sensor Types:**
- `0x01` Temperature — float (Celsius)
- `0x02` Humidity — float (%)
- `0x03` Pressure — float (hPa)
- `0x04` Vibration — 3× float (x, y, z m/s²)
- `0x05` Gas — float (ppm)

**Efficiency:** 16-byte header + 4-12 byte payload = **20-28 bytes per reading**.
At ~0.33 readings/sec per device, 1000 devices = ~8 KB/s aggregate bandwidth.

## Building

### Linux (target platform)

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j$(nproc)
```

### Dependencies
- CMake >= 3.16
- C++17 compiler (GCC 9+ or Clang 10+)
- pthreads

## Running

### 1. Start the Gateway Server

```bash
./build/gateway_server/gateway_server [tcp_port] [http_port]
# Default: TCP 9000, HTTP 8080
```

### 2. Start the Device Simulator

```bash
./build/device_simulator/device_simulator 9000 [num_devices] [host]
# Default: 1000 devices connecting to 127.0.0.1:9000
```

### 3. Open the Monitor Dashboard

Open `monitor/dashboard.html` in a browser, or visit `http://localhost:8080`.
The dashboard auto-connects to the gateway's JSON API and displays:
- Real-time sensor charts (temperature, humidity, pressure, gas, vibration)
- Active device count, packet throughput, data volume
- Top 50 active device sessions

## Design Decisions

- **Epoll edge-triggered** — handles 1000+ concurrent TCP connections with a single thread
- **CRC16-CCITT** — lightweight integrity check, same polynomial used in Modbus
- **Magic-byte frame sync** — robust against partial reads and buffer fragmentation
- **Rolling window aggregation** — 100-sample sliding window per sensor type for moving avg/min/max
- **Staggered device startup** — 50 devices per 200ms batch to avoid TCP SYN floods
- **Realistic data generation** — Gaussian noise, diurnal temperature patterns, per-device calibration offsets
- **TCP_NODELAY** — disables Nagle's algorithm for low-latency IoT data delivery

## License

MIT

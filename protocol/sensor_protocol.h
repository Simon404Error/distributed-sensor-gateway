#pragma once
#include <cstdint>
#include <vector>
#include <cstring>
#include <string>

constexpr uint16_t PROTOCOL_MAGIC = 0xDEAD;
constexpr uint8_t  PROTOCOL_VERSION = 1;

// ── Sensor types matching common IoT sensor categories ──
enum class SensorType : uint8_t {
    TEMPERATURE = 0x01,  // float, Celsius
    HUMIDITY    = 0x02,  // float, %
    PRESSURE    = 0x03,  // float, hPa
    VIBRATION   = 0x04,  // 3x float, m/s^2 (x, y, z)
    GAS         = 0x05,  // float, ppm
    CUSTOM      = 0xFF
};

enum class DeviceType : uint8_t {
    STM32   = 0x10,
    ESP8266 = 0x20
};

// ── Packed binary protocol header (15 bytes) ──
#pragma pack(push, 1)
struct SensorPacketHeader {
    uint16_t magic;        // 0xDEAD — frame sync
    uint32_t device_id;    // unique device ID
    uint8_t  device_type;  // DeviceType enum
    uint8_t  sensor_type;  // SensorType enum
    uint16_t data_length;  // payload length in bytes
    uint32_t timestamp;    // Unix timestamp (seconds)
    uint16_t checksum;     // CRC16-CCITT over payload only

    static constexpr size_t SIZE = 16;

    bool valid_magic() const { return magic == PROTOCOL_MAGIC; }

    const char* sensor_type_name() const {
        switch (static_cast<SensorType>(sensor_type)) {
            case SensorType::TEMPERATURE: return "TEMP";
            case SensorType::HUMIDITY:    return "HUM";
            case SensorType::PRESSURE:    return "PRES";
            case SensorType::VIBRATION:   return "VIB";
            case SensorType::GAS:         return "GAS";
            default:                      return "UNKN";
        }
    }

    const char* device_type_name() const {
        switch (static_cast<DeviceType>(device_type)) {
            case DeviceType::STM32:   return "STM32";
            case DeviceType::ESP8266: return "ESP8266";
            default:                  return "UNKN";
        }
    }
};
#pragma pack(pop)

static_assert(sizeof(SensorPacketHeader) == SensorPacketHeader::SIZE,
              "Header size must be 16 bytes");

// ── CRC16-CCITT (polynomial 0x1021) ──  
uint16_t crc16(const uint8_t* data, size_t length);

// ── Serialization ──
std::vector<uint8_t> serialize_packet(uint32_t device_id, DeviceType dtype,
                                       SensorType stype, const uint8_t* payload,
                                       uint16_t payload_len, uint32_t timestamp);

// Returns true on success, fills header and payload
bool deserialize_packet(const uint8_t* data, size_t length,
                        SensorPacketHeader& header, std::vector<uint8_t>& payload);

// ── Payload helpers ──
float read_float_payload(const std::vector<uint8_t>& payload);
void read_vibration_payload(const std::vector<uint8_t>& payload,
                             float& x, float& y, float& z);

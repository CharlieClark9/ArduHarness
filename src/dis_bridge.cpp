#include "dis_bridge.h"

#include <ws2tcpip.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ArduHarness {
namespace {
void put_u16(std::vector<unsigned char>& out, uint16_t value) {
    out.push_back(static_cast<unsigned char>(value >> 8));
    out.push_back(static_cast<unsigned char>(value));
}
void put_u32(std::vector<unsigned char>& out, uint32_t value) {
    out.push_back(static_cast<unsigned char>(value >> 24));
    out.push_back(static_cast<unsigned char>(value >> 16));
    out.push_back(static_cast<unsigned char>(value >> 8));
    out.push_back(static_cast<unsigned char>(value));
}
void put_float(std::vector<unsigned char>& out, float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    put_u32(out, bits);
}
void put_double(std::vector<unsigned char>& out, double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int shift = 56; shift >= 0; shift -= 8)
        out.push_back(static_cast<unsigned char>(bits >> shift));
}
float read_float(const unsigned char* p) {
    const uint32_t bits = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
        (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
int32_t read_i32(const unsigned char* p) {
    const uint32_t value = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
        (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    return static_cast<int32_t>(value);
}
int16_t read_i16(const unsigned char* p) {
    return static_cast<int16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

void publish_entity_state(const RunningProcess& process, const MainConfig& config) {
    if (!config.dis_enabled || !process.has_position || process.telemetry_socket == INVALID_SOCKET) return;
    constexpr double pi = 3.14159265358979323846;
    const double lat = process.latitude * pi / 180.0;
    const double lon = process.longitude * pi / 180.0;
    constexpr double earth_radius = 6378137.0;
    constexpr double eccentricity_squared = 6.69437999014e-3;
    const double n = earth_radius / std::sqrt(1.0 - eccentricity_squared * std::sin(lat) * std::sin(lat));
    const double x = (n + process.altitude) * std::cos(lat) * std::cos(lon);
    const double y = (n + process.altitude) * std::cos(lat) * std::sin(lon);
    const double z = (n * (1.0 - eccentricity_squared) + process.altitude) * std::sin(lat);
    const double vn = process.north, ve = process.east, vd = process.down;
    const float vx = static_cast<float>(-std::sin(lat) * std::cos(lon) * vn - std::sin(lon) * ve - std::cos(lat) * std::cos(lon) * vd);
    const float vy = static_cast<float>(-std::sin(lat) * std::sin(lon) * vn + std::cos(lon) * ve - std::cos(lat) * std::sin(lon) * vd);
    const float vz = static_cast<float>(std::cos(lat) * vn - std::sin(lat) * vd);

    std::vector<unsigned char> pdu;
    pdu.reserve(144);
    pdu.insert(pdu.end(), {7, static_cast<unsigned char>(std::clamp(config.exercise_id, 0, 255)), 1, 1});
    put_u32(pdu, 0);
    put_u16(pdu, 144);
    put_u16(pdu, 0);
    put_u16(pdu, static_cast<uint16_t>(std::clamp(config.dis_site, 0, 65535)));
    put_u16(pdu, static_cast<uint16_t>(std::clamp(config.dis_application, 0, 65535)));
    put_u16(pdu, static_cast<uint16_t>((process.instance % 65534) + 1));
    pdu.push_back(1); // force ID
    pdu.push_back(0); // articulation parameter count
    pdu.push_back(1); // entity kind: platform
    pdu.push_back((process.vehicle_type == VehicleType::Boat || process.vehicle_type == VehicleType::Car) ? 3 : 2);
    put_u16(pdu, 0); // country
    pdu.insert(pdu.end(), 4, 0); // entity category/subcategory/specific/extra
    pdu.insert(pdu.end(), 8, 0); // alternative entity type
    put_float(pdu, vx); put_float(pdu, vy); put_float(pdu, vz);
    put_double(pdu, x); put_double(pdu, y); put_double(pdu, z);
    put_float(pdu, static_cast<float>(process.yaw));
    put_float(pdu, static_cast<float>(process.pitch));
    put_float(pdu, static_cast<float>(process.roll));
    put_u32(pdu, 0); // appearance
    pdu.push_back(0); pdu.insert(pdu.end(), 15, 0); // dead-reckoning parameters
    for (int i = 0; i < 6; ++i) put_float(pdu, 0); // acceleration and angular velocity
    pdu.push_back(1); pdu.insert(pdu.end(), 11, 0); // ASCII marking
    put_u32(pdu, 0); // capabilities
    if (pdu.size() != 144) return;

    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(static_cast<u_short>(config.dis_port));
    if (InetPtonA(AF_INET, config.dis_ip.c_str(), &destination.sin_addr) == 1)
        sendto(process.telemetry_socket, reinterpret_cast<const char*>(pdu.data()), static_cast<int>(pdu.size()), 0,
               reinterpret_cast<sockaddr*>(&destination), sizeof(destination));
}
} // namespace

void handle_mavlink(RunningProcess& process, const unsigned char* data, size_t length,
                    const sockaddr_in& sender, const MainConfig& config) {
    in_addr configured_gcs_address{};
    const bool has_configured_gcs = config.mavlink_forward &&
        InetPtonA(AF_INET, config.mavlink_ip.c_str(), &configured_gcs_address) == 1;
    const bool came_from_gcs = has_configured_gcs &&
        sender.sin_addr.s_addr == configured_gcs_address.s_addr &&
        ntohs(sender.sin_port) == config.mavlink_port;

    if (came_from_gcs) {
        if (process.has_sitl_endpoint && process.telemetry_socket != INVALID_SOCKET)
            sendto(process.telemetry_socket, reinterpret_cast<const char*>(data), static_cast<int>(length), 0,
                   reinterpret_cast<const sockaddr*>(&process.sitl_endpoint), sizeof(process.sitl_endpoint));
        return;
    }

    // SITL's UDP client sends telemetry to this listener. Remember that sender
    // address so packets returned by the ground station can be sent back to it.
    process.sitl_endpoint = sender;
    process.has_sitl_endpoint = true;

    if (config.mavlink_forward && process.telemetry_socket != INVALID_SOCKET) {
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_port = htons(static_cast<u_short>(config.mavlink_port));
        if (InetPtonA(AF_INET, config.mavlink_ip.c_str(), &target.sin_addr) == 1)
            sendto(process.telemetry_socket, reinterpret_cast<const char*>(data), static_cast<int>(length), 0,
                   reinterpret_cast<sockaddr*>(&target), sizeof(target));
    }

    size_t i = 0;
    while (i + 8 <= length) {
        const unsigned char magic = data[i];
        if (magic != 0xFE && magic != 0xFD) { ++i; continue; }
        const size_t payload_length = data[i + 1];
        const size_t header_length = magic == 0xFE ? 6 : 10;
        const size_t packet_length = header_length + payload_length + 2 +
            (magic == 0xFD && (data[i + 2] & 1) ? 13 : 0);
        if (i + packet_length > length) break;
        const uint32_t message_id = magic == 0xFE ? data[i + 5] :
            static_cast<uint32_t>(data[i + 7]) |
            (static_cast<uint32_t>(data[i + 8]) << 8) |
            (static_cast<uint32_t>(data[i + 9]) << 16);
        const unsigned char* payload = data + i + header_length;
        if (message_id == 33 && payload_length >= 28) { // GLOBAL_POSITION_INT
            process.latitude = read_i32(payload + 4) * 1.0e-7;
            process.longitude = read_i32(payload + 8) * 1.0e-7;
            process.altitude = read_i32(payload + 12) * 0.001;
            process.north = read_i16(payload + 20) * 0.01;
            process.east = read_i16(payload + 22) * 0.01;
            process.down = read_i16(payload + 24) * 0.01;
            process.has_position = true;
            publish_entity_state(process, config);
        } else if (message_id == 30 && payload_length >= 16) { // ATTITUDE
            process.roll = read_float(payload + 4);
            process.pitch = read_float(payload + 8);
            process.yaw = read_float(payload + 12);
        }
        i += packet_length;
    }
}
} // namespace ArduHarness

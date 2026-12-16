#include "dis_bridge.h"

#include <dis7/EntityStatePdu.h>
#include <dis7/utils/DataStream.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ArduHarness {
namespace {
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

DIS::EntityType make_entity_type(unsigned char domain, unsigned char kind = 1) {
    DIS::EntityType type;
    type.setEntityKind(kind);
    type.setDomain(domain);
    type.setCountry(0);
    type.setCategory(0);
    type.setSubcategory(0);
    type.setSpecific(0);
    type.setExtra(0);
    return type;
}

std::vector<char> serialize_entity_state(const RunningProcess& process, const MainConfig& config,
                                         float vx, float vy, float vz,
                                         double x, double y, double z) {
    DIS::EntityStatePdu pdu;
    pdu.setProtocolVersion(7);
    pdu.setExerciseID(static_cast<unsigned char>(std::clamp(config.exercise_id, 0, 255)));
    pdu.setPduType(1); // Entity State
    pdu.setProtocolFamily(1); // Entity Information
    pdu.setTimestamp(0);
    pdu.setLength(144);
    pdu.setPduStatus(0);
    pdu.setPadding(0);

    DIS::EntityID entity_id;
    DIS::SimulationAddress simulation_address;
    simulation_address.setSite(static_cast<unsigned short>(std::clamp(config.dis_site, 0, 65535)));
    simulation_address.setApplication(static_cast<unsigned short>(std::clamp(config.dis_application, 0, 65535)));
    entity_id.setSimulationAddress(simulation_address);
    entity_id.setEntityNumber(static_cast<unsigned short>(process.sysid));
    pdu.setEntityID(entity_id);

    pdu.setForceId(1);
    pdu.setEntityType(make_entity_type(
        (process.vehicle_type == VehicleType::Boat || process.vehicle_type == VehicleType::Car) ? 3 : 2));
    pdu.setAlternativeEntityType(make_entity_type(0, 0));

    DIS::Vector3Float velocity;
    velocity.setX(vx);
    velocity.setY(vy);
    velocity.setZ(vz);
    pdu.setEntityLinearVelocity(velocity);

    DIS::Vector3Double location;
    location.setX(x);
    location.setY(y);
    location.setZ(z);
    pdu.setEntityLocation(location);

    DIS::EulerAngles orientation;
    orientation.setPsi(static_cast<float>(process.yaw));
    orientation.setTheta(static_cast<float>(process.pitch));
    orientation.setPhi(static_cast<float>(process.roll));
    pdu.setEntityOrientation(orientation);
    pdu.setEntityAppearance(0);

    DIS::DeadReckoningParameters dead_reckoning;
    dead_reckoning.setDeadReckoningAlgorithm(0);
    const std::array<unsigned char, 15> dead_reckoning_data{};
    dead_reckoning.setParameters(dead_reckoning_data.data());
    DIS::Vector3Float zero_vector;
    zero_vector.setX(0.0f);
    zero_vector.setY(0.0f);
    zero_vector.setZ(0.0f);
    dead_reckoning.setEntityLinearAcceleration(zero_vector);
    dead_reckoning.setEntityAngularVelocity(zero_vector);
    pdu.setDeadReckoningParameters(dead_reckoning);

    DIS::EntityMarking marking;
    marking.setCharacterSet(1); // ASCII
    const char empty_marking[11]{};
    marking.setCharacters(empty_marking);
    pdu.setMarking(marking);
    pdu.setCapabilities(0);

    if (pdu.getMarshalledSize() != 144) return {};
    DIS::DataStream stream(DIS::BIG);
    pdu.marshal(stream);

    std::vector<char> packet;
    packet.reserve(stream.size());
    for (size_t i = 0; i < stream.size(); ++i)
        packet.push_back(stream[static_cast<unsigned int>(i)]);
    return packet;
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

    const std::vector<char> pdu = serialize_entity_state(process, config, vx, vy, vz, x, y, z);
    if (pdu.size() != 144) return;

    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(static_cast<u_short>(config.dis_port));
    if (InetPtonA(AF_INET, config.dis_ip.c_str(), &destination.sin_addr) == 1)
        sendto(process.telemetry_socket, pdu.data(), static_cast<int>(pdu.size()), 0,
               reinterpret_cast<sockaddr*>(&destination), sizeof(destination));
}
} // namespace

void handle_mavlink(RunningProcess& process, const unsigned char* data, size_t length,
                    const sockaddr_in& sender, const MainConfig& config) {
    in_addr configured_gcs_address{};
    const bool has_configured_gcs = process.mavlink_forward &&
        InetPtonA(AF_INET, process.mavlink_ip.c_str(), &configured_gcs_address) == 1;
    const bool came_from_gcs = has_configured_gcs &&
        sender.sin_addr.s_addr == configured_gcs_address.s_addr &&
        ntohs(sender.sin_port) == process.mavlink_port;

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

    if (process.mavlink_forward && process.telemetry_socket != INVALID_SOCKET) {
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_port = htons(static_cast<u_short>(process.mavlink_port));
        if (InetPtonA(AF_INET, process.mavlink_ip.c_str(), &target.sin_addr) == 1)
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

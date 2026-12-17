#include "telemetry_bridge.h"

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
uint8_t outbound_sequence = 0;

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
uint16_t read_u16(const unsigned char* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
uint32_t read_u32(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
        (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t accumulate_crc(uint8_t byte, uint16_t crc) {
    uint8_t tmp = byte ^ static_cast<uint8_t>(crc & 0xff);
    tmp ^= static_cast<uint8_t>(tmp << 4);
    return static_cast<uint16_t>((crc >> 8) ^ (static_cast<uint16_t>(tmp) << 8) ^
        (static_cast<uint16_t>(tmp) << 3) ^ (static_cast<uint16_t>(tmp) >> 4));
}

void append_u16_le(std::vector<unsigned char>& bytes, uint16_t value) {
    bytes.push_back(static_cast<unsigned char>(value & 0xff));
    bytes.push_back(static_cast<unsigned char>(value >> 8));
}

void write_float_le(unsigned char* destination, float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    destination[0] = static_cast<unsigned char>(bits & 0xff);
    destination[1] = static_cast<unsigned char>((bits >> 8) & 0xff);
    destination[2] = static_cast<unsigned char>((bits >> 16) & 0xff);
    destination[3] = static_cast<unsigned char>((bits >> 24) & 0xff);
}

std::vector<unsigned char> make_command_long_packet(const RunningProcess& process, uint16_t command,
                                                     const std::array<float, 7>& parameters) {
    constexpr uint8_t message_id = 76;
    constexpr uint8_t crc_extra = 152;
    std::array<unsigned char, 33> payload{};
    for (size_t i = 0; i < parameters.size(); ++i)
        write_float_le(payload.data() + i * sizeof(float), parameters[i]);
    payload[28] = static_cast<unsigned char>(command & 0xff);
    payload[29] = static_cast<unsigned char>(command >> 8);
    payload[30] = static_cast<unsigned char>(process.sysid);
    payload[31] = 1; // MAV_COMP_ID_AUTOPILOT1
    payload[32] = 0; // first transmission

    std::vector<unsigned char> packet;
    packet.reserve(41);
    packet.push_back(0xFE); // MAVLink 1 start marker
    packet.push_back(static_cast<unsigned char>(payload.size()));
    packet.push_back(outbound_sequence++);
    packet.push_back(255); // ground station system ID
    packet.push_back(190); // ground station component ID
    packet.push_back(message_id);
    packet.insert(packet.end(), payload.begin(), payload.end());

    uint16_t crc = 0xffff;
    for (size_t i = 1; i < packet.size(); ++i) crc = accumulate_crc(packet[i], crc);
    crc = accumulate_crc(crc_extra, crc);
    append_u16_le(packet, crc);
    return packet;
}

bool send_command_long(RunningProcess& process, uint16_t command, const std::array<float, 7>& parameters,
                       std::string& error) {
    if (process.telemetry_socket == INVALID_SOCKET || !process.has_sitl_endpoint) {
        error = "Waiting for MAVLink telemetry from " + process.name + ".";
        return false;
    }

    const std::vector<unsigned char> packet = make_command_long_packet(process, command, parameters);
    const int sent = sendto(process.telemetry_socket, reinterpret_cast<const char*>(packet.data()),
        static_cast<int>(packet.size()), 0, reinterpret_cast<const sockaddr*>(&process.sitl_endpoint),
        sizeof(process.sitl_endpoint));
    if (sent == SOCKET_ERROR || sent != static_cast<int>(packet.size())) {
        error = "Could not send MAVLink command to " + process.name + " (Winsock " +
            std::to_string(WSAGetLastError()) + ").";
        return false;
    }

    process.pending_command = command;
    process.command_pending = true;
    process.has_command_result = false;
    error.clear();
    return true;
}

bool request_global_position_stream(RunningProcess& process) {
    std::array<float, 7> parameters{};
    parameters[0] = 33.0f; // GLOBAL_POSITION_INT
    parameters[1] = 200000.0f; // 5 Hz
    const std::vector<unsigned char> packet = make_command_long_packet(process, 511, parameters);
    const int sent = sendto(process.telemetry_socket, reinterpret_cast<const char*>(packet.data()),
        static_cast<int>(packet.size()), 0, reinterpret_cast<const sockaddr*>(&process.sitl_endpoint),
        sizeof(process.sitl_endpoint));
    if (sent == SOCKET_ERROR || sent != static_cast<int>(packet.size())) {
        process.position_stream_request_error = WSAGetLastError();
        return false;
    }
    return true;
}

DIS::EntityType make_entity_type(unsigned char domain, unsigned char category = 0, unsigned char kind = 1) {
    DIS::EntityType type;
    type.setEntityKind(kind);
    type.setDomain(domain);
    type.setCountry(0);
    type.setCategory(category);
    type.setSubcategory(0);
    type.setSpecific(0);
    type.setExtra(0);
    return type;
}

uint32_t current_dis_timestamp() {
    FILETIME file_time{};
    GetSystemTimeAsFileTime(&file_time);
    const uint64_t ticks = (static_cast<uint64_t>(file_time.dwHighDateTime) << 32) | file_time.dwLowDateTime;
    constexpr uint64_t ticks_per_hour = 3600ULL * 10'000'000ULL;
    const uint64_t ticks_this_hour = ticks % ticks_per_hour;
    const uint64_t dis_ticks = ticks_this_hour * 0x7fffffffULL / ticks_per_hour;
    return static_cast<uint32_t>((dis_ticks << 1) | 1ULL); // Absolute time flag.
}

std::vector<char> serialize_entity_state(const RunningProcess& process, const MainConfig& config,
                                         float vx, float vy, float vz,
                                         double x, double y, double z) {
    DIS::EntityStatePdu pdu;
    pdu.setProtocolVersion(7);
    pdu.setExerciseID(static_cast<unsigned char>(std::clamp(config.exercise_id, 0, 255)));
    pdu.setPduType(1); // Entity State
    pdu.setProtocolFamily(1); // Entity Information
    pdu.setTimestamp(current_dis_timestamp());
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
    const bool surface_vehicle = process.vehicle_type == VehicleType::Boat || process.vehicle_type == VehicleType::Car;
    const unsigned char domain = surface_vehicle ? 3 : 2;
    const unsigned char category = process.vehicle_type == VehicleType::Copter ? 50 : 0; // Unmanned Air Vehicle
    pdu.setEntityType(make_entity_type(domain, category));
    pdu.setAlternativeEntityType(make_entity_type(0, 0, 0));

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
        if (message_id == 0 && payload_length >= 9) { // HEARTBEAT
            process.mavlink_custom_mode = read_u32(payload);
            process.mavlink_base_mode = payload[6];
            process.armed = (process.mavlink_base_mode & 0x80) != 0;
            process.has_heartbeat = true;
            if (!process.position_stream_request_attempted) {
                process.position_stream_request_attempted = true;
                process.position_stream_requested = request_global_position_stream(process);
            }
        } else if (message_id == 33 && payload_length >= 16) { // GLOBAL_POSITION_INT
            process.latitude = read_i32(payload + 4) * 1.0e-7;
            process.longitude = read_i32(payload + 8) * 1.0e-7;
            process.altitude = read_i32(payload + 12) * 0.001;
            process.north = payload_length >= 22 ? read_i16(payload + 20) * 0.01 : 0.0;
            process.east = payload_length >= 24 ? read_i16(payload + 22) * 0.01 : 0.0;
            process.down = payload_length >= 26 ? read_i16(payload + 24) * 0.01 : 0.0;
            process.has_position = true;
            publish_entity_state(process, config);
        } else if (message_id == 30 && payload_length >= 16) { // ATTITUDE
            process.roll = read_float(payload + 4);
            process.pitch = read_float(payload + 8);
            process.yaw = read_float(payload + 12);
        } else if (message_id == 77 && payload_length >= 3) { // COMMAND_ACK
            if (process.command_pending && read_u16(payload) == process.pending_command) {
                process.last_command_result = payload[2];
                process.has_command_result = true;
                process.command_pending = false;
            }
        }
        i += packet_length;
    }
}

bool send_flight_mode_command(RunningProcess& process, uint32_t custom_mode, std::string& error) {
    std::array<float, 7> parameters{};
    parameters[0] = 1.0f; // MAV_MODE_FLAG_CUSTOM_MODE_ENABLED
    parameters[1] = static_cast<float>(custom_mode);
    return send_command_long(process, 176, parameters, error); // MAV_CMD_DO_SET_MODE
}

bool send_arm_command(RunningProcess& process, bool arm, std::string& error) {
    std::array<float, 7> parameters{};
    parameters[0] = arm ? 1.0f : 0.0f;
    return send_command_long(process, 400, parameters, error); // MAV_CMD_COMPONENT_ARM_DISARM
}

bool send_rc_override(RunningProcess& process, const std::array<uint16_t, 8>& channels, std::string& error) {
    if (process.telemetry_socket == INVALID_SOCKET || !process.has_sitl_endpoint) {
        error = "Waiting for MAVLink telemetry from " + process.name + ".";
        return false;
    }

    // MAVLink 2 RC_CHANNELS_OVERRIDE (message 70, CRC extra 124).
    std::array<unsigned char, 18> payload{};
    for (size_t i = 0; i < channels.size(); ++i) {
        payload[i * 2] = static_cast<unsigned char>(channels[i] & 0xff);
        payload[i * 2 + 1] = static_cast<unsigned char>(channels[i] >> 8);
    }
    payload[16] = static_cast<unsigned char>(process.sysid);
    payload[17] = 1; // MAV_COMP_ID_AUTOPILOT1

    std::vector<unsigned char> packet;
    packet.reserve(30);
    packet.push_back(0xFD);
    packet.push_back(static_cast<unsigned char>(payload.size()));
    packet.push_back(0); // incompatibility flags
    packet.push_back(0); // compatibility flags
    packet.push_back(outbound_sequence++);
    packet.push_back(255); // ground station system ID
    packet.push_back(190); // ground station component ID
    packet.push_back(70); packet.push_back(0); packet.push_back(0); // message ID
    packet.insert(packet.end(), payload.begin(), payload.end());
    uint16_t crc = 0xffff;
    for (size_t i = 1; i < packet.size(); ++i) crc = accumulate_crc(packet[i], crc);
    crc = accumulate_crc(124, crc);
    append_u16_le(packet, crc);

    const int sent = sendto(process.telemetry_socket, reinterpret_cast<const char*>(packet.data()),
        static_cast<int>(packet.size()), 0, reinterpret_cast<const sockaddr*>(&process.sitl_endpoint),
        sizeof(process.sitl_endpoint));
    if (sent == SOCKET_ERROR || sent != static_cast<int>(packet.size())) {
        error = "Could not send RC input to " + process.name + " (Winsock " +
            std::to_string(WSAGetLastError()) + ").";
        return false;
    }
    error.clear();
    return true;
}
} // namespace ArduHarness

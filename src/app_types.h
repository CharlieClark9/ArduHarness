#pragma once

#include <winsock2.h>
#include <Windows.h>

#include <cstdint>
#include <string>

enum class VehicleType { Plane, Copter, Helicopter, Boat, Car };

struct Vehicle {
    std::string name = "Plane 1";
    VehicleType type = VehicleType::Plane;
    std::string model = "plane";
    std::string param_file;
    bool mavlink_forward = true;
    std::string mavlink_ip = "127.0.0.1";
    int mavlink_port = 14550;
    int instance = 0;
    int sysid = 1;
    double latitude = 0;
    double longitude = 0;
    double altitude = 0;
    double heading = 0;
};

struct MainConfig {
    bool dis_enabled = false;
    std::string dis_ip = "127.0.0.1";
    int dis_port = 3000;
    int dis_site = 1;
    int dis_application = 1;
    int exercise_id = 1;
    double wind_speed = 0.0;
    double wind_direction = 0.0;
    double wind_gust = 0.0;
};

struct PipeReader {
    HANDLE handle = nullptr;
    std::string pending;
    const char* stream = "stdout";
};

struct RunningProcess {
    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    std::string name;
    int instance = 0;
    int sysid = 1;
    VehicleType vehicle_type = VehicleType::Plane;
    bool mavlink_forward = true;
    std::string mavlink_ip = "127.0.0.1";
    int mavlink_port = 14550;
    bool running = true;
    PipeReader out;
    PipeReader err;
    SOCKET telemetry_socket = INVALID_SOCKET;
    unsigned short telemetry_port = 0;
    sockaddr_in sitl_endpoint{};
    bool has_sitl_endpoint = false;
    bool has_received_telemetry_packet = false;
    uint32_t mavlink_custom_mode = 0;
    unsigned char mavlink_base_mode = 0;
    bool has_heartbeat = false;
    bool position_stream_request_attempted = false;
    bool position_stream_requested = false;
    int position_stream_request_error = 0;
    bool armed = false;
    uint16_t pending_command = 0;
    bool command_pending = false;
    uint8_t last_command_result = 0;
    bool has_command_result = false;
    double latitude = 0, longitude = 0, altitude = 0;
    double north = 0, east = 0, down = 0;
    double roll = 0, pitch = 0, yaw = 0;
    bool has_position = false;

    ~RunningProcess() {
        if (thread) CloseHandle(thread);
        if (process) CloseHandle(process);
        if (out.handle) CloseHandle(out.handle);
        if (err.handle) CloseHandle(err.handle);
        if (telemetry_socket != INVALID_SOCKET) closesocket(telemetry_socket);
    }
};

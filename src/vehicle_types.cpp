#include "vehicle_types.h"

#include <stdexcept>

std::vector<FlightModeOption> vehicle_flight_modes(VehicleType type) {
    switch (type) {
    case VehicleType::Plane:
        return {{"Manual", 0}, {"Circle", 1}, {"Stabilize", 2}, {"FBWA", 5}, {"FBWB", 6},
            {"Cruise", 7}, {"Auto", 10}, {"RTL", 11}, {"Loiter", 12}, {"Takeoff", 13}, {"Guided", 15}};
    case VehicleType::Boat:
    case VehicleType::Car:
        return {{"Manual", 0}, {"Acro", 1}, {"Steering", 3}, {"Hold", 4}, {"Loiter", 5},
            {"Auto", 10}, {"RTL", 11}, {"Smart RTL", 12}, {"Guided", 15}};
    case VehicleType::Copter:
    case VehicleType::Helicopter:
        return {{"Stabilize", 0}, {"Acro", 1}, {"Alt Hold", 2}, {"Auto", 3}, {"Guided", 4},
            {"Loiter", 5}, {"RTL", 6}, {"Circle", 7}, {"Land", 9}, {"PosHold", 16},
            {"Brake", 17}, {"Smart RTL", 21}};
    }
    return {};
}

std::string vehicle_flight_mode_name(VehicleType type, uint32_t custom_mode) {
    for (const FlightModeOption& mode : vehicle_flight_modes(type))
        if (mode.custom_mode == custom_mode) return mode.name;
    return "Mode " + std::to_string(custom_mode);
}

const char* vehicle_type_name(VehicleType type) {
    switch (type) {
    case VehicleType::Plane: return "Plane";
    case VehicleType::Copter: return "Copter";
    case VehicleType::Helicopter: return "Helicopter";
    case VehicleType::Boat: return "Boat";
    case VehicleType::Car: return "Car / Rover";
    }
    return "Plane";
}

VehicleType parse_vehicle_type(const std::string& value) {
    if (value == "Plane") return VehicleType::Plane;
    if (value == "Copter") return VehicleType::Copter;
    if (value == "Helicopter") return VehicleType::Helicopter;
    if (value == "Boat") return VehicleType::Boat;
    if (value == "Car / Rover") return VehicleType::Car;
    throw std::runtime_error("unknown vehicle type: " + value);
}

std::string default_model(VehicleType type) {
    switch (type) {
    case VehicleType::Plane: return "plane";
    case VehicleType::Copter: return "quad";
    case VehicleType::Helicopter: return "heli";
    case VehicleType::Boat: return "sailboat";
    case VehicleType::Car: return "rover";
    }
    return "plane";
}

std::wstring vehicle_executable_name(VehicleType type) {
    switch (type) {
    case VehicleType::Plane: return L"ArduPlane.exe";
    case VehicleType::Copter: return L"ArduCopter.exe";
    case VehicleType::Helicopter: return L"ArduHeli.exe";
    case VehicleType::Boat:
    case VehicleType::Car: return L"ArduRover.exe";
    }
    return L"ArduPlane.exe";
}

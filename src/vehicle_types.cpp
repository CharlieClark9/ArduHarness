#include "vehicle_types.h"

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
    if (value == "Copter") return VehicleType::Copter;
    if (value == "Helicopter") return VehicleType::Helicopter;
    if (value == "Boat") return VehicleType::Boat;
    if (value == "Car / Rover") return VehicleType::Car;
    return VehicleType::Plane;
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

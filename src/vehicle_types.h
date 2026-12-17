#pragma once

#include "app_types.h"

#include <cstdint>
#include <string>
#include <vector>

struct FlightModeOption {
    const char* name;
    uint32_t custom_mode;
};

const char* vehicle_type_name(VehicleType type);
VehicleType parse_vehicle_type(const std::string& value);
std::string default_model(VehicleType type);
std::wstring vehicle_executable_name(VehicleType type);
std::vector<FlightModeOption> vehicle_flight_modes(VehicleType type);
std::string vehicle_flight_mode_name(VehicleType type, uint32_t custom_mode);

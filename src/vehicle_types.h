#pragma once

#include "app_types.h"

#include <string>

const char* vehicle_type_name(VehicleType type);
VehicleType parse_vehicle_type(const std::string& value);
std::string default_model(VehicleType type);
std::wstring vehicle_executable_name(VehicleType type);

#pragma once

#include "app_types.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct _SDL_Joystick;
typedef struct _SDL_Joystick SDL_Joystick;

struct ControllerState {
    SDL_Joystick* joystick = nullptr;
    int vehicle = -1;
    int device = -1;
    std::array<int, 4> axes = {0, 1, 2, 3};
    std::array<bool, 4> invert = {false, true, false, false};
    std::array<float, 16> axis_values{};
    bool enabled = false;
    int rc_control_instance = -1;
    ULONGLONG last_rc_send = 0;
    float deadzone = 0.04f;
};

bool supports_direct_control_mode(VehicleType type, uint32_t custom_mode);
std::optional<std::string> service_controller(
    ControllerState& controller, const std::vector<Vehicle>& vehicles,
    const std::vector<std::unique_ptr<RunningProcess>>& processes);

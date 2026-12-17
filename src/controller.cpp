#include "controller.h"

#include "telemetry_bridge.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>

namespace {
RunningProcess* find_running_process(
    int instance, const std::vector<std::unique_ptr<RunningProcess>>& processes) {
    const auto process = std::find_if(processes.begin(), processes.end(), [instance](const auto& candidate) {
        return candidate->running && candidate->instance == instance;
    });
    return process == processes.end() ? nullptr : process->get();
}

float value_for_role(const ControllerState& controller, int role, int axis_count) {
    const int axis = controller.axes[role];
    if (!controller.joystick || axis < 0 || axis >= axis_count) return 0.0f;

    float value = controller.axis_values[axis] * (controller.invert[role] ? -1.0f : 1.0f);
    if (role != 2) {
        const float magnitude = std::fabs(value);
        if (magnitude <= controller.deadzone) return 0.0f;
        value = std::copysign((magnitude - controller.deadzone) / (1.0f - controller.deadzone), value);
    }
    return std::clamp(value, -1.0f, 1.0f);
}
}

bool supports_direct_control_mode(VehicleType type, uint32_t custom_mode) {
    if (custom_mode == 1) return type != VehicleType::Plane;
    if (custom_mode == 0) return type == VehicleType::Plane || type == VehicleType::Boat || type == VehicleType::Car;
    return false;
}

std::optional<std::string> service_controller(
    ControllerState& controller, const std::vector<Vehicle>& vehicles,
    const std::vector<std::unique_ptr<RunningProcess>>& processes) {
    if (controller.joystick && !SDL_JoystickGetAttached(controller.joystick)) {
        SDL_JoystickClose(controller.joystick);
        controller.joystick = nullptr;
        controller.device = -1;
        controller.enabled = false;
    }

    RunningProcess* process = controller.vehicle >= 0 && controller.vehicle < static_cast<int>(vehicles.size())
        ? find_running_process(vehicles[controller.vehicle].instance, processes) : nullptr;
    const bool direct_control = process && process->has_heartbeat &&
        supports_direct_control_mode(process->vehicle_type, process->mavlink_custom_mode);
    bool active = controller.enabled && controller.joystick && direct_control;
    if (controller.enabled && !active) controller.enabled = false;

    if (controller.rc_control_instance >= 0 &&
        (!active || !process || process->instance != controller.rc_control_instance)) {
        if (process && process->instance != controller.rc_control_instance) {
            controller.enabled = false;
            active = false;
        }
        if (RunningProcess* previous = find_running_process(controller.rc_control_instance, processes)) {
            std::array<uint16_t, 8> released{};
            std::string ignored;
            ArduHarness::send_rc_override(*previous, released, ignored);
        }
        controller.rc_control_instance = -1;
    }
    if (!active) return std::nullopt;

    const ULONGLONG now = GetTickCount64();
    if (now - controller.last_rc_send < 50) return std::nullopt;
    controller.last_rc_send = now;

    SDL_JoystickUpdate();
    const int axis_count = std::min(SDL_JoystickNumAxes(controller.joystick),
        static_cast<int>(controller.axis_values.size()));
    for (int axis = 0; axis < axis_count; ++axis)
        controller.axis_values[axis] = std::clamp(SDL_JoystickGetAxis(controller.joystick, axis) / 32767.0f, -1.0f, 1.0f);

    std::array<uint16_t, 8> channels{};
    for (int role = 0; role < 4; ++role) {
        if (controller.axes[role] < 0 || controller.axes[role] >= axis_count) continue;
        channels[role] = static_cast<uint16_t>(std::lround(1500.0f + value_for_role(controller, role, axis_count) * 500.0f));
    }

    std::string error;
    if (!ArduHarness::send_rc_override(*process, channels, error)) {
        controller.enabled = false;
        return error;
    }
    controller.rc_control_instance = process->instance;
    return std::nullopt;
}

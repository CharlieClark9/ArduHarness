#pragma once

#include "app_types.h"

#include <cstddef>
#include <cstdint>
#include <array>
#include <string>

namespace ArduHarness {
void handle_mavlink(RunningProcess& process, const unsigned char* data, size_t length,
                    const sockaddr_in& sender, const MainConfig& config);
bool send_flight_mode_command(RunningProcess& process, uint32_t custom_mode, std::string& error);
bool send_arm_command(RunningProcess& process, bool arm, std::string& error);
bool send_rc_override(RunningProcess& process, const std::array<uint16_t, 8>& channels, std::string& error);
}

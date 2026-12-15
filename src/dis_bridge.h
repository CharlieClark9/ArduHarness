#pragma once

#include "app_types.h"

#include <cstddef>

namespace ArduHarness {
void handle_mavlink(RunningProcess& process, const unsigned char* data, size_t length,
                    const sockaddr_in& sender, const MainConfig& config);
}

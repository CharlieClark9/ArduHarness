#pragma once

#include "app_types.h"

#include <filesystem>
#include <string>
#include <vector>

namespace ConfigStore {
bool save(const std::filesystem::path& path, const MainConfig& settings,
          const std::vector<Vehicle>& vehicles, std::string& error);
bool load(const std::filesystem::path& path, MainConfig& settings,
          std::vector<Vehicle>& vehicles, std::string& error);
}

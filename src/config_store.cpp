#include "config_store.h"

#include "vehicle_types.h"

#include <fstream>
#include <nlohmann/json.hpp>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace {
using json = nlohmann::json;

MainConfig read_settings(const json& settings) {
    MainConfig result;
    result.dis_enabled = settings.value("dis_enabled", false);
    result.dis_ip = settings.value("dis_ip", std::string("127.0.0.1"));
    result.dis_port = settings.value("dis_port", 3000);
    result.dis_site = settings.value("dis_site", 1);
    result.dis_application = settings.value("dis_application", 1);
    result.exercise_id = settings.value("exercise_id", 1);
    result.wind_speed = settings.value("wind_speed", 0.0);
    result.wind_direction = settings.value("wind_direction", 0.0);
    result.wind_gust = settings.value("wind_gust", 0.0);
    return result;
}
}

namespace ConfigStore {
bool save(const std::filesystem::path& path, const MainConfig& settings,
          const std::vector<Vehicle>& vehicles, std::string& error) {
    try {
        json root;
        root["version"] = 2;
        root["main_settings"] = {
            {"dis_enabled", settings.dis_enabled},
            {"dis_ip", settings.dis_ip}, {"dis_port", settings.dis_port},
            {"dis_site", settings.dis_site}, {"dis_application", settings.dis_application},
            {"exercise_id", settings.exercise_id}, {"wind_speed", settings.wind_speed},
            {"wind_direction", settings.wind_direction}, {"wind_gust", settings.wind_gust}
        };
        root["vehicles"] = json::array();
        for (const auto& vehicle : vehicles) {
            root["vehicles"].push_back({{"name", vehicle.name}, {"type", vehicle_type_name(vehicle.type)},
                {"model", vehicle.model}, {"param_file", vehicle.param_file}, {"instance", vehicle.instance},
                {"sysid", vehicle.sysid},
                {"mavlink_forward", vehicle.mavlink_forward}, {"mavlink_ip", vehicle.mavlink_ip},
                {"mavlink_port", vehicle.mavlink_port},
                {"latitude", vehicle.latitude}, {"longitude", vehicle.longitude},
                {"altitude", vehicle.altitude}, {"heading", vehicle.heading}});
        }
        std::ofstream output(path, std::ios::binary);
        if (!output) throw std::runtime_error("could not open file for writing");
        output << root.dump(2) << '\n';
        if (!output) throw std::runtime_error("could not write fleet file");
        error.clear();
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

bool load(const std::filesystem::path& path, MainConfig& settings,
          std::vector<Vehicle>& vehicles, std::string& error) {
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("could not open file");
        const json root = json::parse(input);
        const int version = root.value("version", 1);
        MainConfig loaded_settings = settings;
        bool legacy_mavlink_forward = true;
        std::string legacy_mavlink_ip = "127.0.0.1";
        int legacy_mavlink_port = 14550;
        if (root.contains("main_settings")) {
            const auto& main_settings = root.at("main_settings");
            loaded_settings = read_settings(main_settings);
            legacy_mavlink_forward = main_settings.value("mavlink_forward", true);
            legacy_mavlink_ip = main_settings.value("mavlink_ip", std::string("127.0.0.1"));
            legacy_mavlink_port = main_settings.value("mavlink_port", 14550);
        }

        std::vector<Vehicle> loaded;
        for (const auto& item : root.at("vehicles")) {
            Vehicle vehicle;
            vehicle.name = item.value("name", std::string("Platform"));
            vehicle.type = parse_vehicle_type(item.value("type", std::string("Plane")));
            vehicle.model = item.value("model", default_model(vehicle.type));
            vehicle.param_file = item.value("param_file", std::string{});
            vehicle.mavlink_forward = item.value("mavlink_forward", legacy_mavlink_forward);
            vehicle.mavlink_ip = item.value("mavlink_ip", legacy_mavlink_ip);
            vehicle.mavlink_port = item.value("mavlink_port", legacy_mavlink_port);
            vehicle.instance = item.value("instance", static_cast<int>(loaded.size()));
            vehicle.sysid = item.value("sysid", version < 2 ? vehicle.instance + 1 :
                static_cast<int>(loaded.size()) + 1);
            vehicle.latitude = item.value("latitude", 0.0);
            vehicle.longitude = item.value("longitude", 0.0);
            vehicle.altitude = item.value("altitude", 0.0);
            vehicle.heading = item.value("heading", 0.0);
            loaded.push_back(std::move(vehicle));
        }
        if (loaded.size() > 64) throw std::runtime_error("a fleet can have at most 64 platforms");
        for (std::size_t i = 0; i < loaded.size(); ++i) {
            if (loaded[i].instance < 0 || loaded[i].instance > 40000)
                throw std::runtime_error("SITL instance numbers must be between 0 and 40000");
            if (loaded[i].sysid < 1 || loaded[i].sysid > 255)
                throw std::runtime_error("MAVLink sysIDs must be between 1 and 255");
            for (std::size_t j = i + 1; j < loaded.size(); ++j) {
                if (loaded[i].instance == loaded[j].instance)
                    throw std::runtime_error("every platform must have a unique SITL instance number");
                if (loaded[i].sysid == loaded[j].sysid)
                    throw std::runtime_error("every platform must have a unique MAVLink sysID");
            }
        }
        settings = std::move(loaded_settings);
        vehicles = std::move(loaded);
        error.clear();
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}
}

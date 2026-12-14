#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <Windows.h>
#include <commdlg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

#ifndef ARDUHARNESS_SOURCE_DIR
#define ARDUHARNESS_SOURCE_DIR "."
#endif

enum class VehicleType { Plane, Copter, Helicopter, Boat, Car };

const char* type_name(VehicleType type) {
    switch (type) {
    case VehicleType::Plane: return "Plane";
    case VehicleType::Copter: return "Copter";
    case VehicleType::Helicopter: return "Helicopter";
    case VehicleType::Boat: return "Boat";
    case VehicleType::Car: return "Car / Rover";
    }
    return "Plane";
}

VehicleType parse_type(const std::string& value) {
    if (value == "Copter") return VehicleType::Copter;
    if (value == "Helicopter") return VehicleType::Helicopter;
    if (value == "Boat") return VehicleType::Boat;
    if (value == "Car / Rover") return VehicleType::Car;
    return VehicleType::Plane;
}

std::string model_default(VehicleType type) {
    switch (type) {
    case VehicleType::Plane: return "plane";
    case VehicleType::Copter: return "quad";
    case VehicleType::Helicopter: return "heli";
    case VehicleType::Boat: return "sailboat";
    case VehicleType::Car: return "rover";
    }
    return "plane";
}

std::wstring executable_name(VehicleType type) {
    switch (type) {
    case VehicleType::Plane: return L"ArduPlane.exe";
    case VehicleType::Copter: return L"ArduCopter.exe";
    case VehicleType::Helicopter: return L"ArduHeli.exe";
    case VehicleType::Boat:
    case VehicleType::Car: return L"ArduRover.exe";
    }
    return L"ArduPlane.exe";
}

struct Vehicle {
    std::string name = "Plane 1";
    VehicleType type = VehicleType::Plane;
    std::string model = "plane";
    std::string param_file;
    int instance = 0;
    double latitude = 0;
    double longitude = 0;
    double altitude = 0;
    double heading = 0;
};

struct PipeReader {
    HANDLE handle = nullptr;
    std::string pending;
    const char* stream = "stdout";
};

struct RunningProcess {
    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    std::string name;
    int instance = 0;
    bool running = true;
    PipeReader out;
    PipeReader err;

    ~RunningProcess() {
        if (thread) CloseHandle(thread);
        if (process) CloseHandle(process);
        if (out.handle) CloseHandle(out.handle);
        if (err.handle) CloseHandle(err.handle);
    }
};

std::vector<Vehicle> vehicles;
std::vector<std::unique_ptr<RunningProcess>> processes;
std::vector<std::string> log_lines;
std::string status = "Configure a platform, choose its parameter file, then start SITL.";
fs::path app_dir;
bool scroll_log_to_bottom = true;
int selected_vehicle = -1;

std::wstring widen(const std::string& value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    if (count <= 0) return {};
    std::wstring result(static_cast<size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, result.data(), count);
    result.resize(static_cast<size_t>(count - 1));
    return result;
}

std::string narrow(const std::wstring& value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string result(static_cast<size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, result.data(), count, nullptr, nullptr);
    result.resize(static_cast<size_t>(count - 1));
    return result;
}

std::string system_to_utf8(const std::string& value) {
    if (value.empty()) return {};
    const int wide_count = MultiByteToWideChar(CP_ACP, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (wide_count <= 0) return value;
    std::wstring wide(static_cast<size_t>(wide_count), L'\0');
    MultiByteToWideChar(CP_ACP, 0, value.data(), static_cast<int>(value.size()), wide.data(), wide_count);
    const int utf8_count = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_count, nullptr, 0, nullptr, nullptr);
    if (utf8_count <= 0) return value;
    std::string result(static_cast<size_t>(utf8_count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_count, result.data(), utf8_count, nullptr, nullptr);
    return result;
}

std::wstring quote_arg(const std::wstring& arg) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') { ++slashes; continue; }
        if (ch == L'"') {
            out.append(slashes * 2 + 1, L'\\');
            out.push_back(ch);
            slashes = 0;
            continue;
        }
        out.append(slashes, L'\\');
        slashes = 0;
        out.push_back(ch);
    }
    out.append(slashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::optional<fs::path> choose_file(bool save, const wchar_t* filter, const wchar_t* extension) {
    std::array<wchar_t, 32768> file{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = glfwGetWin32Window(glfwGetCurrentContext());
    dialog.lpstrFile = file.data();
    dialog.nMaxFile = static_cast<DWORD>(file.size());
    dialog.lpstrFilter = filter;
    dialog.nFilterIndex = 1;
    dialog.lpstrDefExt = extension;
    dialog.Flags = OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))) return std::nullopt;
    return fs::path(file.data());
}

fs::path sitl_bin_dir() {
    const fs::path project_bin = fs::path(ARDUHARNESS_SOURCE_DIR) / L"sitl" / L"bin";
    if (fs::exists(project_bin)) return project_bin;
    return app_dir / L"sitl" / L"bin";
}

fs::path executable_path(VehicleType type) {
    const fs::path name = executable_name(type);
    const fs::path project_path = fs::path(ARDUHARNESS_SOURCE_DIR) / L"sitl" / L"bin" / name;
    if (fs::is_regular_file(project_path)) return project_path;
    return app_dir / L"sitl" / L"bin" / name;
}

void append_log(std::string line) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char stamp[32]{};
    sprintf_s(stamp, "%02u:%02u:%02u.%03u", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    log_lines.push_back(std::string("[") + stamp + "] " + std::move(line));
    if (log_lines.size() > 12000) log_lines.erase(log_lines.begin(), log_lines.begin() + 2000);
    scroll_log_to_bottom = true;
}

void append_pipe_lines(RunningProcess& process, PipeReader& pipe, const std::string& bytes, bool flush = false) {
    pipe.pending += bytes;
    size_t newline = 0;
    while ((newline = pipe.pending.find('\n')) != std::string::npos) {
        std::string line = pipe.pending.substr(0, newline);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pipe.pending.erase(0, newline + 1);
        append_log("[" + process.name + "][" + pipe.stream + "] " + system_to_utf8(line));
    }
    if (flush && !pipe.pending.empty()) {
        append_log("[" + process.name + "][" + pipe.stream + "] " + system_to_utf8(pipe.pending));
        pipe.pending.clear();
    }
}

void read_pipe(RunningProcess& process, PipeReader& pipe, bool flush = false) {
    if (pipe.handle) {
        for (;;) {
            DWORD available = 0;
            if (!PeekNamedPipe(pipe.handle, nullptr, 0, nullptr, &available, nullptr) || available == 0) break;
            std::array<char, 4096> buffer{};
            DWORD read = 0;
            const DWORD amount = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            if (!ReadFile(pipe.handle, buffer.data(), amount, &read, nullptr) || read == 0) break;
            append_pipe_lines(process, pipe, std::string(buffer.data(), read));
        }
    }
    if (flush) append_pipe_lines(process, pipe, {}, true);
}

std::string home_argument(const Vehicle& vehicle) {
    return std::to_string(vehicle.latitude) + "," + std::to_string(vehicle.longitude) + "," +
           std::to_string(vehicle.altitude) + "," + std::to_string(vehicle.heading);
}

std::optional<std::string> validate_vehicle(const Vehicle& vehicle) {
    if (vehicle.name.empty()) return "Every platform needs a name.";
    if (vehicle.model.empty()) return "Enter a SITL model for " + vehicle.name + ".";
    if (!vehicle.param_file.empty() && !fs::is_regular_file(fs::u8path(vehicle.param_file)))
        return "The selected parameter file for " + vehicle.name + " cannot be found.";
    if (!fs::is_regular_file(executable_path(vehicle.type)))
        return "Missing SITL executable: " + narrow(executable_path(vehicle.type).wstring());
    if (!std::isfinite(vehicle.latitude) || vehicle.latitude < -90 || vehicle.latitude > 90 ||
        !std::isfinite(vehicle.longitude) || vehicle.longitude < -180 || vehicle.longitude > 180 ||
        !std::isfinite(vehicle.altitude) || !std::isfinite(vehicle.heading) ||
        vehicle.heading < 0 || vehicle.heading >= 360)
        return "Check home latitude, longitude, altitude, and heading for " + vehicle.name + ".";
    if (vehicle.instance < 0) return "SITL instance numbers must be zero or greater.";
    return std::nullopt;
}

bool start_vehicle(const Vehicle& vehicle) {
    if (const auto error = validate_vehicle(vehicle)) {
        status = *error;
        append_log("ERROR: " + *error);
        return false;
    }
    for (const auto& process : processes) {
        if (process->running && process->instance == vehicle.instance) {
            status = "SITL instance " + std::to_string(vehicle.instance) + " is already running.";
            append_log("ERROR: " + status);
            return false;
        }
    }

    const fs::path work_dir = app_dir / L"sitl" / L"instances" /
        (L"instance_" + std::to_wstring(vehicle.instance));
    std::error_code ec;
    fs::create_directories(work_dir, ec);
    if (ec) {
        status = "Could not create SITL working folder: " + narrow(work_dir.wstring());
        append_log("ERROR: " + status);
        return false;
    }

    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE out_read = nullptr, out_write = nullptr, err_read = nullptr, err_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &security, 0) ||
        !CreatePipe(&err_read, &err_write, &security, 0)) {
        if (out_read) CloseHandle(out_read);
        if (out_write) CloseHandle(out_write);
        if (err_read) CloseHandle(err_read);
        if (err_write) CloseHandle(err_write);
        status = "Could not create output pipes (Windows error " + std::to_string(GetLastError()) + ").";
        append_log("ERROR: " + status);
        return false;
    }
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);
    HANDLE null_input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (null_input == INVALID_HANDLE_VALUE) {
        CloseHandle(out_read); CloseHandle(out_write);
        CloseHandle(err_read); CloseHandle(err_write);
        status = "Could not prepare SITL standard input (Windows error " + std::to_string(GetLastError()) + ").";
        append_log("ERROR: " + status);
        return false;
    }

    const fs::path exe = executable_path(vehicle.type);
    std::wstring command = quote_arg(exe.wstring()) +
        L" --model " + quote_arg(widen(vehicle.model));
    if (!vehicle.param_file.empty()) {
        fs::path defaults = fs::u8path(vehicle.param_file);
        if (defaults.is_relative()) defaults = app_dir / defaults;
        command += L" --defaults " + quote_arg(defaults.wstring());
    }
    command += L" --home " + quote_arg(widen(home_argument(vehicle))) +
        L" --instance " + std::to_wstring(vehicle.instance);
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = out_write;
    startup.hStdError = err_write;
    startup.hStdInput = null_input;
    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(exe.c_str(), mutable_command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, work_dir.c_str(), &startup, &info);
    const DWORD error = GetLastError();
    CloseHandle(out_write);
    CloseHandle(err_write);
    CloseHandle(null_input);
    if (!created) {
        CloseHandle(out_read);
        CloseHandle(err_read);
        status = "Windows could not start " + vehicle.name + " (error " + std::to_string(error) + ").";
        append_log("ERROR: " + status);
        return false;
    }

    auto process = std::make_unique<RunningProcess>();
    process->process = info.hProcess;
    process->thread = info.hThread;
    process->name = vehicle.name;
    process->instance = vehicle.instance;
    process->out = {out_read, {}, "stdout"};
    process->err = {err_read, {}, "stderr"};
    append_log("[" + vehicle.name + "] started " + narrow(exe.filename().wstring()) +
               " (SITL instance " + std::to_string(vehicle.instance) + ")");
    status = "Started " + vehicle.name + " (instance " + std::to_string(vehicle.instance) + ").";
    processes.push_back(std::move(process));
    return true;
}

void stop_process(RunningProcess& process) {
    if (!process.running) return;
    TerminateProcess(process.process, 1);
    WaitForSingleObject(process.process, 1000);
    process.running = false;
    read_pipe(process, process.out, true);
    read_pipe(process, process.err, true);
    append_log("[" + process.name + "] stopped");
}

void stop_instance(int instance) {
    for (auto& process : processes)
        if (process->running && process->instance == instance) stop_process(*process);
}

void stop_all() {
    size_t count = 0;
    for (auto& process : processes) {
        if (!process->running) continue;
        stop_process(*process);
        ++count;
    }
    status = count ? "Stopped " + std::to_string(count) + " SITL process(es)." : "No SITL processes are running.";
}

void refresh_processes() {
    for (auto& process : processes) {
        read_pipe(*process, process->out);
        read_pipe(*process, process->err);
        if (!process->running) continue;
        const DWORD wait = WaitForSingleObject(process->process, 0);
        if (wait == WAIT_OBJECT_0) {
            DWORD exit_code = 0;
            GetExitCodeProcess(process->process, &exit_code);
            process->running = false;
            read_pipe(*process, process->out, true);
            read_pipe(*process, process->err, true);
            append_log("[" + process->name + "] exited with code " + std::to_string(exit_code));
            status = process->name + " exited (code " + std::to_string(exit_code) + ").";
        }
    }
}

bool save_config(const fs::path& path, const std::vector<Vehicle>& items) {
    json root;
    root["version"] = 1;
    root["vehicles"] = json::array();
    for (const auto& v : items) {
        root["vehicles"].push_back({{"name", v.name}, {"type", type_name(v.type)},
            {"model", v.model}, {"param_file", v.param_file}, {"instance", v.instance},
            {"latitude", v.latitude}, {"longitude", v.longitude},
            {"altitude", v.altitude}, {"heading", v.heading}});
    }
    try {
        std::ofstream output(path, std::ios::binary);
        if (!output) throw std::runtime_error("could not open file for writing");
        output << root.dump(2) << '\n';
        status = "Saved fleet to " + narrow(path.wstring());
        append_log(status);
        return true;
    } catch (const std::exception& error) {
        status = "Could not save fleet: " + std::string(error.what());
        append_log("ERROR: " + status);
        return false;
    }
}

bool load_config(const fs::path& path) {
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("could not open file");
        const json root = json::parse(input);
        std::vector<Vehicle> loaded;
        for (const auto& item : root.at("vehicles")) {
            Vehicle v;
            v.name = item.value("name", std::string("Platform"));
            v.type = parse_type(item.value("type", std::string("Plane")));
            v.model = item.value("model", model_default(v.type));
            v.param_file = item.value("param_file", std::string{});
            v.instance = item.value("instance", static_cast<int>(loaded.size()));
            v.latitude = item.value("latitude", 0.0);
            v.longitude = item.value("longitude", 0.0);
            v.altitude = item.value("altitude", 0.0);
            v.heading = item.value("heading", 0.0);
            loaded.push_back(std::move(v));
        }
        if (loaded.size() > 64) throw std::runtime_error("a fleet can have at most 64 platforms");
        for (size_t i = 0; i < loaded.size(); ++i) {
            if (loaded[i].instance < 0) throw std::runtime_error("instance numbers must be nonnegative");
            for (size_t j = i + 1; j < loaded.size(); ++j)
                if (loaded[i].instance == loaded[j].instance)
                    throw std::runtime_error("every platform must have a unique instance number");
        }
        vehicles = std::move(loaded);
        status = "Loaded fleet from " + narrow(path.wstring());
        append_log(status);
        return true;
    } catch (const std::exception& error) {
        status = "Could not load fleet: " + std::string(error.what());
        append_log("ERROR: " + status);
        return false;
    }
}

int next_instance() {
    int value = 0;
    for (const auto& v : vehicles) value = std::max(value, v.instance + 1);
    return value;
}

bool start_all() {
    for (size_t i = 0; i < vehicles.size(); ++i) {
        if (const auto error = validate_vehicle(vehicles[i])) {
            status = *error;
            append_log("ERROR: " + *error);
            return false;
        }
        for (size_t j = i + 1; j < vehicles.size(); ++j) {
            if (vehicles[i].instance == vehicles[j].instance) {
                status = "Every platform needs a unique SITL instance number.";
                append_log("ERROR: " + status);
                return false;
            }
        }
    }
    for (const auto& vehicle : vehicles) start_vehicle(vehicle);
    return true;
}

bool is_running_instance(int instance) {
    return std::any_of(processes.begin(), processes.end(), [instance](const auto& process) {
        return process->running && process->instance == instance;
    });
}

void edit_vehicle(Vehicle& v, size_t index, bool& remove, bool& go_back) {
    ImGui::PushID(static_cast<int>(index));
    if (ImGui::Button("<  All platforms")) go_back = true;
    ImGui::Spacing();
    ImGui::Text("EDIT PLATFORM");
    ImGui::SameLine();
    ImGui::TextDisabled("/  %s", v.name.empty() ? "Unnamed platform" : v.name.c_str());
    ImGui::Separator();
    char name[128]{};
    strncpy_s(name, v.name.c_str(), _TRUNCATE);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("Platform name", name, sizeof(name))) v.name = name;

    const char* types[] = {"Plane", "Copter", "Helicopter", "Boat", "Car / Rover"};
    int selected_type = static_cast<int>(v.type);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("Vehicle type", &selected_type, types, IM_ARRAYSIZE(types))) {
        v.type = static_cast<VehicleType>(selected_type);
        v.model = model_default(v.type);
    }
    char model[128]{};
    strncpy_s(model, v.model.c_str(), _TRUNCATE);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("SITL model", model, sizeof(model))) v.model = model;
    ImGui::TextDisabled("Executable: %s", narrow(executable_name(v.type)).c_str());

    ImGui::SetNextItemWidth(-1);
    ImGui::InputInt("SITL instance / port offset", &v.instance);
    v.instance = std::max(v.instance, 0);
    ImGui::Spacing();
    ImGui::Text("HOME LOCATION");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputDouble("Latitude", &v.latitude, 0.0001, 0.01, "%.7f");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputDouble("Longitude", &v.longitude, 0.0001, 0.01, "%.7f");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputDouble("Altitude (m)", &v.altitude, 1, 10, "%.2f");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputDouble("Heading (degrees)", &v.heading, 1, 10, "%.2f");

    ImGui::Spacing();
    ImGui::Text("PARAMETERS");
    ImGui::TextWrapped("%s", v.param_file.empty() ? "No file selected — SITL built-in defaults will be used." : v.param_file.c_str());
    if (ImGui::Button("Choose parameter file", ImVec2(-1, 34))) {
        constexpr wchar_t filter[] = L"Parameter files (*.parm;*.param;*.txt)\0*.parm;*.param;*.txt\0All files (*.*)\0*.*\0\0";
        if (auto file = choose_file(false, filter, L"parm")) v.param_file = narrow(file->wstring());
    }
    if (!v.param_file.empty() && ImGui::Button("Use SITL defaults", ImVec2(-1, 30))) v.param_file.clear();
    ImGui::Spacing();
    if (ImGui::Button("Start this platform", ImVec2(-1, 38))) start_vehicle(v);
    if (ImGui::Button("Remove platform", ImVec2(-1, 30))) remove = true;
    ImGui::PopID();
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    wchar_t module_path[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, static_cast<DWORD>(std::size(module_path)));
    app_dir = fs::path(std::wstring(module_path, module_path + length)).parent_path();
    std::error_code ec;
    fs::create_directories(app_dir / L"sitl" / L"bin", ec);

    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    GLFWwindow* window = glfwCreateWindow(1500, 900, "ArduHarness - SITL Fleet Launcher", nullptr, nullptr);
    if (!window) { glfwTerminate(); return 1; }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui::GetStyle().WindowRounding = 0;
    ImGui::GetStyle().ChildRounding = 6;
    ImGui::GetStyle().FrameRounding = 4;
    ImGui::GetStyle().GrabRounding = 4;
    ImGui::GetStyle().WindowBorderSize = 0;
    ImGui::GetStyle().Colors[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.071f, 0.090f, 1.0f);
    ImGui::GetStyle().Colors[ImGuiCol_ChildBg] = ImVec4(0.075f, 0.096f, 0.122f, 1.0f);
    ImGui::GetStyle().Colors[ImGuiCol_Border] = ImVec4(0.16f, 0.21f, 0.27f, 1.0f);
    ImGui::GetStyle().Colors[ImGuiCol_FrameBg] = ImVec4(0.10f, 0.13f, 0.17f, 1.0f);
    ImGui::GetStyle().Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.13f, 0.20f, 0.27f, 1.0f);
    ImGui::GetStyle().Colors[ImGuiCol_Button] = ImVec4(0.12f, 0.19f, 0.26f, 1.0f);
    ImGui::GetStyle().Colors[ImGuiCol_ButtonHovered] = ImVec4(0.18f, 0.31f, 0.42f, 1.0f);
    ImGui::GetStyle().Colors[ImGuiCol_Header] = ImVec4(0.12f, 0.19f, 0.26f, 1.0f);
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        refresh_processes();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->Pos);
        ImGui::SetNextWindowSize(viewport->Size);
        constexpr ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
            ImGuiWindowFlags_NoNavFocus;
        ImGui::Begin("ArduHarnessRoot", nullptr, root_flags);

        ImGui::BeginChild("ApplicationBar", ImVec2(0, 62), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
        ImGui::SetCursorPosY(11);
        if (ImGui::Button("+  Platform", ImVec2(112, 36))) {
            Vehicle vehicle;
            vehicle.name = "Platform " + std::to_string(vehicles.size() + 1);
            vehicle.instance = next_instance();
            vehicles.push_back(std::move(vehicle));
            selected_vehicle = -1;
        }
        ImGui::SameLine();
        if (ImGui::Button("Load", ImVec2(70, 36))) {
            constexpr wchar_t filter[] = L"ArduHarness fleet (*.json)\0*.json\0All files (*.*)\0*.*\0\0";
            if (auto file = choose_file(false, filter, L"json")) {
                stop_all();
                if (load_config(*file)) selected_vehicle = -1;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Save", ImVec2(70, 36))) {
            constexpr wchar_t filter[] = L"ArduHarness fleet (*.json)\0*.json\0All files (*.*)\0*.*\0\0";
            if (auto file = choose_file(true, filter, L"json")) save_config(*file, vehicles);
        }
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 184.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.36f, 0.24f, 1.0f));
        if (ImGui::Button("Start all", ImVec2(82, 36))) start_all();
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.39f, 0.18f, 0.20f, 1.0f));
        if (ImGui::Button("Stop all", ImVec2(78, 36))) stop_all();
        ImGui::PopStyleColor();
        ImGui::EndChild();
        ImGui::Separator();

        const float content_height = ImGui::GetContentRegionAvail().y;
        const float left_width = ImGui::GetContentRegionAvail().x * 0.43f;
        ImGui::BeginChild("FleetWorkspace", ImVec2(left_width, content_height), ImGuiChildFlags_Borders);
        if (selected_vehicle >= static_cast<int>(vehicles.size())) selected_vehicle = -1;
        if (selected_vehicle >= 0) {
            bool remove = false;
            bool go_back = false;
            ImGui::BeginChild("EntityEditor", ImVec2(0, 0), ImGuiChildFlags_None);
            edit_vehicle(vehicles[static_cast<size_t>(selected_vehicle)], static_cast<size_t>(selected_vehicle), remove, go_back);
            ImGui::EndChild();
            if (go_back) selected_vehicle = -1;
            if (remove) {
                stop_instance(vehicles[static_cast<size_t>(selected_vehicle)].instance);
                vehicles.erase(vehicles.begin() + selected_vehicle);
                selected_vehicle = -1;
            }
        } else {
            ImGui::Text("Platforms");
            ImGui::Separator();
            ImGui::BeginChild("EntityCards", ImVec2(0, 0), ImGuiChildFlags_None);
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float card_width = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
            for (size_t i = 0; i < vehicles.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::BeginChild("EntityCard", ImVec2(card_width, 116), ImGuiChildFlags_Borders);
                const char* card_name = vehicles[i].name.empty() ? "Unnamed platform" : vehicles[i].name.c_str();
                if (ImGui::Button(card_name, ImVec2(-1, 32))) selected_vehicle = static_cast<int>(i);
                ImGui::TextDisabled("%s  /  %s", type_name(vehicles[i].type), vehicles[i].model.c_str());
                ImGui::Text("Instance %d", vehicles[i].instance);
                if (is_running_instance(vehicles[i].instance)) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.35f, 0.86f, 0.55f, 1.0f), "RUNNING");
                } else {
                    ImGui::SameLine();
                    ImGui::TextDisabled("STOPPED");
                }
                const std::string param_label = vehicles[i].param_file.empty()
                    ? "Built-in parameter defaults" : fs::u8path(vehicles[i].param_file).filename().string();
                ImGui::TextDisabled("%s", param_label.c_str());
                ImGui::EndChild();
                ImGui::PopID();
                if ((i % 2) == 0 && i + 1 < vehicles.size()) ImGui::SameLine();
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SameLine();
        ImGui::BeginChild("OutputWorkspace", ImVec2(0, content_height), ImGuiChildFlags_Borders);
        ImGui::Text("Logs");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 62.0f);
        if (ImGui::SmallButton("Clear")) log_lines.clear();
        ImGui::Separator();
        ImGui::BeginChild("LogScroll", ImVec2(0, -62), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 3));
        for (const auto& line : log_lines) ImGui::TextUnformatted(line.c_str());
        ImGui::PopStyleVar();
        if (scroll_log_to_bottom) ImGui::SetScrollHereY(1.0f);
        scroll_log_to_bottom = false;
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::End();

        ImGui::Render();
        int width = 0, height = 0;
        glfwGetFramebufferSize(window, &width, &height);
        glViewport(0, 0, width, height);
        glClearColor(0.08f, 0.09f, 0.11f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    stop_all();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}

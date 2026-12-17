#include <winsock2.h>
#include <ws2tcpip.h>
#include <MSWSock.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#include <imgui.h>
#include <SDL.h>
#include "app_types.h"
#include "config_store.h"
#include "dis_bridge.h"
#include "vehicle_types.h"
#include <Windows.h>
#include <commdlg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace {

#ifndef ARDUHARNESS_SOURCE_DIR
#define ARDUHARNESS_SOURCE_DIR "."
#endif

std::vector<Vehicle> vehicles;
MainConfig main_config;
std::vector<std::unique_ptr<RunningProcess>> processes;
std::vector<std::string> log_lines;
std::string status = "Configure a platform, choose its parameter file, then start SITL.";
fs::path app_dir;
HANDLE process_job = nullptr;
bool scroll_log_to_bottom = true;
int selected_vehicle = -1;
int controller_vehicle = -1;
int controller_device = -1;
SDL_Joystick* joystick = nullptr;
std::array<int, 4> controller_axis = {0, 1, 2, 3};
std::array<bool, 4> controller_invert = {false, true, false, false};
std::array<float, 16> controller_axis_values{};
bool controller_enabled = false;
int rc_control_instance = -1;
ULONGLONG last_rc_send = 0;
float controller_deadzone = 0.04f;

enum class AppPage { Platforms, Settings, Logs, Controller };
AppPage selected_page = AppPage::Platforms;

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
    const fs::path name = vehicle_executable_name(type);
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

bool valid_ipv4(const std::string& ip) {
    int parts = 0;
    size_t start = 0;
    while (start < ip.size()) {
        const size_t end = ip.find('.', start);
        const size_t stop = end == std::string::npos ? ip.size() : end;
        if (stop == start || stop - start > 3) return false;
        int value = 0;
        for (size_t i = start; i < stop; ++i) {
            if (ip[i] < '0' || ip[i] > '9') return false;
            value = value * 10 + (ip[i] - '0');
        }
        if (value > 255) return false;
        ++parts;
        if (end == std::string::npos) { start = ip.size(); break; }
        start = end + 1;
    }
    return parts == 4 && !ip.empty() && ip.back() != '.';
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
    if (vehicle.instance < 0 || vehicle.instance > 40000)
        return "SITL instance number must be between 0 and 40000.";
    if (vehicle.sysid < 1 || vehicle.sysid > 255)
        return "MAVLink sysID must be between 1 and 255.";
    if (vehicle.mavlink_forward &&
        (!valid_ipv4(vehicle.mavlink_ip) || vehicle.mavlink_port < 1 || vehicle.mavlink_port > 65535))
        return "Enter a valid MAVLink destination IPv4 address and port for " + vehicle.name + ".";
    if (main_config.dis_enabled &&
        (!valid_ipv4(main_config.dis_ip) || main_config.dis_port < 1 || main_config.dis_port > 65535))
        return "Enter a valid DIS destination IPv4 address and port in Network settings.";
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
        if (process->running && process->sysid == vehicle.sysid) {
            status = "MAVLink sysID " + std::to_string(vehicle.sysid) + " is already in use by a running platform.";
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

    const unsigned short local_port = static_cast<unsigned short>(20000 + vehicle.instance);
    SOCKET telemetry = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (telemetry == INVALID_SOCKET) {
        status = "Could not create telemetry socket (Winsock " + std::to_string(WSAGetLastError()) + ").";
        append_log("ERROR: " + status); return false;
    }
    // Windows can report ICMP port-unreachable responses from UDP destinations
    // as WSAECONNRESET on a later recvfrom() using this same socket.
    BOOL report_udp_resets = FALSE;
    DWORD ioctl_bytes = 0;
    if (WSAIoctl(telemetry, SIO_UDP_CONNRESET, &report_udp_resets, sizeof(report_udp_resets),
                 nullptr, 0, &ioctl_bytes, nullptr, nullptr) == SOCKET_ERROR) {
        append_log("[" + vehicle.name + "][UDP] could not disable UDP reset notifications (Winsock " +
                   std::to_string(WSAGetLastError()) + ")");
    }
    sockaddr_in local{}; local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK); local.sin_port = htons(local_port);
    u_long nonblocking = 1;
    if (bind(telemetry, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR ||
        ioctlsocket(telemetry, FIONBIO, &nonblocking) == SOCKET_ERROR) {
        const int error = WSAGetLastError(); closesocket(telemetry);
        status = "Could not bind SITL telemetry port " + std::to_string(local_port) + " (Winsock " + std::to_string(error) + ").";
        append_log("ERROR: " + status); return false;
    }

    const fs::path generated_defaults = work_dir / L"launcher_defaults.parm";
    try {
        std::ofstream output(generated_defaults, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("could not create the generated defaults file");
        if (!vehicle.param_file.empty()) {
            std::ifstream input(fs::u8path(vehicle.param_file), std::ios::binary);
            if (!input) throw std::runtime_error("could not read the selected parameter file");
            output << input.rdbuf() << "\n";
        }
        output << "SIM_WIND_SPD," << main_config.wind_speed << "\n"
               << "SIM_WIND_DIR," << main_config.wind_direction << "\n"
               << "SIM_WIND_TURB," << main_config.wind_gust << "\n";
        if (!output) throw std::runtime_error("could not write wind settings");
    } catch (const std::exception& error) {
        closesocket(telemetry);
        status = std::string("Could not prepare SITL wind settings: ") + error.what();
        append_log("ERROR: " + status);
        return false;
    }

    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE out_read = nullptr, out_write = nullptr, err_read = nullptr, err_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &security, 0) ||
        !CreatePipe(&err_read, &err_write, &security, 0)) {
        closesocket(telemetry);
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
        closesocket(telemetry);
        CloseHandle(out_read); CloseHandle(out_write);
        CloseHandle(err_read); CloseHandle(err_write);
        status = "Could not prepare SITL standard input (Windows error " + std::to_string(GetLastError()) + ").";
        append_log("ERROR: " + status);
        return false;
    }

    const fs::path exe = executable_path(vehicle.type);
    std::wstring command = quote_arg(exe.wstring()) +
        L" --model " + quote_arg(widen(vehicle.model));
    command += L" --defaults " + quote_arg(generated_defaults.wstring());
    command += L" --home " + quote_arg(widen(home_argument(vehicle))) +
        L" --instance " + std::to_wstring(vehicle.instance);
    command += L" --sysid " + std::to_wstring(vehicle.sysid);
    const std::string serial = "udpclient:127.0.0.1:" + std::to_string(local_port);
    command += L" --serial0 " + quote_arg(widen(serial));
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
        closesocket(telemetry);
        status = "Windows could not start " + vehicle.name + " (error " + std::to_string(error) + ").";
        append_log("ERROR: " + status);
        return false;
    }

    if (process_job && !AssignProcessToJobObject(process_job, info.hProcess)) {
        append_log("[" + vehicle.name + "] warning: process could not be attached to the shutdown job (Windows error " +
                   std::to_string(GetLastError()) + ")");
    }

    auto process = std::make_unique<RunningProcess>();
    process->process = info.hProcess;
    process->thread = info.hThread;
    process->name = vehicle.name;
    process->instance = vehicle.instance;
    process->sysid = vehicle.sysid;
    process->vehicle_type = vehicle.type;
    process->mavlink_forward = vehicle.mavlink_forward;
    process->mavlink_ip = vehicle.mavlink_ip;
    process->mavlink_port = vehicle.mavlink_port;
    process->telemetry_socket = telemetry;
    process->telemetry_port = local_port;
    process->out = {out_read, {}, "stdout"};
    process->err = {err_read, {}, "stderr"};
    append_log("[" + vehicle.name + "] started " + narrow(exe.filename().wstring()) +
               " (MAVLink sysID " + std::to_string(vehicle.sysid) + ")");
    status = "Started " + vehicle.name + " (MAVLink sysID " + std::to_string(vehicle.sysid) + ").";
    processes.push_back(std::move(process));
    return true;
}

void close_telemetry_socket(RunningProcess& process) {
    if (process.telemetry_socket == INVALID_SOCKET) return;
    closesocket(process.telemetry_socket);
    process.telemetry_socket = INVALID_SOCKET;
    process.has_sitl_endpoint = false;
}

void stop_process(RunningProcess& process) {
    if (!process.running) return;
    if (WaitForSingleObject(process.process, 0) != WAIT_OBJECT_0) {
        TerminateProcess(process.process, 1);
        DWORD wait_result = WaitForSingleObject(process.process, 3000);
        if (wait_result != WAIT_OBJECT_0 && process_job) {
            TerminateJobObject(process_job, 1);
            wait_result = WaitForSingleObject(process.process, 3000);
        }
        if (wait_result != WAIT_OBJECT_0) {
            status = "Windows did not confirm shutdown of " + process.name + ".";
            append_log("ERROR: " + status);
            return;
        }
    }
    process.running = false;
    close_telemetry_socket(process);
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

void poll_telemetry(RunningProcess& process) {
    if (process.telemetry_socket == INVALID_SOCKET) return;
    std::array<unsigned char, 65536> packet{};
    for (;;) {
        sockaddr_in sender{};
        int sender_length = sizeof(sender);
        const int received = recvfrom(process.telemetry_socket, reinterpret_cast<char*>(packet.data()),
            static_cast<int>(packet.size()), 0, reinterpret_cast<sockaddr*>(&sender), &sender_length);
        if (received == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            if (error != WSAEWOULDBLOCK && error != WSAECONNRESET)
                append_log("[" + process.name + "][UDP] receive error " + std::to_string(error));
            break;
        }
        if (received == 0) break;
        ArduHarness::handle_mavlink(process, packet.data(), static_cast<size_t>(received), sender, main_config);
    }
}

void refresh_processes() {
    for (auto& process : processes) {
        poll_telemetry(*process);
        read_pipe(*process, process->out);
        read_pipe(*process, process->err);
        if (!process->running) continue;
        const DWORD wait = WaitForSingleObject(process->process, 0);
        if (wait == WAIT_OBJECT_0) {
            DWORD exit_code = 0;
            GetExitCodeProcess(process->process, &exit_code);
            process->running = false;
            close_telemetry_socket(*process);
            read_pipe(*process, process->out, true);
            read_pipe(*process, process->err, true);
            append_log("[" + process->name + "] exited with code " + std::to_string(exit_code));
            status = process->name + " exited (code " + std::to_string(exit_code) + ").";
        }
    }
}

int next_instance() {
    int value = 0;
    for (const auto& vehicle : vehicles) value = std::max(value, vehicle.instance + 1);
    return value;
}

int next_sysid() {
    for (int candidate = 1; candidate <= 255; ++candidate) {
        const bool in_use = std::any_of(vehicles.begin(), vehicles.end(), [candidate](const Vehicle& vehicle) {
            return vehicle.sysid == candidate;
        });
        if (!in_use) return candidate;
    }
    return 255;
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
            if (vehicles[i].sysid == vehicles[j].sysid) {
                status = "Every platform needs a unique MAVLink sysID.";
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

void draw_platform_flight_controls(const Vehicle& vehicle);

void draw_editor_section_heading(const char* title, const char* description) {
    ImGui::TextColored(ImVec4(0.42f, 0.72f, 0.92f, 1.0f), "%s", title);
    ImGui::TextDisabled("%s", description);
    ImGui::Separator();
    ImGui::Spacing();
}

void draw_editor_section_heading(const char* title) {
    ImGui::TextColored(ImVec4(0.42f, 0.72f, 0.92f, 1.0f), "%s", title);
    ImGui::Separator();
    ImGui::Spacing();
}

void draw_platform_actions(Vehicle& vehicle) {
    const bool running = is_running_instance(vehicle.instance);
    const float button_width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
    ImGui::BeginDisabled(running);
    if (ImGui::Button("Start platform", ImVec2(button_width, 38))) start_vehicle(vehicle);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!running);
    if (ImGui::Button("Stop platform", ImVec2(button_width, 38))) stop_instance(vehicle.instance);
    ImGui::EndDisabled();
}

void draw_platform_identity_section(Vehicle& vehicle) {
    draw_editor_section_heading("PLATFORM");
    char name[128]{};
    strncpy_s(name, vehicle.name.c_str(), _TRUNCATE);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("Platform name", name, sizeof(name))) vehicle.name = name;

    const char* types[] = {"Plane.exe", "Copter.exe", "Helicopter.exe", "Boat.exe", "Rover.exe"};
    int selected_type = static_cast<int>(vehicle.type);
    char model[128]{};
    strncpy_s(model, vehicle.model.c_str(), _TRUNCATE);

    const float type_width = std::min(230.0f, ImGui::GetContentRegionAvail().x * 0.38f);
    ImGui::SetNextItemWidth(type_width);
    if (ImGui::Combo("Vehicle type", &selected_type, types, IM_ARRAYSIZE(types))) {
        vehicle.type = static_cast<VehicleType>(selected_type);
        vehicle.model = default_model(vehicle.type);
        strncpy_s(model, vehicle.model.c_str(), _TRUNCATE);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("SITL model", model, sizeof(model))) vehicle.model = model;

    ImGui::SetNextItemWidth(180.0f);
    ImGui::InputInt("MAVLink system ID", &vehicle.sysid);
    vehicle.sysid = std::clamp(vehicle.sysid, 1, 255);
}

void draw_platform_flight_section(const Vehicle& vehicle) {
    draw_editor_section_heading("FLIGHT CONTROLS");
    draw_platform_flight_controls(vehicle);
}

void draw_platform_network_section(Vehicle& vehicle) {
    draw_editor_section_heading("MAVLINK OUTPUT");
    ImGui::Checkbox("Forward MAVLink to UDP", &vehicle.mavlink_forward);
    if (vehicle.mavlink_forward) {
        char mav_ip[64]{};
        strncpy_s(mav_ip, vehicle.mavlink_ip.c_str(), _TRUNCATE);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("Destination address", mav_ip, sizeof(mav_ip))) vehicle.mavlink_ip = mav_ip;
        ImGui::SetNextItemWidth(180.0f);
        ImGui::InputInt("UDP port", &vehicle.mavlink_port);
        vehicle.mavlink_port = std::clamp(vehicle.mavlink_port, 1, 65535);
    }
}

void draw_platform_home_section(Vehicle& vehicle) {
    draw_editor_section_heading("HOME LOCATION");
    if (ImGui::BeginTable("HomeLocationFields", 4, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Latitude");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputDouble("##Latitude", &vehicle.latitude, 0.0, 0.0, "%.6f");
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Longitude");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputDouble("##Longitude", &vehicle.longitude, 0.0, 0.0, "%.6f");
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Altitude (m)");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputDouble("##Altitude", &vehicle.altitude, 0.0, 0.0, "%.1f");
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Heading (degrees)");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputDouble("##Heading", &vehicle.heading, 0.0, 0.0, "%.1f");
        ImGui::EndTable();
    }
}

void draw_platform_parameters_section(Vehicle& vehicle) {
    draw_editor_section_heading("PARAMETERS");
    ImGui::TextWrapped("%s", vehicle.param_file.empty()
        ? "No file selected. SITL built-in defaults will be used."
        : vehicle.param_file.c_str());
    if (ImGui::Button("Choose parameter file", ImVec2(210, 34))) {
        constexpr wchar_t filter[] = L"Parameter files (*.parm;*.param;*.txt)\0*.parm;*.param;*.txt\0All files (*.*)\0*.*\0\0";
        if (auto file = choose_file(false, filter, L"parm")) vehicle.param_file = narrow(file->wstring());
    }
    if (!vehicle.param_file.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Use SITL defaults", ImVec2(170, 34))) vehicle.param_file.clear();
    }
}

void edit_vehicle(Vehicle& vehicle, size_t index, bool& remove) {
    ImGui::PushID(static_cast<int>(index));
    ImGui::BeginChild("PlatformEditorFields", ImVec2(0, -46), ImGuiChildFlags_None);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 10.0f));
    draw_platform_actions(vehicle);
    ImGui::Spacing();
    draw_platform_identity_section(vehicle);
    ImGui::Spacing();
    draw_platform_flight_section(vehicle);
    ImGui::Spacing();
    draw_platform_network_section(vehicle);
    ImGui::Spacing();
    draw_platform_home_section(vehicle);
    ImGui::Spacing();
    draw_platform_parameters_section(vehicle);
    ImGui::PopStyleVar();
    ImGui::EndChild();

    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - 132.0f);
    if (ImGui::Button("Delete platform", ImVec2(132, 34))) remove = true;
    ImGui::PopID();
}

void add_vehicle() {
    Vehicle vehicle;
    vehicle.name = "Platform " + std::to_string(vehicles.size() + 1);
    vehicle.instance = next_instance();
    vehicle.sysid = next_sysid();
    vehicles.push_back(std::move(vehicle));
    selected_vehicle = static_cast<int>(vehicles.size()) - 1;
}

void load_fleet() {
    constexpr wchar_t filter[] = L"ArduHarness fleet (*.json)\0*.json\0All files (*.*)\0*.*\0\0";
    const auto file = choose_file(false, filter, L"json");
    if (!file) return;

    stop_all();
    std::string error;
    if (ConfigStore::load(*file, main_config, vehicles, error)) {
        status = "Loaded fleet from " + narrow(file->wstring());
        append_log(status);
        selected_vehicle = vehicles.empty() ? -1 : 0;
    } else {
        status = "Could not load fleet: " + error;
        append_log("ERROR: " + status);
    }
}

void save_fleet() {
    constexpr wchar_t filter[] = L"ArduHarness fleet (*.json)\0*.json\0All files (*.*)\0*.*\0\0";
    const auto file = choose_file(true, filter, L"json");
    if (!file) return;

    std::string error;
    if (ConfigStore::save(*file, main_config, vehicles, error)) {
        status = "Saved fleet to " + narrow(file->wstring());
        append_log(status);
    } else {
        status = "Could not save fleet: " + error;
        append_log("ERROR: " + status);
    }
}

void draw_platform_toolbar() {
    ImGui::BeginChild("PlatformToolbar", ImVec2(0, 52), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPosY(8);
    if (ImGui::Button("+  Platform", ImVec2(112, 36))) add_vehicle();
    ImGui::SameLine();
    if (ImGui::Button("Load", ImVec2(70, 36))) load_fleet();
    ImGui::SameLine();
    if (ImGui::Button("Save", ImVec2(70, 36))) save_fleet();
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
}

void draw_platform_list() {
    ImGui::Text("PLATFORMS");
    ImGui::Separator();
    ImGui::BeginChild("PlatformListItems", ImVec2(0, 0), ImGuiChildFlags_None);
    for (size_t i = 0; i < vehicles.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const Vehicle& vehicle = vehicles[i];
        const bool selected = selected_vehicle == static_cast<int>(i);
        const char* name = vehicle.name.empty() ? "Unnamed platform" : vehicle.name.c_str();
        const ImVec2 card_size(0, 82);
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.12f, 0.23f, 0.32f, 0.82f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.11f, 0.19f, 0.27f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.14f, 0.27f, 0.37f, 0.95f));
        if (ImGui::Selectable("##PlatformRow", selected, ImGuiSelectableFlags_None, card_size)) {
            selected_vehicle = static_cast<int>(i);
        }
        ImGui::PopStyleColor(3);

        const ImVec2 row_min = ImGui::GetItemRectMin();
        const ImVec2 row_max = ImGui::GetItemRectMax();
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        const ImU32 border_color = ImGui::GetColorU32(selected
            ? ImVec4(0.30f, 0.62f, 0.83f, 1.0f)
            : ImVec4(0.20f, 0.28f, 0.36f, 1.0f));
        draw_list->AddRect(row_min, row_max, border_color, 6.0f, 0, selected ? 1.5f : 1.0f);

        const float left_padding = 12.0f;
        const float top_padding = 9.0f;
        draw_list->AddText(ImVec2(row_min.x + left_padding, row_min.y + top_padding),
            ImGui::GetColorU32(ImGuiCol_Text), name);
        const std::string details = std::string(vehicle_type_name(vehicle.type)) + "  /  " + vehicle.model;
        draw_list->AddText(ImVec2(row_min.x + left_padding, row_min.y + 33.0f),
            ImGui::GetColorU32(ImGuiCol_TextDisabled), details.c_str());
        char sysid_text[32]{};
        sprintf_s(sysid_text, "SYSID %d", vehicle.sysid);
        draw_list->AddText(ImVec2(row_min.x + left_padding, row_min.y + 57.0f),
            ImGui::GetColorU32(ImGuiCol_TextDisabled), sysid_text);
        const bool running = is_running_instance(vehicle.instance);
        const char* state = running ? "RUNNING" : "STOPPED";
        const ImVec2 state_size = ImGui::CalcTextSize(state);
        const ImU32 state_color = ImGui::GetColorU32(running
            ? ImVec4(0.35f, 0.86f, 0.55f, 1.0f)
            : ImVec4(0.54f, 0.60f, 0.67f, 1.0f));
        draw_list->AddText(ImVec2(row_max.x - left_padding - state_size.x, row_min.y + 57.0f),
            state_color, state);

        ImGui::Dummy(ImVec2(0, 8.0f));
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void draw_fleet_workspace(float content_height) {
    ImGui::BeginChild("FleetWorkspace", ImVec2(0, content_height), ImGuiChildFlags_None);
    if (selected_vehicle >= static_cast<int>(vehicles.size())) selected_vehicle = -1;
    if (selected_vehicle < 0 && !vehicles.empty()) selected_vehicle = 0;

    const float available_width = ImGui::GetContentRegionAvail().x;
    const float list_width = std::clamp(available_width * 0.24f, 220.0f, 320.0f);
    ImGui::BeginChild("PlatformList", ImVec2(list_width, 0), ImGuiChildFlags_Borders);
    draw_platform_list();
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("PlatformDetails", ImVec2(0, 0), ImGuiChildFlags_Borders);
    if (selected_vehicle >= 0) {
        bool remove = false;
        const size_t index = static_cast<size_t>(selected_vehicle);
        const Vehicle& vehicle = vehicles[index];
        ImGui::Text("%s", vehicle.name.empty() ? "Unnamed platform" : vehicle.name.c_str());
        ImGui::SameLine();
        if (is_running_instance(vehicle.instance))
            ImGui::TextColored(ImVec4(0.35f, 0.86f, 0.55f, 1.0f), "RUNNING");
        else
            ImGui::TextDisabled("STOPPED");
        ImGui::Separator();
        ImGui::BeginChild("EntityEditor", ImVec2(0, 0), ImGuiChildFlags_None);
        edit_vehicle(vehicles[index], index, remove);
        ImGui::EndChild();
        if (remove) {
            stop_instance(vehicles[index].instance);
            vehicles.erase(vehicles.begin() + selected_vehicle);
            if (vehicles.empty()) selected_vehicle = -1;
            else selected_vehicle = std::min(selected_vehicle, static_cast<int>(vehicles.size()) - 1);
        }
    } else {
        ImGui::Text("No platforms yet");
        ImGui::TextDisabled("Use + Platform to add the first platform.");
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

void draw_settings_page() {
    ImGui::Text("Simulation environment and network outputs");
    ImGui::TextDisabled("Wind Conditions");
    ImGui::SetNextItemWidth(150);
    ImGui::InputDouble("Wind speed (m/s)", &main_config.wind_speed, 0.5, 2.0, "%.2f");
    main_config.wind_speed = std::max(0.0, main_config.wind_speed);
    ImGui::SetNextItemWidth(150);
    ImGui::InputDouble("Wind direction (degrees from)", &main_config.wind_direction, 1.0, 10.0, "%.1f");
    main_config.wind_direction = std::fmod(std::fmod(main_config.wind_direction, 360.0) + 360.0, 360.0);
    ImGui::SetNextItemWidth(150);
    ImGui::InputDouble("Wind gust / turbulence (m/s)", &main_config.wind_gust, 0.1, 1.0, "%.2f");
    main_config.wind_gust = std::max(0.0, main_config.wind_gust);
    ImGui::Spacing();
    ImGui::Text("Distributed Interactive Simulation");
    ImGui::Separator();
    ImGui::Checkbox("Publish DIS Entity State PDU", &main_config.dis_enabled);
    if (main_config.dis_enabled) {
        char dis_ip[64]{};
        strncpy_s(dis_ip, main_config.dis_ip.c_str(), _TRUNCATE);
        ImGui::SetNextItemWidth(150);
        if (ImGui::InputText("DIS destination IPv4", dis_ip, sizeof(dis_ip))) main_config.dis_ip = dis_ip;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90);
        ImGui::InputInt("DIS UDP port", &main_config.dis_port);
        main_config.dis_port = std::clamp(main_config.dis_port, 1, 65535);
        ImGui::SetNextItemWidth(90);
        ImGui::InputInt("DIS site ID", &main_config.dis_site);
        main_config.dis_site = std::clamp(main_config.dis_site, 0, 65535);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90);
        ImGui::InputInt("Application ID", &main_config.dis_application);
        main_config.dis_application = std::clamp(main_config.dis_application, 0, 65535);
        ImGui::SetNextItemWidth(90);
        ImGui::InputInt("Exercise ID", &main_config.exercise_id);
        main_config.exercise_id = std::clamp(main_config.exercise_id, 0, 255);
        ImGui::TextDisabled("Entity ID matches each platform's MAVLink sysID.");
    }
}

void draw_logs_page() {
    ImGui::Text("Application output");
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 62.0f);
    if (ImGui::SmallButton("Clear")) log_lines.clear();
    ImGui::BeginChild("LogScroll", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 3));
    for (const auto& line : log_lines) ImGui::TextUnformatted(line.c_str());
    ImGui::PopStyleVar();
    if (scroll_log_to_bottom) ImGui::SetScrollHereY(1.0f);
    scroll_log_to_bottom = false;
    ImGui::EndChild();
}

RunningProcess* find_running_process(int instance) {
    const auto process = std::find_if(processes.begin(), processes.end(), [instance](const auto& candidate) {
        return candidate->running && candidate->instance == instance;
    });
    return process == processes.end() ? nullptr : process->get();
}

bool supports_direct_control_mode(VehicleType type, uint32_t custom_mode) {
    if (custom_mode == 1) return type != VehicleType::Plane; // ACRO
    if (custom_mode == 0) return type == VehicleType::Plane || type == VehicleType::Boat || type == VehicleType::Car; // Manual
    return false;
}

float controller_value_for_role(int role, int axis_count) {
    const int axis = controller_axis[role];
    if (!joystick || axis < 0 || axis >= axis_count) return 0.0f;
    float value = controller_axis_values[axis] * (controller_invert[role] ? -1.0f : 1.0f);
    if (role != 2) {
        const float magnitude = std::fabs(value);
        if (magnitude <= controller_deadzone) return 0.0f;
        value = std::copysign((magnitude - controller_deadzone) / (1.0f - controller_deadzone), value);
    }
    return std::clamp(value, -1.0f, 1.0f);
}

void service_controller() {
    if (joystick && !SDL_JoystickGetAttached(joystick)) {
        SDL_JoystickClose(joystick);
        joystick = nullptr;
        controller_device = -1;
        controller_enabled = false;
    }
    RunningProcess* process = controller_vehicle >= 0 && controller_vehicle < static_cast<int>(vehicles.size())
        ? find_running_process(vehicles[controller_vehicle].instance) : nullptr;
    const bool direct_control = process && process->has_heartbeat &&
        supports_direct_control_mode(process->vehicle_type, process->mavlink_custom_mode);
    bool active = controller_enabled && joystick && direct_control;
    if (controller_enabled && !active) {
        controller_enabled = false;
        active = false;
    }

    if (rc_control_instance >= 0 && (!active || !process || process->instance != rc_control_instance)) {
        if (process && process->instance != rc_control_instance) {
            controller_enabled = false;
            active = false;
        }
        if (RunningProcess* previous = find_running_process(rc_control_instance)) {
            std::array<uint16_t, 8> released{};
            std::string ignored;
            ArduHarness::send_rc_override(*previous, released, ignored);
        }
        rc_control_instance = -1;
    }
    if (!active) return;

    const ULONGLONG now = GetTickCount64();
    if (now - last_rc_send < 50) return;
    last_rc_send = now;
    SDL_JoystickUpdate();
    const int axis_count = std::min(SDL_JoystickNumAxes(joystick), static_cast<int>(controller_axis_values.size()));
    for (int axis = 0; axis < axis_count; ++axis)
        controller_axis_values[axis] = std::clamp(SDL_JoystickGetAxis(joystick, axis) / 32767.0f, -1.0f, 1.0f);

    std::array<uint16_t, 8> channels{};
    for (int role = 0; role < 4; ++role) {
        if (controller_axis[role] < 0 || controller_axis[role] >= axis_count) continue;
        const float value = controller_value_for_role(role, axis_count);
        channels[role] = static_cast<uint16_t>(std::lround(1500.0f + value * 500.0f));
    }
    std::string error;
    if (ArduHarness::send_rc_override(*process, channels, error)) {
        rc_control_instance = process->instance;
    } else {
        controller_enabled = false;
        status = error;
        append_log("ERROR: " + error);
    }
}

struct FlightModeOption {
    const char* name;
    uint32_t custom_mode;
};

std::vector<FlightModeOption> flight_modes_for(VehicleType type) {
    switch (type) {
    case VehicleType::Plane:
        return {{"Manual", 0}, {"Circle", 1}, {"Stabilize", 2}, {"FBWA", 5}, {"FBWB", 6},
            {"Cruise", 7}, {"Auto", 10}, {"RTL", 11}, {"Loiter", 12}, {"Takeoff", 13}, {"Guided", 15}};
    case VehicleType::Boat:
    case VehicleType::Car:
        return {{"Manual", 0}, {"Acro", 1}, {"Steering", 3}, {"Hold", 4}, {"Loiter", 5},
            {"Auto", 10}, {"RTL", 11}, {"Smart RTL", 12}, {"Guided", 15}};
    case VehicleType::Copter:
    case VehicleType::Helicopter:
        return {{"Stabilize", 0}, {"Acro", 1}, {"Alt Hold", 2}, {"Auto", 3}, {"Guided", 4},
            {"Loiter", 5}, {"RTL", 6}, {"Circle", 7}, {"Land", 9}, {"PosHold", 16},
            {"Brake", 17}, {"Smart RTL", 21}};
    }
    return {};
}

std::string flight_mode_name(VehicleType type, uint32_t custom_mode) {
    for (const FlightModeOption& mode : flight_modes_for(type))
        if (mode.custom_mode == custom_mode) return mode.name;
    return "Mode " + std::to_string(custom_mode);
}

const char* command_result_name(uint8_t result) {
    switch (result) {
    case 0: return "Accepted";
    case 1: return "Temporarily rejected";
    case 2: return "Denied";
    case 3: return "Unsupported";
    case 4: return "Failed";
    case 5: return "In progress";
    case 6: return "Cancelled";
    case 7: return "Long command required";
    case 8: return "Integer command required";
    case 9: return "Unsupported command";
    default: return "Unknown result";
    }
}

void request_flight_mode(RunningProcess& process, const FlightModeOption& mode) {
    std::string error;
    if (ArduHarness::send_flight_mode_command(process, mode.custom_mode, error)) {
        append_log(std::string("Sent ") + mode.name + " mode command to " + process.name + ".");
    } else {
        status = error;
        append_log("ERROR: " + error);
    }
}

void request_arm_state(RunningProcess& process, bool arm) {
    std::string error;
    if (ArduHarness::send_arm_command(process, arm, error)) {
        append_log(std::string("Sent ") + (arm ? "arm" : "disarm") + " command to " + process.name + ".");
    } else {
        status = error;
        append_log("ERROR: " + error);
    }
}

void draw_platform_flight_controls(const Vehicle& vehicle) {
    ImGui::PushID(vehicle.instance);
    RunningProcess* process = find_running_process(vehicle.instance);
    if (!process) {
        ImGui::TextDisabled("Start platform to enable flight controls.");
        ImGui::PopID();
        return;
    }

    const bool can_send = process->has_sitl_endpoint;
    const auto modes = flight_modes_for(vehicle.type);
    const std::string current_mode = process->has_heartbeat
        ? flight_mode_name(vehicle.type, process->mavlink_custom_mode) : "Choose flight mode";
    if (process->has_heartbeat) {
        ImGui::TextDisabled("%s%s", current_mode.c_str(), process->armed ? "  /  ARMED" : "  /  DISARMED");
    } else {
        ImGui::TextDisabled("Waiting for heartbeat");
    }

    ImGui::SetNextItemWidth(190.0f);
    ImGui::BeginDisabled(!can_send);
    if (ImGui::BeginCombo("##FlightMode", current_mode.c_str())) {
        for (const FlightModeOption& mode : modes) {
            const bool selected = process->has_heartbeat && process->mavlink_custom_mode == mode.custom_mode;
            if (ImGui::Selectable(mode.name, selected)) request_flight_mode(*process, mode);
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button(process->has_heartbeat && process->armed ? "Disarm" : "Arm"))
        request_arm_state(*process, !(process->has_heartbeat && process->armed));
    ImGui::EndDisabled();

    if (process->command_pending) ImGui::TextDisabled("Waiting for command acknowledgement");
    else if (process->has_command_result) ImGui::TextDisabled("Last command: %s", command_result_name(process->last_command_result));
    ImGui::PopID();
}

void draw_controller_page() {
    ImGui::Text("Manual flight control");
    ImGui::TextDisabled("Connect a USB controller, throttle, or joystick. RC input is sent over MAVLink while the selected platform reports ACRO.");
    ImGui::Separator();

    const int device_count = SDL_NumJoysticks();
    if (joystick && !SDL_JoystickGetAttached(joystick)) {
        SDL_JoystickClose(joystick);
        joystick = nullptr;
        controller_device = -1;
        controller_enabled = false;
    }
    if (controller_device >= device_count) {
        if (joystick) SDL_JoystickClose(joystick);
        joystick = nullptr;
        controller_device = -1;
        controller_enabled = false;
    }
    const char* device_label = joystick ? SDL_JoystickName(joystick) : "Select an input device";
    ImGui::SetNextItemWidth(320.0f);
    if (ImGui::BeginCombo("Input device", device_label ? device_label : "Unnamed device")) {
        if (device_count == 0) ImGui::TextDisabled("No SDL joystick devices detected.");
        for (int i = 0; i < device_count; ++i) {
            const char* name = SDL_JoystickNameForIndex(i);
            char label[256]{};
            sprintf_s(label, "%d: %s", i + 1, name ? name : "Unnamed device");
            const bool selected = controller_device == i;
            if (ImGui::Selectable(label, selected)) {
                if (joystick) SDL_JoystickClose(joystick);
                joystick = SDL_JoystickOpen(i);
                controller_device = joystick ? i : -1;
                controller_enabled = false;
                if (!joystick) status = std::string("Could not open input device: ") + SDL_GetError();
            }
        }
        ImGui::EndCombo();
    }
    if (!joystick) ImGui::TextDisabled("Plug in a controller or throttle to see it here.");

    ImGui::Spacing();
    if (controller_vehicle < 0 || controller_vehicle >= static_cast<int>(vehicles.size())) {
        controller_vehicle = -1;
        if (!vehicles.empty()) controller_vehicle = 0;
    }
    ImGui::SetNextItemWidth(320.0f);
    const char* platform_label = controller_vehicle >= 0 && controller_vehicle < static_cast<int>(vehicles.size())
        ? vehicles[controller_vehicle].name.c_str() : "Select a platform";
    if (ImGui::BeginCombo("Platform", platform_label)) {
        for (int i = 0; i < static_cast<int>(vehicles.size()); ++i) {
            char label[256]{};
            sprintf_s(label, "%s (%s)", vehicles[i].name.c_str(), vehicle_type_name(vehicles[i].type));
            if (ImGui::Selectable(label, controller_vehicle == i)) {
                controller_vehicle = i;
                controller_enabled = false;
            }
        }
        ImGui::EndCombo();
    }

    RunningProcess* process = controller_vehicle >= 0 && controller_vehicle < static_cast<int>(vehicles.size())
        ? find_running_process(vehicles[controller_vehicle].instance) : nullptr;
    const bool direct_control = process && process->has_heartbeat &&
        supports_direct_control_mode(process->vehicle_type, process->mavlink_custom_mode);
    if (process) {
        const std::string mode = process->has_heartbeat
            ? flight_mode_name(process->vehicle_type, process->mavlink_custom_mode) : "Waiting for heartbeat";
        ImGui::Text("Platform: %s  |  %s  |  %s", process->name.c_str(), mode.c_str(),
            process->armed ? "ARMED" : "DISARMED");
        const bool can_send_mode = process->has_sitl_endpoint;
        ImGui::SetNextItemWidth(230.0f);
        ImGui::BeginDisabled(!can_send_mode);
        if (ImGui::BeginCombo("Flight mode", mode.c_str())) {
            for (const FlightModeOption& option : flight_modes_for(process->vehicle_type)) {
                const bool selected = process->has_heartbeat && process->mavlink_custom_mode == option.custom_mode;
                if (ImGui::Selectable(option.name, selected)) request_flight_mode(*process, option);
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    } else {
        if (controller_vehicle >= 0)
            ImGui::TextDisabled("Start the selected platform from the Platform page.");
        else
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.35f, 1.0f),
                "Add a platform. Plane supports Manual; Copter and Helicopter support ACRO; Boat/Car support Manual or ACRO.");
    }

    ImGui::Spacing();
    ImGui::Text("Axis mapping");
    if (joystick) {
        SDL_JoystickUpdate();
        const int axis_count = std::min(SDL_JoystickNumAxes(joystick), static_cast<int>(controller_axis_values.size()));
        for (int axis = 0; axis < axis_count; ++axis)
            controller_axis_values[axis] = std::clamp(SDL_JoystickGetAxis(joystick, axis) / 32767.0f, -1.0f, 1.0f);
        const char* names[] = {"Roll", "Pitch", "Throttle", "Yaw"};
        for (int role = 0; role < 4; ++role) {
            ImGui::PushID(role);
            ImGui::SetNextItemWidth(150.0f);
            char preview[32]{};
            if (controller_axis[role] < 0) strcpy_s(preview, "Not mapped");
            else sprintf_s(preview, "Axis %d", controller_axis[role] + 1);
            if (ImGui::BeginCombo(names[role], preview)) {
                if (ImGui::Selectable("Not mapped", controller_axis[role] < 0)) controller_axis[role] = -1;
                for (int axis = 0; axis < axis_count; ++axis) {
                    char option[32]{}; sprintf_s(option, "Axis %d", axis + 1);
                    if (ImGui::Selectable(option, controller_axis[role] == axis)) controller_axis[role] = axis;
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::Checkbox("Invert", &controller_invert[role]);
            const float value = controller_axis[role] >= 0 && controller_axis[role] < axis_count
                ? controller_axis_values[controller_axis[role]] * (controller_invert[role] ? -1.0f : 1.0f) : 0.0f;
            ImGui::SameLine();
            ImGui::ProgressBar((value + 1.0f) * 0.5f, ImVec2(100.0f, 0.0f), "");
            ImGui::PopID();
        }
        ImGui::SetNextItemWidth(180.0f);
        ImGui::SliderFloat("Axis deadzone", &controller_deadzone, 0.0f, 0.25f, "%.2f");
    }

    ImGui::Spacing();
    ImGui::BeginDisabled(!joystick || !process || !direct_control);
    if (ImGui::Checkbox("Enable RC control", &controller_enabled)) last_rc_send = 0;
    ImGui::EndDisabled();
    if (!direct_control) ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.35f, 1.0f),
        "Control is locked until this platform is in Manual or ACRO mode. Plane uses Manual; Copter and Helicopter use ACRO.");
    else ImGui::TextDisabled("Controls transmit at 20 Hz in Manual or ACRO. Disable RC control before changing platforms or devices.");
}

void draw_navigation_icon(AppPage page, ImDrawList* draw_list, ImVec2 top_left, ImU32 color) {
    const ImVec2 center(top_left.x + 10.0f, top_left.y + 10.0f);
    switch (page) {
    case AppPage::Platforms:
        draw_list->AddRect(ImVec2(center.x - 8, center.y - 7), ImVec2(center.x + 8, center.y + 7), color, 2.0f, 0, 1.5f);
        draw_list->AddLine(ImVec2(center.x - 5, center.y - 3), ImVec2(center.x + 5, center.y - 3), color, 1.5f);
        draw_list->AddLine(ImVec2(center.x - 5, center.y + 1), ImVec2(center.x + 2, center.y + 1), color, 1.5f);
        break;
    case AppPage::Settings:
        draw_list->AddCircle(center, 5.0f, color, 12, 1.8f);
        draw_list->AddCircleFilled(center, 1.6f, color, 8);
        draw_list->AddLine(ImVec2(center.x, center.y - 9), ImVec2(center.x, center.y - 6), color, 1.5f);
        draw_list->AddLine(ImVec2(center.x, center.y + 6), ImVec2(center.x, center.y + 9), color, 1.5f);
        draw_list->AddLine(ImVec2(center.x - 9, center.y), ImVec2(center.x - 6, center.y), color, 1.5f);
        draw_list->AddLine(ImVec2(center.x + 6, center.y), ImVec2(center.x + 9, center.y), color, 1.5f);
        break;
    case AppPage::Logs:
        for (int line = 0; line < 3; ++line) {
            const float y = center.y - 5.0f + line * 5.0f;
            draw_list->AddCircleFilled(ImVec2(center.x - 7.0f, y), 1.0f, color);
            draw_list->AddLine(ImVec2(center.x - 3.0f, y), ImVec2(center.x + 8.0f, y), color, 1.5f);
        }
        break;
    case AppPage::Controller:
        draw_list->AddRect(ImVec2(center.x - 9, center.y - 5), ImVec2(center.x + 9, center.y + 6), color, 4.0f, 0, 1.5f);
        draw_list->AddLine(ImVec2(center.x - 5, center.y), ImVec2(center.x - 1, center.y), color, 1.5f);
        draw_list->AddLine(ImVec2(center.x - 3, center.y - 2), ImVec2(center.x - 3, center.y + 2), color, 1.5f);
        draw_list->AddCircleFilled(ImVec2(center.x + 4, center.y - 1), 1.3f, color);
        draw_list->AddCircleFilled(ImVec2(center.x + 7, center.y + 2), 1.3f, color);
        break;
    }
}

void draw_navigation_tab(AppPage page, const char* label, float width) {
    const bool selected = selected_page == page;
    ImGui::PushID(static_cast<int>(page));
    const ImVec2 size(width, 42.0f);
    if (ImGui::InvisibleButton("NavigationTab", size)) selected_page = page;
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    const bool hovered = ImGui::IsItemHovered();
    const ImU32 fill = selected ? IM_COL32(35, 76, 101, 255) :
        hovered ? IM_COL32(31, 49, 64, 255) : IM_COL32(0, 0, 0, 0);
    const ImU32 text = selected ? IM_COL32(230, 244, 255, 255) : IM_COL32(169, 185, 199, 255);
    if (fill != IM_COL32(0, 0, 0, 0)) draw_list->AddRectFilled(min, max, fill, 7.0f);
    draw_navigation_icon(page, draw_list, ImVec2(min.x + 15.0f, min.y + 11.0f), text);
    draw_list->AddText(ImVec2(min.x + 43.0f, min.y + 13.0f), text, label);
    if (selected) draw_list->AddRectFilled(ImVec2(min.x + 10.0f, max.y - 2.0f),
        ImVec2(max.x - 10.0f, max.y), IM_COL32(93, 190, 238, 255), 1.0f);
    ImGui::PopID();
}

void draw_navigation_bar() {
    ImGui::BeginChild("NavigationBar", ImVec2(0, 62), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPosY(10.0f);
    ImGui::SetCursorPosX(18.0f);
    ImGui::TextColored(ImVec4(0.55f, 0.78f, 0.94f, 1.0f), "ARDUHARNESS");
    ImGui::SameLine(0.0f, 28.0f);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float tab_width = std::max(110.0f, (ImGui::GetContentRegionAvail().x - spacing * 3.0f) / 4.0f);
    draw_navigation_tab(AppPage::Platforms, "Platform", tab_width);
    ImGui::SameLine();
    draw_navigation_tab(AppPage::Settings, "Settings", tab_width);
    ImGui::SameLine();
    draw_navigation_tab(AppPage::Logs, "Logs", tab_width);
    ImGui::SameLine();
    draw_navigation_tab(AppPage::Controller, "Controller", tab_width);
    ImGui::EndChild();
}

void draw_active_page() {
    ImGui::BeginChild("ActivePage", ImVec2(0, 0), ImGuiChildFlags_Borders);
    switch (selected_page) {
    case AppPage::Platforms:
        draw_platform_toolbar();
        draw_fleet_workspace(ImGui::GetContentRegionAvail().y);
        break;
    case AppPage::Settings:
        draw_settings_page();
        break;
    case AppPage::Logs:
        draw_logs_page();
        break;
    case AppPage::Controller:
        draw_controller_page();
        break;
    }
    ImGui::EndChild();
}

void draw_main_window() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    constexpr ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus;
    ImGui::Begin("ArduHarnessRoot", nullptr, root_flags);
    draw_navigation_bar();
    draw_active_page();
    ImGui::End();
}

void configure_imgui_style() {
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
}

void prepare_application_files() {
    wchar_t module_path[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, static_cast<DWORD>(std::size(module_path)));
    app_dir = fs::path(std::wstring(module_path, module_path + length)).parent_path();
    std::error_code ec;
    fs::create_directories(app_dir / L"sitl" / L"bin", ec);
    process_job = CreateJobObjectW(nullptr, nullptr);
    if (process_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(process_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            CloseHandle(process_job);
            process_job = nullptr;
        }
    }
}

GLFWwindow* create_application_window() {
    if (!glfwInit()) return nullptr;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    GLFWwindow* window = glfwCreateWindow(1500, 900, "ArduHarness - SITL Fleet Launcher", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return nullptr;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    configure_imgui_style();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");
    return window;
}

void render_frame(GLFWwindow* window) {
    glfwPollEvents();
    refresh_processes();
    SDL_JoystickUpdate();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    draw_main_window();
    service_controller();

    ImGui::Render();
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    glViewport(0, 0, width, height);
    glClearColor(0.08f, 0.09f, 0.11f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glfwSwapBuffers(window);
}

void shutdown_application(GLFWwindow* window) {
    if (joystick) {
        SDL_JoystickClose(joystick);
        joystick = nullptr;
    }
    SDL_Quit();
    stop_all();
    for (auto& process : processes) {
        if (process->telemetry_socket != INVALID_SOCKET) {
            closesocket(process->telemetry_socket);
            process->telemetry_socket = INVALID_SOCKET;
        }
    }
    if (process_job) {
        CloseHandle(process_job);
        process_job = nullptr;
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    WSACleanup();
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    prepare_application_files();
    WSADATA winsock_data{};
    if (WSAStartup(MAKEWORD(2, 2), &winsock_data) != 0) return 1;
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_JOYSTICK) != 0)
        status = std::string("SDL controller input unavailable: ") + SDL_GetError();

    GLFWwindow* window = create_application_window();
    if (!window) { WSACleanup(); return 1; }

    while (!glfwWindowShouldClose(window)) render_frame(window);

    shutdown_application(window);
    return 0;
}

cmake_minimum_required(VERSION 3.20)
project(ArduHarness LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "ArduHarness currently targets Windows.")
endif()

include(FetchContent)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)

FetchContent_Declare(glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
    GIT_SHALLOW TRUE)
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.8
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR cmake_not_used)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.12.0
    GIT_SHALLOW TRUE)
FetchContent_Declare(SDL2
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-2.30.11
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(glfw imgui nlohmann_json SDL2)

# Open-DIS provides the DIS 7 PDU types and wire-format serialization.
FetchContent_Declare(open_dis_cpp
    GIT_REPOSITORY https://github.com/open-dis/open-dis-cpp.git
    GIT_TAG v1.2.0
    GIT_SHALLOW TRUE)
set(BUILD_SHARED_LIBS OFF)
set(BUILD_OPENDIS6 OFF)
set(BUILD_OPENDIS7 ON)
set(BUILD_EXAMPLES OFF)
set(BUILD_TESTS OFF)
FetchContent_MakeAvailable(open_dis_cpp)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui PUBLIC glfw)

add_executable(ArduHarness WIN32
    src/main.cpp
    src/app_types.h
    src/controller.cpp
    src/controller.h
    src/config_store.cpp
    src/config_store.h
    src/telemetry_bridge.cpp
    src/telemetry_bridge.h
    src/vehicle_types.cpp
    src/vehicle_types.h
)
target_compile_features(ArduHarness PRIVATE cxx_std_17)
target_link_libraries(ArduHarness PRIVATE imgui nlohmann_json::nlohmann_json OpenDIS7 SDL2-static opengl32 comdlg32 ws2_32)
target_compile_definitions(ArduHarness PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN SDL_MAIN_HANDLED
    ARDUHARNESS_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

if(MSVC)
    target_compile_options(ArduHarness PRIVATE /W4 /permissive-)
endif()

add_custom_command(TARGET ArduHarness POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ArduHarness>/sitl/bin"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/sitl/bin/README.md"
            "$<TARGET_FILE_DIR:ArduHarness>/sitl/bin/README.md")

# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20)
project(fleet_defender_port VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

include(CTest)
include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
pkg_check_modules(UNICORN REQUIRED IMPORTED_TARGET unicorn)
find_package(SDL3 REQUIRED CONFIG)
find_package(OpenGL REQUIRED)

add_library(models STATIC src/cockpit.cpp src/model.cpp src/world.cpp)
target_include_directories(models PUBLIC src)
target_compile_options(models PRIVATE -Wall -Wextra)

add_library(nuked_opl3 STATIC third_party/nuked-opl3/opl3.c)
target_include_directories(nuked_opl3 SYSTEM PUBLIC third_party/nuked-opl3)

add_library(machine STATIC
  src/bios.cpp src/dos.cpp src/drive.cpp src/ems.cpp src/keyboard.cpp
  src/machine.cpp src/opl.cpp src/pit.cpp src/png.cpp src/sound_blaster.cpp src/vga.cpp)
target_include_directories(machine PUBLIC src)
target_include_directories(machine SYSTEM PRIVATE third_party/font8x8)
target_compile_options(machine PRIVATE -Wall -Wextra)
target_link_libraries(machine PUBLIC PkgConfig::UNICORN PRIVATE nuked_opl3)

add_library(renderer STATIC src/flight.cpp src/hud.cpp src/scene.cpp src/renderer.cpp)
target_compile_options(renderer PRIVATE -Wall -Wextra)
target_link_libraries(renderer PUBLIC machine models OpenGL::GL)

add_executable(fleet-defender-port src/main.cpp src/sdl_host.cpp)
target_compile_options(fleet-defender-port PRIVATE -Wall -Wextra)
target_link_libraries(fleet-defender-port PRIVATE renderer SDL3::SDL3)

add_executable(fleet-defender-viewer src/viewer.cpp)
target_compile_options(fleet-defender-viewer PRIVATE -Wall -Wextra)
target_link_libraries(fleet-defender-viewer PRIVATE renderer SDL3::SDL3)
install(TARGETS fleet-defender-port fleet-defender-viewer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(BUILD_TESTING)
  add_executable(render-tests tests/render.cpp)
  target_link_libraries(render-tests PRIVATE renderer SDL3::SDL3)
  add_test(NAME render COMMAND render-tests)
  set_tests_properties(render PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen")

  add_executable(hud-tests tests/hud.cpp)
  target_link_libraries(hud-tests PRIVATE renderer)
  add_test(NAME hud COMMAND hud-tests)

  add_executable(model-tests tests/models.cpp)
  target_link_libraries(model-tests PRIVATE models)
  add_test(NAME models COMMAND model-tests)
  find_program(NASM nasm REQUIRED)
  add_custom_command(OUTPUT probe.com
    COMMAND ${NASM} -f bin -o probe.com ${CMAKE_CURRENT_SOURCE_DIR}/tests/probe.asm
    DEPENDS tests/probe.asm VERBATIM)
  add_executable(machine-tests tests/machine.cpp probe.com)
  target_compile_options(machine-tests PRIVATE -Wall -Wextra)
  target_link_libraries(machine-tests PRIVATE renderer)
  add_test(NAME machine COMMAND machine-tests --probe probe.com)
  add_test(NAME help COMMAND fleet-defender-port --help)
  add_test(NAME missing-game COMMAND fleet-defender-port --headless --run-ms 1 missing)
  set_tests_properties(missing-game PROPERTIES WILL_FAIL TRUE)
  set(FD_GAME_DIR "" CACHE PATH "Steam directory with F14GOLD and CD for the flight test")
  if(FD_GAME_DIR)
    add_test(NAME scramble COMMAND machine-tests --steam "${FD_GAME_DIR}")
    add_test(NAME assets COMMAND fleet-defender-viewer --check "${FD_GAME_DIR}")
  endif()
endif()

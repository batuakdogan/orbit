cmake_minimum_required(VERSION 3.25)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "Use an out-of-source build, e.g. cmake --preset debug")
endif()

project(orbit VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(ORBIT_SANITIZERS "" CACHE STRING "Comma-separated sanitizers: address, undefined, or both")
set_property(CACHE ORBIT_SANITIZERS PROPERTY STRINGS "" "address" "undefined" "address,undefined")
option(ORBIT_CLANG_TIDY "Run clang-tidy while compiling ORBIT targets" OFF)

if(ORBIT_CLANG_TIDY)
  find_program(ORBIT_CLANG_TIDY_EXE NAMES clang-tidy REQUIRED)
  set(orbit_tidy_command "${ORBIT_CLANG_TIDY_EXE}" --quiet)
  if(APPLE AND NOT CMAKE_OSX_SYSROOT)
    # Standalone LLVM tools do not inherit Apple Clang's implicit SDK path.
    execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
      OUTPUT_VARIABLE macos_sdk OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    list(APPEND orbit_tidy_command --extra-arg=-isysroot "--extra-arg=${macos_sdk}")
  endif()
endif()

function(orbit_configure_target target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  if(CMAKE_CXX_COMPILER_ID MATCHES "^(AppleClang|Clang|GNU)$")
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow)
    if(ORBIT_SANITIZERS)
      target_compile_options(${target} PRIVATE
        "-fsanitize=${ORBIT_SANITIZERS}" -fno-omit-frame-pointer -fno-sanitize-recover=all)
      target_link_options(${target} PRIVATE "-fsanitize=${ORBIT_SANITIZERS}")
    endif()
  elseif(ORBIT_SANITIZERS)
    message(FATAL_ERROR "ORBIT_SANITIZERS requires a Clang or GCC toolchain")
  endif()

  if(ORBIT_CLANG_TIDY)
    set_property(TARGET ${target} PROPERTY CXX_CLANG_TIDY "${orbit_tidy_command}")
  endif()
endfunction()

include(FetchContent)
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
  SYSTEM)
FetchContent_MakeAvailable(nlohmann_json)

add_library(orbit_sim STATIC core/src/engine.cpp)
target_include_directories(orbit_sim PUBLIC core/include)
target_compile_features(orbit_sim INTERFACE cxx_std_20)
orbit_configure_target(orbit_sim)

add_library(orbit_experiment STATIC
  core/src/scenario.cpp core/src/scheduling.cpp core/src/experiment.cpp
  core/src/trace.cpp core/src/workload.cpp core/src/metrics.cpp)
target_link_libraries(orbit_experiment PUBLIC orbit_sim nlohmann_json::nlohmann_json)
orbit_configure_target(orbit_experiment)

option(ORBIT_BUILD_NATIVE_RUNTIME "Build the supervised POSIX worker demonstration" ON)
include(CTest)
option(ORBIT_BUILD_CLI "Build the native CLI and its checksum adapter" ON)
if(NOT ORBIT_BUILD_CLI)
  if(BUILD_TESTING)
    message(FATAL_ERROR "The regression suite requires ORBIT_BUILD_CLI. Use BUILD_TESTING=OFF for a library-only build.")
  endif()
  return()
endif()

add_library(orbit_cli STATIC apps/orbit/cli.cpp apps/orbit/orbital_cli.cpp)
if(NOT APPLE)
  find_package(OpenSSL REQUIRED COMPONENTS Crypto)
  target_link_libraries(orbit_cli PRIVATE OpenSSL::Crypto)
endif()
target_link_libraries(orbit_cli PRIVATE orbit_experiment nlohmann_json::nlohmann_json)
target_include_directories(orbit_cli PUBLIC apps)
target_compile_definitions(orbit_cli PRIVATE ORBIT_VERSION="${PROJECT_VERSION}")
orbit_configure_target(orbit_cli)

add_executable(orbit apps/orbit/main.cpp)
target_link_libraries(orbit PRIVATE orbit_cli)
orbit_configure_target(orbit)

if(ORBIT_BUILD_NATIVE_RUNTIME)
  add_library(orbit_ipc STATIC native/image.cpp native/wire.cpp)
  target_include_directories(orbit_ipc PUBLIC native)
  orbit_configure_target(orbit_ipc)

  add_executable(orbit-worker native/worker.cpp)
  target_link_libraries(orbit-worker PRIVATE orbit_ipc)
  orbit_configure_target(orbit-worker)

  add_library(orbit_runtime STATIC native/child.cpp native/contact.cpp native/runtime.cpp
    native/recovery.cpp native/recover.cpp native/supervision.cpp)
  target_link_libraries(orbit_runtime PUBLIC orbit_ipc nlohmann_json::nlohmann_json)
  orbit_configure_target(orbit_runtime)

  add_executable(orbit-native native/main.cpp)
  target_link_libraries(orbit-native PRIVATE orbit_runtime)
  add_dependencies(orbit-native orbit-worker)
  orbit_configure_target(orbit-native)
endif()

if(BUILD_TESTING)
  FetchContent_Declare(Catch2
    URL https://codeload.github.com/catchorg/Catch2/tar.gz/refs/tags/v3.16.1
    URL_HASH SHA256=d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d)
  FetchContent_MakeAvailable(Catch2)

  add_executable(orbit_tests tests/cli.cpp tests/engine.cpp tests/determinism.cpp
    tests/experiment.cpp tests/experiment_io.cpp tests/orbital.cpp)
  target_link_libraries(orbit_tests PRIVATE orbit_cli orbit_experiment
    nlohmann_json::nlohmann_json Catch2::Catch2WithMain)
  target_compile_definitions(orbit_tests PRIVATE ORBIT_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    ORBIT_SCENARIOS="${CMAKE_CURRENT_SOURCE_DIR}/scenarios")
  orbit_configure_target(orbit_tests)
  include("${catch2_SOURCE_DIR}/extras/Catch.cmake")
  catch_discover_tests(orbit_tests)

  if(ORBIT_BUILD_NATIVE_RUNTIME)
    find_package(Threads REQUIRED)
    add_executable(orbit_native_tests tests/native.cpp tests/recovery.cpp)
    target_link_libraries(orbit_native_tests PRIVATE orbit_runtime Catch2::Catch2WithMain Threads::Threads)
    target_compile_definitions(orbit_native_tests PRIVATE ORBIT_WORKER_PATH="$<TARGET_FILE:orbit-worker>")
    add_dependencies(orbit_native_tests orbit-worker)
    orbit_configure_target(orbit_native_tests)
    catch_discover_tests(orbit_native_tests PROPERTIES TIMEOUT 45 LABELS native)
  endif()

  add_test(NAME "CLI version matches the CMake project"
    COMMAND "${CMAKE_COMMAND}" "-DORBIT=$<TARGET_FILE:orbit>"
      "-DVERSION=${PROJECT_VERSION}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/version.cmake")
endif()

cmake_minimum_required(VERSION 3.21)
project(StarryFishLinux LANGUAGES C CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
   OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  message(FATAL_ERROR "StarryFish Linux host requires Linux x86_64")
endif()

if(NOT STARRYFISH_INPUT_FINGERPRINT MATCHES "^[0-9a-f]+$")
  message(FATAL_ERROR "Use python -B build.py build; a source fingerprint is required")
endif()
if(NOT IS_ABSOLUTE "${STARRYFISH_OUTPUT_DIR}")
  message(FATAL_ERROR "build.py must supply an absolute STARRYFISH_OUTPUT_DIR")
endif()
set(USE_SANDBOX ON CACHE BOOL "Chromium sandbox is required" FORCE)

set(CEF_ROOT "" CACHE PATH "Path to an official extracted CEF standard distribution")
if(NOT CEF_ROOT OR NOT EXISTS "${CEF_ROOT}/CMakeLists.txt")
  message(FATAL_ERROR "Set CEF_ROOT to an extracted official CEF Linux standard distribution")
endif()

list(APPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
# The sample's working-directory rpath is inappropriate for a real host.
# Resolve bundled libraries only beside our executable, regardless of cwd.
list(REMOVE_ITEM CEF_LINKER_FLAGS "-Wl,-rpath,.")
add_subdirectory("${CEF_LIBCEF_DLL_WRAPPER_PATH}" libcef_dll_wrapper)
ADD_LOGICAL_TARGET(libcef_lib "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")
SET_CEF_TARGET_OUT_DIR()

enable_testing()
add_subdirectory(../../app/portable policy)
set_target_properties(SharedPolicyChecks PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${STARRYFISH_OUTPUT_DIR}/checks")

find_package(nlohmann_json 3.11 REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(XTEST REQUIRED IMPORTED_TARGET xtst)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
add_library(linux_models STATIC src/capture_host.cpp src/proxy_options.cpp src/platform_paths.cpp
  ../common/posix/capture_transport.cpp ../common/posix/cache_disk.cpp
  ../common/posix/cache_worker.cpp ../common/posix/cache_policy.cpp)
target_include_directories(linux_models PUBLIC src ../common/posix)
target_link_libraries(linux_models PUBLIC starryfish_policy nlohmann_json::nlohmann_json Threads::Threads OpenSSL::Crypto)
target_compile_features(linux_models PUBLIC cxx_std_20)
target_compile_options(linux_models PRIVATE -Wall -Wextra -Werror)
add_executable(starryfish-linux src/window_pointer.cpp src/cooldown_strip.cpp
  src/main.cpp src/diagnostics.cpp src/desktop_shell.cpp)
include(../common/cef/features.cmake)
starryfish_cef_features(starryfish-linux)
target_include_directories(starryfish-linux PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/.build/generated")
SET_EXECUTABLE_TARGET_PROPERTIES(starryfish-linux)
add_dependencies(starryfish-linux libcef_dll_wrapper)
target_compile_features(starryfish-linux PRIVATE cxx_std_20)
# CEF's wrapper keeps its default no-exceptions policy. Our filesystem boundary
# catches failures at main() and needs exceptions in this target only.
target_compile_options(starryfish-linux PRIVATE -Wall -Wextra -Werror -fexceptions)
target_compile_definitions(starryfish-linux PRIVATE CEF_USE_SANDBOX)
target_link_libraries(starryfish-linux PRIVATE starryfish_policy linux_models PkgConfig::XTEST libcef_lib libcef_dll_wrapper ${CEF_STANDARD_LIBS})

# Keep the CEF shared libraries beside the executable and resolve them through
# $ORIGIN. Keep the helper as an ordinary file; no privileged build steps.
set_target_properties(starryfish-linux PROPERTIES
  OUTPUT_NAME StarryFish
  INSTALL_RPATH "$ORIGIN"
  BUILD_WITH_INSTALL_RPATH TRUE
  RUNTIME_OUTPUT_DIRECTORY "${STARRYFISH_OUTPUT_DIR}")

set(CEF_TARGET_OUT_DIR "${STARRYFISH_OUTPUT_DIR}")

COPY_FILES(starryfish-linux "${CEF_BINARY_FILES}" "${CEF_BINARY_DIR}" "${CEF_TARGET_OUT_DIR}")
COPY_FILES(starryfish-linux "${CEF_RESOURCE_FILES}" "${CEF_RESOURCE_DIR}" "${CEF_TARGET_OUT_DIR}")
if(EXISTS "${CEF_BINARY_DIR}/libminigbm.so")
  COPY_FILES(starryfish-linux libminigbm.so "${CEF_BINARY_DIR}" "${CEF_TARGET_OUT_DIR}")
endif()
# Builds never sudo/chown/chmod a setuid helper. CachyOS namespace sandbox
# support must be checked at runtime. An unsupported sandbox is a blocker.

add_executable(LinuxPlatformChecks checks/platform_paths.cpp src/platform_paths.cpp)
set_target_properties(LinuxPlatformChecks PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${STARRYFISH_OUTPUT_DIR}/checks")
target_include_directories(LinuxPlatformChecks PRIVATE src ../../app/src)
target_compile_features(LinuxPlatformChecks PRIVATE cxx_std_17)
target_compile_options(LinuxPlatformChecks PRIVATE -Wall -Wextra -Werror)
add_test(NAME LinuxPlatformChecks COMMAND LinuxPlatformChecks)

add_executable(LinuxCaptureChecks checks/capture.cpp)
set_target_properties(LinuxCaptureChecks PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${STARRYFISH_OUTPUT_DIR}/checks")
target_include_directories(LinuxCaptureChecks PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/.build/generated")
target_link_libraries(LinuxCaptureChecks PRIVATE linux_models)
add_test(NAME LinuxCaptureChecks COMMAND LinuxCaptureChecks)

foreach(name IN ITEMS cache_disk cache_worker cache_policy model_socket)
  add_executable(check_${name} ../common/posix/check_${name}.cpp)
  target_link_libraries(check_${name} PRIVATE linux_models)
  set_target_properties(check_${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${STARRYFISH_OUTPUT_DIR}/checks")
  add_test(NAME check_${name} COMMAND check_${name})
endforeach()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
target_sources(check_model_socket PRIVATE ../common/posix/model_socket.cpp)
add_executable(PosixCaptureChecks ../common/posix/check_capture.cpp)
target_link_libraries(PosixCaptureChecks PRIVATE linux_models)
set_target_properties(PosixCaptureChecks PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${STARRYFISH_OUTPUT_DIR}/checks")
add_test(NAME shared-capture COMMAND PosixCaptureChecks)
add_test(NAME shared-mcp COMMAND "${Python3_EXECUTABLE}" -B
  "${CMAKE_CURRENT_SOURCE_DIR}/../common/posix/check_capture_mcp.py" "$<TARGET_FILE:PosixCaptureChecks>")

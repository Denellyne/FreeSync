# This file is mostly AI Generated, it is a build file so who cares 
cmake_minimum_required(VERSION 3.25)
project(FreeSync LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# ==============================================================================
# Build Options
# ==============================================================================
option(BUILD_CLIENT  "Build the FreeSync Client CLI target" ON)
option(BUILD_FUSE_FS "Build the FreeSync FUSE3 target" ON)
option(BUILD_SERVER  "Build the FreeSync Server target" ON)
option(BUILD_TESTS   "Build the test suite" OFF)

# ==============================================================================
# Dependencies
# ==============================================================================
find_package(PkgConfig REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(ZLIB_NG REQUIRED IMPORTED_TARGET zlib-ng)

if(BUILD_FUSE_FS)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Only the Linux FUSE3 implementation is supported right now.")
  endif()
  pkg_check_modules(FUSE3 REQUIRED IMPORTED_TARGET fuse3)
endif()

# ==============================================================================
# Compiler Flags
# ==============================================================================
add_compile_options(
  -Wall
  -Wextra
  -Wpedantic
  # -Wshadow
  -Wnrvo
  # -Wconversion
  -Wnon-virtual-dtor
  -fno-exceptions
  -fno-plt
  -fno-math-errno
  -ffunction-sections
  -fdata-sections
  -fvisibility=hidden
  -fno-semantic-interposition
  -falign-functions=32
  -falign-loops=32
)

add_compile_options(
  "$<$<CONFIG:Release>:-O2;-march=native;-ftree-vectorize>"
  "$<$<CONFIG:Debug>:-O1;-g3;-fno-omit-frame-pointer;-fno-optimize-sibling-calls;-fsanitize=address,undefined,local-bounds,nullability;>"
)
add_link_options(
  "$<$<CONFIG:Debug>:-fno-omit-frame-pointer;-fsanitize=address,undefined,local-bounds,nullability;>"
  -Wl,--gc-sections
)

# LTO (not for Debug, keeps debug builds fast)
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo_supported OUTPUT ipo_output)
if(ipo_supported AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# ==============================================================================
# Source lists
# ==============================================================================
set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")

# Shared core: everything except client, server, manager and platform FUSE code
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS "${SRC_DIR}/core/*.cpp")
list(FILTER CORE_SOURCES EXCLUDE REGEX ".*/FuseFS/arch/.*")
list(FILTER CORE_SOURCES EXCLUDE REGEX ".*/Networking/FSClient/.*")
list(FILTER CORE_SOURCES EXCLUDE REGEX ".*/Networking/FSServer/.*")
list(FILTER CORE_SOURCES EXCLUDE REGEX ".*/Networking/FSManager/.*")

# Server (FSManager is server-side code, so it lives here)
file(GLOB_RECURSE FSSERVER_SOURCES CONFIGURE_DEPENDS
  "${SRC_DIR}/core/Networking/FSServer/*.cpp"
  # "${SRC_DIR}/core/Networking/FSManager/*.cpp"
)

# Client, split in three: shared base (FSClientI + FSCommunicator), CLI, Fuse
file(GLOB_RECURSE FSCLIENT_ALL CONFIGURE_DEPENDS
  "${SRC_DIR}/core/Networking/FSClient/*.cpp")

set(FSCLIENT_CLI_SOURCES ${FSCLIENT_ALL})
list(FILTER FSCLIENT_CLI_SOURCES INCLUDE REGEX ".*/FSClient/CLI/.*")

set(FSCLIENT_FUSE_SOURCES ${FSCLIENT_ALL})
list(FILTER FSCLIENT_FUSE_SOURCES INCLUDE REGEX ".*/FSClient/Fuse/.*")

set(FSCLIENT_BASE_SOURCES ${FSCLIENT_ALL})
list(FILTER FSCLIENT_BASE_SOURCES EXCLUDE REGEX ".*/FSClient/CLI/.*")
list(FILTER FSCLIENT_BASE_SOURCES EXCLUDE REGEX ".*/FSClient/Fuse/.*")

# ==============================================================================
# FSCore: always built, shared by every target
# ==============================================================================
add_library(FSCore OBJECT ${CORE_SOURCES})
target_include_directories(FSCore PUBLIC "${SRC_DIR}")
target_link_libraries(FSCore PUBLIC
  OpenSSL::SSL
  OpenSSL::Crypto
  PkgConfig::ZLIB_NG
  Threads::Threads
)

# NOTE: object libraries only inherit usage requirements (includes/defs) from
# each other, so every executable must list each object library it needs.
# Object libraries are only created when a target actually uses them, so
# turning an option OFF really skips compiling that code.

# ==============================================================================
# Client base (shared by CLI and Fuse clients)
# ==============================================================================
if(BUILD_CLIENT OR BUILD_FUSE_FS)
  add_library(FSClientBase OBJECT ${FSCLIENT_BASE_SOURCES})
  target_link_libraries(FSClientBase PUBLIC FSCore)
endif()

# ==============================================================================
# CLI client
# ==============================================================================
if(BUILD_CLIENT)
  add_library(FSClientCLI OBJECT ${FSCLIENT_CLI_SOURCES})
  target_link_libraries(FSClientCLI PUBLIC FSClientBase)

  add_executable(FSClient "${SRC_DIR}/client.cpp")
  target_link_libraries(FSClient PRIVATE FSCore FSClientBase FSClientCLI)
endif()

# ==============================================================================
# Fuse client
# ==============================================================================
if(BUILD_FUSE_FS)
  file(GLOB FSFUSE_SOURCES CONFIGURE_DEPENDS "${SRC_DIR}/core/FuseFS/arch/linux.cpp")

  add_library(FSFuseCore OBJECT ${FSFUSE_SOURCES})
  target_link_libraries(FSFuseCore PUBLIC FSCore PkgConfig::FUSE3)

  add_library(FSClientFuseImpl OBJECT ${FSCLIENT_FUSE_SOURCES})
  target_link_libraries(FSClientFuseImpl PUBLIC FSClientBase PkgConfig::FUSE3)

  add_executable(FSClientFuse "${SRC_DIR}/fuse.cpp")
  target_link_libraries(FSClientFuse PRIVATE
    FSCore FSClientBase FSClientFuseImpl FSFuseCore)
endif()

# ==============================================================================
# Server
# ==============================================================================
if(BUILD_SERVER)
  add_library(FSServerCore OBJECT ${FSSERVER_SOURCES})
  target_link_libraries(FSServerCore PUBLIC FSCore)

  add_executable(FSServer "${SRC_DIR}/server.cpp")
  target_link_libraries(FSServer PRIVATE FSCore FSServerCore)
endif()

# ==============================================================================
# Tests
# ==============================================================================
if(BUILD_TESTS)
  enable_testing()
  file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test/*.cpp")

  add_executable(FreeSyncTests ${TEST_SOURCES})
  target_link_libraries(FreeSyncTests PRIVATE FSCore)
  add_test(NAME CoreTests COMMAND FreeSyncTests)
endif()

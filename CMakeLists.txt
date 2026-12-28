cmake_minimum_required(VERSION 3.20)
project(SpookyCerberus VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(PSPRECOMP_BUILD_TESTS "Build reusable PSPRecomp tests" ON)
option(PSPRECOMP_BUILD_PROFILE_TESTS "Build tests supplied by the selected profile" ON)
set(PSPRECOMP_PROFILE "" CACHE STRING "Profile to build from profiles/<name>; empty builds only the framework")

if(PSPRECOMP_BUILD_TESTS)
    enable_testing()
endif()

# Shared PSP runtime, MIPS-to-C++ translator, tools, and tests (nikita-crt/crab-core).
add_subdirectory(crab-core)

if(NOT PSPRECOMP_PROFILE STREQUAL "")
    set(PSPRECOMP_PROFILE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/profiles/${PSPRECOMP_PROFILE}")
    if(NOT EXISTS "${PSPRECOMP_PROFILE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "Unknown PSPRecomp profile: ${PSPRECOMP_PROFILE}")
    endif()
    add_subdirectory("${PSPRECOMP_PROFILE_DIR}" "profiles/${PSPRECOMP_PROFILE}")
endif()

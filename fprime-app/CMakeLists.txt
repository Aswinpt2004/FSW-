####
# WARDEN-FSW F' project: untrusted application deployments (WardenCore, WardenPayload).
####
cmake_policy(SET CMP0048 NEW)
cmake_minimum_required(VERSION 3.26)
project(WardenFsw VERSION 0.1.0 LANGUAGES C CXX)

set(FPRIME_INCLUDE_FRAMEWORK_CODE OFF)
find_package(FPrime REQUIRED PATHS "${CMAKE_CURRENT_LIST_DIR}/lib/fprime")
fprime_add_validation_flags()
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/lib/fprime" "F-Prime")

# Shared WARDEN wire protocol header (guard/include/warden/wire.h)
include_directories("${CMAKE_CURRENT_LIST_DIR}/../guard/include")
include_directories("${CMAKE_CURRENT_LIST_DIR}")

add_fprime_subdirectory("${CMAKE_CURRENT_LIST_DIR}/Components/")
add_fprime_subdirectory("${CMAKE_CURRENT_LIST_DIR}/WardenCore/")
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/WardenPayload/CMakeLists.txt")
  add_fprime_subdirectory("${CMAKE_CURRENT_LIST_DIR}/WardenPayload/")
endif()

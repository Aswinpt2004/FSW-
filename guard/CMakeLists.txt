# WARDEN guard: pure-logic core library (unit tested, fuzzed) + thin I/O executable.
add_library(warden_guard_core STATIC
  src/core/wire.cpp src/core/policy.cpp src/core/auth.cpp src/core/audit.cpp src/core/engine.cpp)
target_include_directories(warden_guard_core PUBLIC include src ${SODIUM_INCLUDE_DIRS})
target_compile_options(warden_guard_core PRIVATE ${WARDEN_WARN} -fno-exceptions -fno-rtti)
target_link_libraries(warden_guard_core PUBLIC ${SODIUM_LIBRARIES})

add_executable(warden_guard src/main.cpp)
target_compile_options(warden_guard PRIVATE ${WARDEN_WARN} -fno-exceptions -fno-rtti)
target_link_libraries(warden_guard PRIVATE warden_guard_core)
set_target_properties(warden_guard PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/guard)

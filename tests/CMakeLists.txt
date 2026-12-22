# Unit tests for the trusted components (GoogleTest).
find_package(GTest REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(TEST_POLICY ${CMAKE_CURRENT_BINARY_DIR}/policy.txt)
add_custom_command(OUTPUT ${TEST_POLICY}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/policy_compile.py ${CMAKE_SOURCE_DIR}/policy/policy.yaml > ${TEST_POLICY}
  DEPENDS ${CMAKE_SOURCE_DIR}/policy/policy.yaml ${CMAKE_SOURCE_DIR}/tools/policy_compile.py)
add_custom_target(test_policy DEPENDS ${TEST_POLICY})

add_executable(guard_tests
  guard/test_wire.cpp guard/test_policy.cpp guard/test_auth_audit.cpp guard/test_engine.cpp)
add_dependencies(guard_tests test_policy)
target_compile_definitions(guard_tests PRIVATE WARDEN_TEST_POLICY="${TEST_POLICY}")
target_compile_options(guard_tests PRIVATE -Wall -Wextra -Werror)
target_link_libraries(guard_tests PRIVATE warden_guard_core GTest::gtest_main)
include(GoogleTest)
gtest_discover_tests(guard_tests)

add_executable(audit_sample tools/audit_sample.cpp)
target_link_libraries(audit_sample PRIVATE warden_guard_core)
add_test(NAME audit_verify_py
  COMMAND ${Python3_EXECUTABLE} -m pytest -q ${CMAKE_CURRENT_SOURCE_DIR}/tools
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(audit_verify_py PROPERTIES ENVIRONMENT "WARDEN_BUILD=${CMAKE_BINARY_DIR}")

# Dissimilar safe controller: C99, no F', no shared code with the application.
add_executable(safe_controller safe_controller.c)
target_include_directories(safe_controller PRIVATE ${CMAKE_SOURCE_DIR}/guard/include)
target_compile_options(safe_controller PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion -Wsign-conversion -Wstrict-prototypes -std=c99 -D_DEFAULT_SOURCE)
target_link_libraries(safe_controller PRIVATE m)
set_target_properties(safe_controller PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/safe_controller)

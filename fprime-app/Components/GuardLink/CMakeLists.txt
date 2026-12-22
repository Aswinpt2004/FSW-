register_fprime_library(
    AUTOCODER_INPUTS
        "${CMAKE_CURRENT_LIST_DIR}/GuardLink.fpp"
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/GuardLink.cpp"
    DEPENDS
        Components_Types
)
target_compile_options(${FPRIME_CURRENT_MODULE} PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion -Wsign-conversion -Wold-style-cast)

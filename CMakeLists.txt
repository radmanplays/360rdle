cmake_minimum_required(VERSION 3.25)
project(360rdle C)

add_executable(360rdle src/main.c)
set_target_properties(360rdle PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS YES
)
target_include_directories(360rdle PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(360rdle PRIVATE -Wall -Wextra -Werror)
xsdk_add_xex(360rdle TITLE_ID 0x36305244 NAME "360rdle" VERSION 1.0.0.0)

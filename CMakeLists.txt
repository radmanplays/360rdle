cmake_minimum_required(VERSION 3.25)
project(360rdle C)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(FONT_ATLAS_HEADER ${CMAKE_CURRENT_BINARY_DIR}/font_atlas.h)
add_custom_command(
    OUTPUT ${FONT_ATLAS_HEADER}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_font_atlas.py --output ${FONT_ATLAS_HEADER}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_font_atlas.py
    VERBATIM
)

add_executable(360rdle src/main.c src/smooth_font.c ${FONT_ATLAS_HEADER})
set_target_properties(360rdle PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS YES
)
target_include_directories(360rdle PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_BINARY_DIR}
    ${XSDK_ROOT}/src
)
target_compile_options(360rdle PRIVATE -Wall -Wextra -Werror)
xsdk_add_xex(360rdle TITLE_ID 0x36305244 NAME "360rdle" VERSION 1.0.0.0)

cmake_minimum_required(VERSION 3.16)
project(edgelink VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" ON)

add_library(edgelink_warnings INTERFACE)
target_compile_options(edgelink_warnings INTERFACE
    -Wall
    -Wextra
    -Werror
    -Wpedantic
    -Wshadow
    -Wconversion
)

if(ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(edgelink_warnings INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(edgelink_warnings INTERFACE -fsanitize=address,undefined)
endif()

# Cross-platform pure-C common library (shared by STM32 & Linux)
add_library(edgelink_common STATIC
    common/src/ring_buffer.c
    common/src/crc16.c
    common/src/proto.c
)
target_include_directories(edgelink_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/common/include
)
target_link_libraries(edgelink_common PRIVATE
    edgelink_warnings
)

enable_testing()

add_subdirectory(gateway_linux)
add_subdirectory(tools)
add_subdirectory(tests)

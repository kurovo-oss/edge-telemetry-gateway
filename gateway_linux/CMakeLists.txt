find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)

add_library(edgelink_gateway_core STATIC
    src/storage.c
    src/msg_queue.c
    src/transport.c
    src/gateway.c
    src/cli.c
)

target_include_directories(edgelink_gateway_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(edgelink_gateway_core PUBLIC
    edgelink_common
    Threads::Threads
    SQLite::SQLite3
)

target_link_libraries(edgelink_gateway_core PRIVATE
    edgelink_warnings
)

add_executable(edgelink_gateway
    src/main.c
)

target_link_libraries(edgelink_gateway PRIVATE
    edgelink_gateway_core
    edgelink_warnings
)

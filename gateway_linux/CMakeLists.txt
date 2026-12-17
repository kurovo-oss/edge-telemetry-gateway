find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)

add_executable(edgelink_gateway
    src/main.c
)

target_link_libraries(edgelink_gateway PRIVATE
    edgelink_common
    edgelink_warnings
    Threads::Threads
    SQLite::SQLite3
)

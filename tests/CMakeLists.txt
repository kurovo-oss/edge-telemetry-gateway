add_executable(test_ring_buffer
    test_ring_buffer.c
)

target_link_libraries(test_ring_buffer PRIVATE
    edgelink_common
    edgelink_warnings
)

add_test(NAME test_ring_buffer COMMAND test_ring_buffer)

add_executable(test_proto
    test_proto.c
)

target_link_libraries(test_proto PRIVATE
    edgelink_common
    edgelink_warnings
)

add_test(NAME test_proto COMMAND test_proto)

add_executable(test_storage
    test_storage.c
)

target_link_libraries(test_storage PRIVATE
    edgelink_gateway_core
    edgelink_warnings
)

add_test(NAME test_storage COMMAND test_storage)

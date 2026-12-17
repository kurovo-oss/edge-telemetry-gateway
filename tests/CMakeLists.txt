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

add_executable(test_msg_queue
    test_msg_queue.c
)

target_link_libraries(test_msg_queue PRIVATE
    edgelink_gateway_core
    edgelink_warnings
)

add_test(NAME test_msg_queue COMMAND test_msg_queue)

add_executable(test_gateway_serial
    test_gateway_serial.c
)

target_link_libraries(test_gateway_serial PRIVATE
    edgelink_gateway_core
    edgelink_warnings
)

add_test(NAME test_gateway_serial COMMAND test_gateway_serial)

add_executable(test_ring_buffer
    test_ring_buffer.c
)

target_link_libraries(test_ring_buffer PRIVATE
    edgelink_common
    edgelink_warnings
)

add_test(NAME test_ring_buffer COMMAND test_ring_buffer)

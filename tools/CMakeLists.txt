add_executable(mock_device
    mock_device.c
)

target_link_libraries(mock_device PRIVATE
    edgelink_common
    edgelink_warnings
)

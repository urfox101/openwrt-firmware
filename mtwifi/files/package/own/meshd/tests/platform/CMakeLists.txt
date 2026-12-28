mesh_test(test_platform_core
	SOURCES test_agent_uplink.cpp test_backhaul.cpp test_config.cpp test_control_protocol.cpp test_json.cpp test_lan_refresh.cpp test_port_table.cpp test_status.cpp test_uci_text.cpp test_uplink_driver.cpp
		test_uplink_setup.cpp
	LIBRARIES meshd_platform_core)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	mesh_test(test_platform_linux SOURCES test_control_socket.cpp test_event_loop.cpp test_process.cpp test_supervisor.cpp LIBRARIES meshd_platform)
	# Needs root: builds a bridge in its own network namespace.
	mesh_test(test_platform_netns SOURCES test_transport.cpp LIBRARIES meshd_platform)
endif()

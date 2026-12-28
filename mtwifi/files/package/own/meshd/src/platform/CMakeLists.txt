# Decisions, parsing and formatting. No operating system calls: also built and tested on the PC.
add_library(meshd_platform_core STATIC agent_uplink.cpp backhaul.cpp config.cpp control_protocol.cpp json.cpp lan_refresh.cpp port_table.cpp status.cpp uci_text.cpp uplink_driver.cpp
	uplink_setup.cpp)
target_include_directories(meshd_platform_core PUBLIC ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(meshd_platform_core PUBLIC meshd_wire)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_library(meshd_platform STATIC bridge_guard.cpp control_client.cpp control_server.cpp event_loop.cpp netlink.cpp process.cpp supervisor.cpp system.cpp transport.cpp)
	target_link_libraries(meshd_platform PUBLIC meshd_platform_core)
endif()

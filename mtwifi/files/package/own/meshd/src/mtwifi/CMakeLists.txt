# Everything but the system calls, so that it can be tested on any machine.
add_library(meshd_mtwifi_core STATIC driver.cpp events.cpp processes.cpp radio.cpp requests.cpp settings.cpp site_survey.cpp stations.cpp uplink.cpp wireless_config.cpp)
target_include_directories(meshd_mtwifi_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(meshd_mtwifi_core PUBLIC meshd_wire)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_library(meshd_mtwifi STATIC linux_system.cpp)
	target_link_libraries(meshd_mtwifi PUBLIC meshd_mtwifi_core)
endif()

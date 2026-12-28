mesh_test(test_mtwifi
	SOURCES test_config.cpp test_driver.cpp test_events.cpp test_requests.cpp test_site_survey.cpp test_stations.cpp
	LIBRARIES meshd_mtwifi_core)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	mesh_test(test_mtwifi_linux SOURCES test_linux.cpp LIBRARIES meshd_mtwifi)
endif()

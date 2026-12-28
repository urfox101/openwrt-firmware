option(MESHD_APP "Link the meshd program" ON)

add_library(meshd_app OBJECT config_store.cpp daemon.cpp device_state.cpp main.cpp wiring.cpp)
target_link_libraries(meshd_app PUBLIC meshd_platform meshd_engine)
target_compile_definitions(meshd_app PRIVATE MESHD_VERSION="${PROJECT_VERSION}")

if(MESHD_APP)
	add_executable(meshd)
	target_link_libraries(meshd PRIVATE meshd_app meshd_mtwifi)
	install(TARGETS meshd RUNTIME DESTINATION sbin)
endif()

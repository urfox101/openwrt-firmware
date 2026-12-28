add_library(meshd_engine STATIC agent.cpp controller.cpp steering.cpp topology.cpp uplink_policy.cpp)
target_include_directories(meshd_engine PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(meshd_engine PUBLIC meshd_wire meshd_wsc)

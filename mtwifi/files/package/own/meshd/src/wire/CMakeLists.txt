add_library(meshd_wire STATIC bytes.cpp types.cpp tlv_1905.cpp tlv_multiap.cpp cmdu.cpp lldp.cpp al.cpp)
target_include_directories(meshd_wire PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(meshd_wire PUBLIC meshd_options)

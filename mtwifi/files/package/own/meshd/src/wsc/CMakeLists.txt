add_library(meshd_wsc STATIC crypto.cpp settings.cpp wsc.cpp)
target_include_directories(meshd_wsc PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(meshd_wsc PUBLIC meshd_wire)
target_link_libraries(meshd_wsc PRIVATE meshd_crypto)

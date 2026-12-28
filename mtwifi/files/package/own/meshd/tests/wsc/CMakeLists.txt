mesh_test(test_wsc SOURCES test_vectors.cpp test_wsc.cpp LIBRARIES meshd_wsc)
# The vectors and forged messages need the module's internal header files.
target_include_directories(test_wsc PRIVATE ${PROJECT_SOURCE_DIR}/src/wsc)

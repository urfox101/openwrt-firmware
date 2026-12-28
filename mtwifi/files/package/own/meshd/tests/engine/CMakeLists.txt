mesh_test(test_engine SOURCES test_agent.cpp test_controller.cpp test_simulation.cpp test_steering.cpp test_uplink_policy.cpp LIBRARIES meshd_engine)
target_include_directories(test_engine PRIVATE ${PROJECT_SOURCE_DIR}/src/engine)
# Replaces operator new to count memory, so it is a program of its own. AddressSanitizer
# has to have that for itself.
if(NOT MESHD_SANITIZE)
	mesh_test(test_engine_memory SOURCES test_memory.cpp LIBRARIES meshd_engine)
	if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
		# GCC inlines one half of the pair and then takes it for a mistake.
		target_compile_options(test_engine_memory PRIVATE -Wno-mismatched-new-delete)
	endif()
	if(MINGW)
		# The C++ library in a DLL would keep its own operator new.
		target_link_options(test_engine_memory PRIVATE -static)
	endif()
endif()

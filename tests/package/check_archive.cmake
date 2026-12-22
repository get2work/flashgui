if(NOT actual STREQUAL expected)
	message(FATAL_ERROR "Expected ${expected}, linked ${actual}")
endif()
message(STATUS "Linked ${actual}")

include_directories(${Spring_SOURCE_DIR}/rts/lib/asio/include)
include_directories(${Spring_SOURCE_DIR}/rts)
add_library(engineSystemNet STATIC
		"${CMAKE_CURRENT_SOURCE_DIR}/LocalConnection.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/LoopbackConnection.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/PackPacket.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/ProtocolDef.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/RawPacket.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/Socket.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/UDPConnection.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/UDPListener.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/UnpackPacket.cpp"
	)

option(RECOIL_ENABLE_CXX_MODULES "Use a C++ module for ProtocolDef in engineSystemNet" OFF)
if(RECOIL_ENABLE_CXX_MODULES)
	if(CMAKE_VERSION VERSION_LESS 3.28)
		message(FATAL_ERROR "RECOIL_ENABLE_CXX_MODULES requires CMake 3.28 or newer")
	endif()
	# CMake diagnoses unsupported compiler and generator combinations during generation.
	target_sources(engineSystemNet PRIVATE FILE_SET CXX_MODULES FILES ProtocolDef.cppm)
	set_source_files_properties(ProtocolDef.cpp PROPERTIES
		CXX_SCAN_FOR_MODULES ON
		COMPILE_DEFINITIONS RECOIL_USE_CXX_MODULES
	)
endif()

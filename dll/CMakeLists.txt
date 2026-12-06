# dll: run-time loading of shared libraries (dlopen / LoadLibraryExW), symbol lookup and import with
# library lifetime attached, executable / module location queries, and export macros for plugins.
# The design follows Boost.DLL (shared_library, import_symbol, runtime_symbol_info, alias) without its
# Boost dependencies; see README.md for the differences.
#
# STATIC: the component is stateless, so linking it into several shared libraries is safe, and
# <Windows.h> stays inside the .cpp files.
if(WIN32)
	set(LUX_CXX_DLL_PLATFORM_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/SharedLibrary.win32.cpp)
else()
	set(LUX_CXX_DLL_PLATFORM_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/SharedLibrary.posix.cpp)
endif()

add_component(
	COMPONENT_NAME dll
	NAMESPACE      lux::cxx
	STATIC
	SOURCE_FILES
		${CMAKE_CURRENT_SOURCE_DIR}/src/SharedLibrary.cpp
		${LUX_CXX_DLL_PLATFORM_SOURCE}
)

# Linked into shared libraries and plugins: position-independent, and hidden so every plugin that links
# it does not re-export its functions. "libdll.a" would also be too generic a name in a system libdir.
set_target_properties(dll PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	CXX_VISIBILITY_PRESET     hidden
	VISIBILITY_INLINES_HIDDEN ON
	OUTPUT_NAME               lux_cxx_dll
)
target_compile_features(dll PUBLIC cxx_std_20)

component_include_directories(
	dll
	BUILD_TIME_EXPORT
		${CMAKE_CURRENT_SOURCE_DIR}/include
	INSTALL_TIME
		include
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/pinclude
)

component_add_internal_dependencies(
	dll
		lux::cxx::compile_time
		lux::cxx::core
)

# dlopen/dlsym live in libdl on older glibc; empty elsewhere.
if(CMAKE_DL_LIBS)
	target_link_libraries(dll PRIVATE ${CMAKE_DL_LIBS})
endif()

set(ENABLE_DLL_TEST ${LUX_CXX_BUILD_TESTS} CACHE BOOL "Enable dll tests")
if(ENABLE_DLL_TEST AND BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
	add_subdirectory(test)
endif()

lux_add_header_self_containment(
	dll_header_self_containment
	lux::cxx::dll
	lux/cxx/dll/Decoration.hpp
	lux/cxx/dll/Dll.hpp
	lux/cxx/dll/DllDirectory.hpp
	lux/cxx/dll/DllError.hpp
	lux/cxx/dll/Export.hpp
	lux/cxx/dll/Import.hpp
	lux/cxx/dll/LoadOptions.hpp
	lux/cxx/dll/RuntimeSymbolInfo.hpp
	lux/cxx/dll/SharedLibrary.hpp
)

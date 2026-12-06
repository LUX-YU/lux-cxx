# Test images live in their own directories (never next to dll_test), so the tests exercise real path
# resolution and dependency search instead of the "application directory" shortcut:
#   artifacts/modules/      lux_dll_test_module      exports, aliases, thisModuleLocation()
#   artifacts/plugins/      lux_dll_test_dependent   imports a function from ...
#   artifacts/dependencies/ lux_dll_test_dependency  ... this shared library
set(LUX_DLL_TEST_ARTIFACTS ${CMAKE_CURRENT_BINARY_DIR}/artifacts)

function(lux_dll_test_place TARGET SUBDIRECTORY)
	# $<1:...> keeps multi-config generators from appending a per-configuration directory.
	set_target_properties(${TARGET} PROPERTIES
		PREFIX                   ""
		DEBUG_POSTFIX            ""
		CXX_VISIBILITY_PRESET    hidden
		VISIBILITY_INLINES_HIDDEN ON
		LIBRARY_OUTPUT_DIRECTORY "$<1:${LUX_DLL_TEST_ARTIFACTS}/${SUBDIRECTORY}>"
		RUNTIME_OUTPUT_DIRECTORY "$<1:${LUX_DLL_TEST_ARTIFACTS}/${SUBDIRECTORY}>"
	)
	target_compile_features(${TARGET} PRIVATE cxx_std_20)
endfunction()

add_library(lux_dll_test_module MODULE ${CMAKE_CURRENT_SOURCE_DIR}/test_module.cpp)
target_link_libraries(lux_dll_test_module PRIVATE lux::cxx::dll)
lux_dll_test_place(lux_dll_test_module modules)

add_library(lux_dll_test_dependency SHARED ${CMAKE_CURRENT_SOURCE_DIR}/test_dependency.cpp)
target_link_libraries(lux_dll_test_dependency PRIVATE lux::cxx::dll)
lux_dll_test_place(lux_dll_test_dependency dependencies)

add_library(lux_dll_test_dependent MODULE ${CMAKE_CURRENT_SOURCE_DIR}/test_dependent.cpp)
target_link_libraries(lux_dll_test_dependent PRIVATE lux_dll_test_dependency lux::cxx::dll)
lux_dll_test_place(lux_dll_test_dependent plugins)

add_executable(dll_test ${CMAKE_CURRENT_SOURCE_DIR}/dll_test.cpp)
target_link_libraries(dll_test PRIVATE lux::cxx::dll)
target_compile_features(dll_test PRIVATE cxx_std_20)
# Exports lux_dll_test_host_value so SharedLibrary::openProgram() lookups can be tested (-rdynamic on ELF).
set_target_properties(dll_test PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(dll_test lux_dll_test_module lux_dll_test_dependent)

add_test(
	NAME    dll_test
	COMMAND dll_test
		$<TARGET_FILE:lux_dll_test_module>
		$<TARGET_FILE:lux_dll_test_dependent>
		$<TARGET_FILE:lux_dll_test_dependency>
)

#include <lux/cxx/dll/Export.hpp>

extern "C" LUX_CXX_DLL_IMPORT int lux_dll_test_dependency_value();

extern "C" LUX_CXX_DLL_EXPORT int lux_dll_test_dependent_value()
{
	return lux_dll_test_dependency_value() * 6;
}

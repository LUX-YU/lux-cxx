#include <lux/cxx/dll/Export.hpp>
#include <lux/cxx/dll/RuntimeSymbolInfo.hpp>

#include <string>

extern "C" LUX_CXX_DLL_EXPORT int lux_dll_test_add(int left, int right)
{
	return left + right;
}

extern "C" LUX_CXX_DLL_EXPORT int lux_dll_test_counter = 42;

namespace lux_dll_test
{
	struct Config
	{
		int         version;
		const char* name;
	};

	int multiply(int left, int right) noexcept
	{
		return left * right;
	}

	const Config config{3, "module"};
} // namespace lux_dll_test

LUX_CXX_DLL_ALIAS(lux_dll_test::multiply, lux_dll_test_multiply)
LUX_CXX_DLL_ALIAS(lux_dll_test::config, lux_dll_test_config)

/// UTF-8 path of this module as seen from inside it (thisModuleLocation must not resolve to the host).
extern "C" LUX_CXX_DLL_EXPORT const char* lux_dll_test_module_location()
{
	static const std::string location = [] {
		const auto result = lux::cxx::dll::thisModuleLocation();
		if (!result)
			return std::string{};
		const std::u8string text = result->u8string();
		return std::string(text.begin(), text.end());
	}();
	return location.c_str();
}

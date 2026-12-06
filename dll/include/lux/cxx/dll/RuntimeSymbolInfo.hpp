#pragma once

#include <filesystem>

#include <lux/cxx/dll/DllError.hpp>
#include <lux/cxx/dll/detail/SymbolCast.hpp>

namespace lux::cxx::dll
{
	/// Absolute path of the running executable.
	[[nodiscard]] DllResult<std::filesystem::path> programLocation();

	/// Absolute path of the executable or shared library whose image contains `address`
	/// (Windows: GetModuleHandleExW(FROM_ADDRESS); POSIX: dladdr). Fails for addresses outside
	/// every loaded image, such as heap or stack addresses.
	[[nodiscard]] DllResult<std::filesystem::path> addressLocation(const void* address);

	/// Location of the image that defines `symbol`, a function or an object with static storage.
	template <typename T>
	[[nodiscard]] DllResult<std::filesystem::path> symbolLocation(T& symbol)
	{
		return addressLocation(detail::addressOf(symbol));
	}

	namespace
	{
		/// Location of the image this translation unit was linked into: the executable, or the shared
		/// library that contains the calling code. It has internal linkage on purpose: every translation
		/// unit gets its own copy, so its address always lies in the caller's image. An external inline
		/// function could be resolved to another image's copy (symbol interposition on ELF).
		[[maybe_unused]] inline DllResult<std::filesystem::path> thisModuleLocation()
		{
			return symbolLocation(thisModuleLocation);
		}
	} // namespace
} // namespace lux::cxx::dll

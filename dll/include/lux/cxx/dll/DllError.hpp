#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

#include <lux/cxx/compile_time/expected.hpp>

namespace lux::cxx::dll
{
	enum class EDllError : std::uint8_t
	{
		INVALID_ARGUMENT,     ///< Empty path or symbol name, an address outside every loaded module, ...
		FILE_NOT_FOUND,       ///< The library file itself does not exist.
		DEPENDENCY_NOT_FOUND, ///< The file exists, but a library it depends on could not be found.
		BAD_FORMAT,           ///< Not a loadable image for this process (wrong architecture, corrupt, not a library).
		LOAD_FAILED,          ///< Any other loader failure (initializer failed, missing imported symbol, ...).
		NOT_LOADED,           ///< The handle is empty, or ELoadFlags::NO_LOAD found no loaded library.
		SYMBOL_NOT_FOUND,
		NOT_SUPPORTED,        ///< The operation does not exist on this platform or for this kind of handle.
	};

	/// Failure description. Only built on the failure path; successful calls never allocate one.
	struct DllError
	{
		EDllError       code = EDllError::LOAD_FAILED;
		std::error_code native;  ///< GetLastError() on Windows, errno where the platform reports one, else empty.
		std::string     message; ///< UTF-8; names the path or symbol and carries the system's own text.
	};

	template <typename T>
	using DllResult = lux::cxx::expected<T, DllError>;

	[[nodiscard]] std::string_view toString(EDllError code) noexcept;
} // namespace lux::cxx::dll

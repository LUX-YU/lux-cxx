#pragma once

#include <cstring>
#include <memory>
#include <type_traits>

namespace lux::cxx::dll::detail
{
	/// Converts a symbol address to `T*` for object and function types alike. Object pointers use a plain
	/// cast; function pointers go through memcpy because ISO C++ only conditionally supports casting
	/// between object and function pointers (every target this library supports allows it, but compilers
	/// warn about the cast under -Wpedantic).
	template <typename T>
	[[nodiscard]] inline T* symbolCast(void* address) noexcept
	{
		if constexpr (std::is_function_v<T>)
		{
			static_assert(sizeof(T*) == sizeof(void*), "function pointers must be pointer-sized");
			T* function = nullptr;
			std::memcpy(&function, &address, sizeof(function));
			return function;
		}
		else
		{
			return static_cast<T*>(address);
		}
	}

	template <typename T>
	[[nodiscard]] inline const void* addressOf(T& symbol) noexcept
	{
		if constexpr (std::is_function_v<T>)
		{
			T*          function = &symbol;
			const void* address = nullptr;
			std::memcpy(&address, &function, sizeof(address));
			return address;
		}
		else
		{
			return static_cast<const void*>(std::addressof(symbol));
		}
	}
} // namespace lux::cxx::dll::detail

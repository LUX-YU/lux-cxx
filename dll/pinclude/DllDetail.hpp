#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include <lux/cxx/dll/DllError.hpp>
#include <lux/cxx/dll/LoadOptions.hpp>

namespace lux::cxx::dll::detail
{
	struct OpenedLibrary
	{
		void*                 handle = nullptr;
		std::filesystem::path location;
	};

	[[nodiscard]] std::string toUtf8(const std::filesystem::path& path);

	[[nodiscard]] inline DllError makeError(EDllError code, std::string message, std::error_code native = {})
	{
		return DllError{code, native, std::move(message)};
	}

	/// NUL-terminated copy of a string_view; stays on the stack for names shorter than the buffer.
	class TerminatedName final
	{
	public:
		explicit TerminatedName(std::string_view name);

		TerminatedName(const TerminatedName&) = delete;
		TerminatedName& operator=(const TerminatedName&) = delete;

		[[nodiscard]] const char* c_str() const noexcept
		{
			return c_str_;
		}

	private:
		static constexpr std::size_t kStackCapacity = 256;

		char        stack_[kStackCapacity];
		std::string heap_;
		const char* c_str_ = nullptr;
	};

	// Implemented once per platform (SharedLibrary.win32.cpp / SharedLibrary.posix.cpp).

	/// `system_search`: `path` is a bare name handed to the platform search as-is.
	[[nodiscard]] DllResult<OpenedLibrary> platformOpen(
		const std::filesystem::path& path,
		const LoadOptions&           options,
		bool                         system_search
	);
	[[nodiscard]] DllResult<OpenedLibrary> platformOpenProgram();
	void                                   platformClose(void* handle) noexcept;
	[[nodiscard]] void*                    platformSymbol(void* handle, const char* name) noexcept;
	[[nodiscard]] DllResult<void*>         platformFindSymbol(
		void*                        handle,
		const char*                  name,
		const std::filesystem::path& location
	);
} // namespace lux::cxx::dll::detail

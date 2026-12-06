#include <lux/cxx/dll/DllDirectory.hpp>
#include <lux/cxx/dll/RuntimeSymbolInfo.hpp>

#include "DllDetail.hpp"

#include <cstring>
#include <string>
#include <system_error>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace lux::cxx::dll
{
	namespace
	{
		/// The longest path Win32 accepts, in UTF-16 code units.
		constexpr DWORD kMaxPathLength = 32768;

		[[nodiscard]] std::string wideToUtf8(std::wstring_view text)
		{
			if (text.empty())
				return {};
			const int length = static_cast<int>(text.size());
			const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
			std::string result(static_cast<std::size_t>(size), '\0');
			::WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), size, nullptr, nullptr);
			return result;
		}

		[[nodiscard]] std::string systemMessage(DWORD code)
		{
			LPWSTR      buffer = nullptr;
			const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
				| FORMAT_MESSAGE_IGNORE_INSERTS;
			const DWORD length = ::FormatMessageW(
				flags,
				nullptr,
				code,
				MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
				reinterpret_cast<LPWSTR>(&buffer),
				0,
				nullptr
			);
			std::string message = length != 0 ? wideToUtf8(std::wstring_view(buffer, length)) : std::string{};
			if (buffer != nullptr)
				::LocalFree(buffer);
			while (!message.empty() && (message.back() == '\n' || message.back() == '\r' || message.back() == ' '))
				message.pop_back();
			if (message.empty())
				message = "unknown error";
			return message + " (error " + std::to_string(code) + ")";
		}

		[[nodiscard]] DllError windowsError(EDllError code, DWORD native, std::string context)
		{
			return detail::makeError(
				code,
				std::move(context) + ": " + systemMessage(native),
				std::error_code(static_cast<int>(native), std::system_category())
			);
		}

		[[nodiscard]] lux::cxx::unexpected<DllError> windowsFailure(EDllError code, DWORD native, std::string context)
		{
			return lux::cxx::unexpected(windowsError(code, native, std::move(context)));
		}

		/// Handles from LOAD_LIBRARY_AS_DATAFILE / AS_IMAGE_RESOURCE carry tag bits in the low two bits
		/// (LDR_IS_RESOURCE); they map the file without running code, so symbols cannot be resolved.
		[[nodiscard]] bool isResourceHandle(void* handle) noexcept
		{
			return (reinterpret_cast<ULONG_PTR>(handle) & 3u) != 0;
		}

		[[nodiscard]] DllResult<std::filesystem::path> moduleFileName(HMODULE module)
		{
			std::wstring buffer(MAX_PATH, L'\0');
			for (;;)
			{
				const DWORD capacity = static_cast<DWORD>(buffer.size());
				const DWORD length = ::GetModuleFileNameW(module, buffer.data(), capacity);
				if (length == 0)
					return windowsFailure(EDllError::INVALID_ARGUMENT, ::GetLastError(), "GetModuleFileNameW failed");
				// A truncated result fills the whole buffer (ERROR_INSUFFICIENT_BUFFER); grow and retry.
				if (length < capacity)
				{
					buffer.resize(length);
					return std::filesystem::path(std::move(buffer));
				}
				if (capacity >= kMaxPathLength)
					return windowsFailure(EDllError::INVALID_ARGUMENT, ERROR_INSUFFICIENT_BUFFER, "GetModuleFileNameW");
				buffer.resize(buffer.size() * 2);
			}
		}

		[[nodiscard]] std::string_view searchName(EDependencySearch search) noexcept
		{
			switch (search)
			{
			case EDependencySearch::LIBRARY_DIRECTORY_FIRST:
				return "library directory first";
			case EDependencySearch::RESTRICTED:
				return "restricted";
			case EDependencySearch::SYSTEM_DEFAULT:
				return "system default";
			}
			return "unknown";
		}

		[[nodiscard]] DllError classifyLoadError(
			DWORD                        native,
			const std::filesystem::path& path,
			const LoadOptions&           options,
			bool                         system_search
		)
		{
			const std::string subject = "cannot load '" + detail::toUtf8(path) + "'";
			std::error_code   exists_error;
			const bool        file_exists = !system_search && std::filesystem::is_regular_file(path, exists_error);
			switch (native)
			{
			case ERROR_MOD_NOT_FOUND:
			case ERROR_FILE_NOT_FOUND:
			case ERROR_PATH_NOT_FOUND:
				if (file_exists)
				{
					// The file is there, so the module the loader could not find is one of its imports.
					const std::string search(searchName(options.dependency_search));
					return windowsError(
						EDllError::DEPENDENCY_NOT_FOUND,
						native,
						subject + ": a library it depends on was not found (dependency search: " + search + ")"
					);
				}
				return windowsError(EDllError::FILE_NOT_FOUND, native, subject);
			case ERROR_BAD_EXE_FORMAT:
			case ERROR_EXE_MACHINE_TYPE_MISMATCH:
			case ERROR_INVALID_EXE_SIGNATURE:
			case ERROR_BAD_FORMAT:
				return windowsError(EDllError::BAD_FORMAT, native, subject);
			case ERROR_PROC_NOT_FOUND:
				return windowsError(
					EDllError::LOAD_FAILED,
					native,
					subject + ": a symbol it imports is missing from one of its dependencies"
				);
			case ERROR_DLL_INIT_FAILED:
				return windowsError(EDllError::LOAD_FAILED, native, subject + ": its initialization routine failed");
			default:
				return windowsError(EDllError::LOAD_FAILED, native, subject);
			}
		}

		[[nodiscard]] DWORD searchFlags(EDependencySearch search, bool absolute) noexcept
		{
			switch (search)
			{
			case EDependencySearch::LIBRARY_DIRECTORY_FIRST:
				// Undefined for relative paths per the LoadLibraryExW documentation.
				return absolute ? LOAD_WITH_ALTERED_SEARCH_PATH : 0;
			case EDependencySearch::RESTRICTED:
				return LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | (absolute ? LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR : 0);
			case EDependencySearch::SYSTEM_DEFAULT:
				return 0;
			}
			return 0;
		}

		/// LoadLibraryExW with the critical-error and open-file dialogs suppressed for this thread, so a
		/// corrupt image fails with an error code instead of a modal message box.
		[[nodiscard]] HMODULE loadQuietly(const wchar_t* name, DWORD flags, DWORD& error) noexcept
		{
			DWORD      previous_mode = 0;
			const DWORD quiet_mode = SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX;
			const BOOL  mode_changed = ::SetThreadErrorMode(quiet_mode, &previous_mode);
			HMODULE    module = ::LoadLibraryExW(name, nullptr, flags);
			error = module == nullptr ? ::GetLastError() : ERROR_SUCCESS;
			if (mode_changed != FALSE)
				::SetThreadErrorMode(previous_mode, nullptr);
			return module;
		}
	} // namespace

	namespace detail
	{
		DllResult<OpenedLibrary> platformOpen(
			const std::filesystem::path& path,
			const LoadOptions&           options,
			bool                         system_search
		)
		{
			// LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR rejects forward slashes, and the loader appends ".dll" to names
			// without an extension unless they end in '.', which would break the exact-path contract.
			std::filesystem::path native_path = path;
			native_path.make_preferred();
			std::wstring name = native_path.native();
			if (!native_path.has_extension())
				name.push_back(L'.');

			HMODULE module = nullptr;
			if (options.flags.containsAny(ELoadFlags::NO_LOAD))
			{
				if (::GetModuleHandleExW(0, name.c_str(), &module) == FALSE)
				{
					const DWORD error = ::GetLastError();
					return windowsFailure(EDllError::NOT_LOADED, error, "'" + toUtf8(path) + "' is not loaded");
				}
			}
			else
			{
				const DWORD search = searchFlags(options.dependency_search, native_path.is_absolute());
				DWORD       error = ERROR_SUCCESS;
				module = loadQuietly(name.c_str(), options.native_flags | search, error);
				if (module == nullptr)
					return lux::cxx::unexpected(classifyLoadError(error, path, options, system_search));
			}

			const bool is_resource = isResourceHandle(module);
			if (options.flags.containsAny(ELoadFlags::PIN) && !is_resource)
			{
				HMODULE    pinned = nullptr;
				const BOOL is_pinned = ::GetModuleHandleExW(
					GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
					reinterpret_cast<LPCWSTR>(module),
					&pinned
				);
				if (is_pinned == FALSE)
				{
					const DWORD error = ::GetLastError();
					::FreeLibrary(module);
					return windowsFailure(EDllError::LOAD_FAILED, error, "cannot pin '" + toUtf8(path) + "'");
				}
			}

			// GetModuleFileNameW reports the file actually mapped, which also resolves system searches.
			OpenedLibrary opened{module, native_path};
			if (!is_resource)
			{
				if (auto location = moduleFileName(module))
					opened.location = std::move(*location);
			}
			return opened;
		}

		DllResult<OpenedLibrary> platformOpenProgram()
		{
			HMODULE module = nullptr;
			if (::GetModuleHandleExW(0, nullptr, &module) == FALSE)
				return windowsFailure(EDllError::LOAD_FAILED, ::GetLastError(), "cannot open the program image");
			auto location = moduleFileName(nullptr);
			if (!location)
			{
				::FreeLibrary(module);
				return lux::cxx::unexpected(std::move(location.error()));
			}
			return OpenedLibrary{module, std::move(*location)};
		}

		void platformClose(void* handle) noexcept
		{
			::FreeLibrary(static_cast<HMODULE>(handle));
		}

		void* platformSymbol(void* handle, const char* name) noexcept
		{
			if (isResourceHandle(handle))
				return nullptr;
			const FARPROC procedure = ::GetProcAddress(static_cast<HMODULE>(handle), name);
			void*         address = nullptr;
			std::memcpy(&address, &procedure, sizeof(address));
			return address;
		}

		DllResult<void*> platformFindSymbol(void* handle, const char* name, const std::filesystem::path& location)
		{
			const std::string subject = "symbol '" + std::string(name) + "'";
			if (isResourceHandle(handle))
			{
				return lux::cxx::unexpected(makeError(
					EDllError::NOT_SUPPORTED,
					subject + ": '" + toUtf8(location) + "' is mapped as a resource without code"
				));
			}
			void* address = platformSymbol(handle, name);
			if (address == nullptr)
			{
				const DWORD error = ::GetLastError();
				const std::string message = subject + " not found in '" + toUtf8(location) + "'";
				return windowsFailure(EDllError::SYMBOL_NOT_FOUND, error, message);
			}
			return address;
		}
	} // namespace detail

	DllResult<std::filesystem::path> programLocation()
	{
		return moduleFileName(nullptr);
	}

	DllResult<std::filesystem::path> addressLocation(const void* address)
	{
		if (address == nullptr)
			return windowsFailure(EDllError::INVALID_ARGUMENT, ERROR_INVALID_ADDRESS, "null address");
		HMODULE    module = nullptr;
		const BOOL found = ::GetModuleHandleExW(
			GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			static_cast<LPCWSTR>(address),
			&module
		);
		if (found == FALSE)
		{
			const DWORD error = ::GetLastError();
			return windowsFailure(EDllError::INVALID_ARGUMENT, error, "address is not inside a loaded image");
		}
		return moduleFileName(module);
	}

	DllResult<DllDirectory> DllDirectory::add(const std::filesystem::path& directory)
	{
		const std::string subject = "DLL directory '" + detail::toUtf8(directory) + "'";
		if (!directory.is_absolute())
			return lux::cxx::unexpected(detail::makeError(EDllError::INVALID_ARGUMENT, subject + " is not absolute"));
		std::filesystem::path native_path = directory;
		native_path.make_preferred();
		DLL_DIRECTORY_COOKIE cookie = ::AddDllDirectory(native_path.c_str());
		if (cookie == nullptr)
			return windowsFailure(EDllError::INVALID_ARGUMENT, ::GetLastError(), "cannot add " + subject);
		return DllDirectory(cookie);
	}

	void DllDirectory::remove() noexcept
	{
		if (cookie_ != nullptr)
		{
			::RemoveDllDirectory(static_cast<DLL_DIRECTORY_COOKIE>(cookie_));
			cookie_ = nullptr;
		}
	}
} // namespace lux::cxx::dll

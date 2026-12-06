#include <lux/cxx/dll/DllDirectory.hpp>
#include <lux/cxx/dll/RuntimeSymbolInfo.hpp>

#include "DllDetail.hpp"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <system_error>

#include <dlfcn.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__)
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

#if defined(__GLIBC__) || defined(__FreeBSD__)
#include <link.h>
#define LUX_CXX_DLL_HAS_DLINFO 1
#endif

namespace lux::cxx::dll
{
	namespace
	{
		[[nodiscard]] lux::cxx::unexpected<DllError> failure(
			EDllError       code,
			std::string     message,
			std::error_code native = {}
		)
		{
			return lux::cxx::unexpected(detail::makeError(code, std::move(message), native));
		}

		/// Reads and clears the loader's error state. glibc, musl and macOS keep it per thread; POSIX
		/// itself does not promise that, so concurrent loads on other platforms may mix up messages.
		[[nodiscard]] std::string takeDlerror()
		{
			const char* text = ::dlerror();
			return text != nullptr ? std::string(text) : std::string("unknown dynamic loader error");
		}

		[[nodiscard]] bool contains(std::string_view text, std::string_view needle) noexcept
		{
			return text.find(needle) != std::string_view::npos;
		}

		/// dlerror() only returns text, so the category is inferred from glibc, musl and dyld wording.
		/// Unrecognized text falls back to LOAD_FAILED, never to a wrong specific category.
		[[nodiscard]] DllError classifyLoadError(
			const std::string&           text,
			const std::filesystem::path& path,
			bool                         system_search,
			bool                         no_load
		)
		{
			const std::string file = "'" + detail::toUtf8(path) + "'";
			if (no_load)
				return detail::makeError(EDllError::NOT_LOADED, file + " is not loaded: " + text);

			const std::string subject = "cannot load " + file + ": ";
			std::error_code   exists_error;
			const bool        file_exists = !system_search && std::filesystem::is_regular_file(path, exists_error);
			if (!system_search && !file_exists)
				return detail::makeError(EDllError::FILE_NOT_FOUND, subject + text);

			const bool bad_format = contains(text, "invalid ELF header") || contains(text, "wrong ELF class")
				|| contains(text, "file too short") || contains(text, "not a mach-o file")
				|| contains(text, "incompatible architecture") || contains(text, "wrong architecture")
				|| contains(text, "Exec format error") || contains(text, "only ET_DYN and ET_EXEC");
			if (bad_format)
				return detail::makeError(EDllError::BAD_FORMAT, subject + text);

			// The requested file exists, so a "cannot open" message is about one of its dependencies.
			const bool missing_library = contains(text, "cannot open shared object file")
				|| contains(text, "Library not loaded") || contains(text, "Error loading shared library");
			if (missing_library && file_exists)
				return detail::makeError(EDllError::DEPENDENCY_NOT_FOUND, subject + text);
			if (missing_library && system_search)
				return detail::makeError(EDllError::FILE_NOT_FOUND, subject + text);
			return detail::makeError(EDllError::LOAD_FAILED, subject + text);
		}

#if defined(__APPLE__)
		/// dyld encodes mode bits in the low bits of dlopen handles.
		[[nodiscard]] std::uintptr_t stripHandle(void* handle) noexcept
		{
			return reinterpret_cast<std::uintptr_t>(handle) & ~static_cast<std::uintptr_t>(3);
		}
#endif

		/// Path of the file behind a handle opened through the platform search.
		[[nodiscard]] std::optional<std::filesystem::path> loadedPath(void* handle)
		{
#if defined(LUX_CXX_DLL_HAS_DLINFO)
			struct link_map* map = nullptr;
			const bool       has_name = ::dlinfo(handle, RTLD_DI_LINKMAP, &map) == 0 && map != nullptr
				&& map->l_name != nullptr && map->l_name[0] != '\0';
			if (has_name)
				return std::filesystem::path(map->l_name);
			(void)::dlerror();
#elif defined(__APPLE__)
			// RTLD_NOLOAD only adds a reference to an image that is already loaded; it never loads one.
			const std::uint32_t count = ::_dyld_image_count();
			for (std::uint32_t i = 0; i < count; ++i)
			{
				const char* name = ::_dyld_get_image_name(i);
				if (name == nullptr)
					continue;
				void* probe = ::dlopen(name, RTLD_LAZY | RTLD_NOLOAD);
				if (probe == nullptr)
					continue;
				const bool same = stripHandle(probe) == stripHandle(handle);
				::dlclose(probe);
				if (same)
					return std::filesystem::path(name);
			}
			(void)::dlerror();
#else
			(void)handle;
#endif
			return std::nullopt;
		}

		[[nodiscard]] DllResult<int> dlopenMode(const LoadOptions& options)
		{
			const auto& flags = options.flags;
			int         mode = flags.containsAny(ELoadFlags::LAZY_BINDING) ? RTLD_LAZY : RTLD_NOW;
			mode |= flags.containsAny(ELoadFlags::GLOBAL_SYMBOLS) ? RTLD_GLOBAL : RTLD_LOCAL;
			if (flags.containsAny(ELoadFlags::PIN))
			{
#if defined(RTLD_NODELETE)
				mode |= RTLD_NODELETE;
#else
				return failure(EDllError::NOT_SUPPORTED, "ELoadFlags::PIN needs RTLD_NODELETE");
#endif
			}
			if (flags.containsAny(ELoadFlags::NO_LOAD))
			{
#if defined(RTLD_NOLOAD)
				mode |= RTLD_NOLOAD;
#else
				return failure(EDllError::NOT_SUPPORTED, "ELoadFlags::NO_LOAD needs RTLD_NOLOAD");
#endif
			}
			return mode | static_cast<int>(options.native_flags);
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
			const auto mode = dlopenMode(options);
			if (!mode)
				return lux::cxx::unexpected(mode.error());

			(void)::dlerror();
			void* handle = ::dlopen(path.c_str(), *mode);
			if (handle == nullptr)
			{
				const bool no_load = options.flags.containsAny(ELoadFlags::NO_LOAD);
				return lux::cxx::unexpected(classifyLoadError(takeDlerror(), path, system_search, no_load));
			}

			OpenedLibrary opened{handle, path};
			if (system_search)
			{
				if (auto resolved = loadedPath(handle))
					opened.location = std::move(*resolved);
			}
			return opened;
		}

		DllResult<OpenedLibrary> platformOpenProgram()
		{
			(void)::dlerror();
			void* handle = ::dlopen(nullptr, RTLD_NOW | RTLD_LOCAL);
			if (handle == nullptr)
				return failure(EDllError::LOAD_FAILED, "cannot open the program image: " + takeDlerror());
			auto location = programLocation();
			return OpenedLibrary{handle, location ? std::move(*location) : std::filesystem::path{}};
		}

		void platformClose(void* handle) noexcept
		{
			::dlclose(handle);
		}

		void* platformSymbol(void* handle, const char* name) noexcept
		{
			return ::dlsym(handle, name);
		}

		DllResult<void*> platformFindSymbol(void* handle, const char* name, const std::filesystem::path& location)
		{
			// A null result is only an error when dlerror() says so: a symbol may legitimately be null.
			(void)::dlerror();
			void* address = ::dlsym(handle, name);
			if (address == nullptr)
			{
				const char* text = ::dlerror();
				if (text != nullptr)
				{
					const std::string subject = "symbol '" + std::string(name) + "'";
					const std::string message = subject + " not found in '" + toUtf8(location) + "': " + text;
					return failure(EDllError::SYMBOL_NOT_FOUND, message);
				}
			}
			return address;
		}
	} // namespace detail

	DllResult<std::filesystem::path> programLocation()
	{
		std::error_code error;
#if defined(__APPLE__)
		std::uint32_t size = 0;
		::_NSGetExecutablePath(nullptr, &size);
		std::string buffer(size, '\0');
		if (::_NSGetExecutablePath(buffer.data(), &size) != 0)
			return failure(EDllError::NOT_SUPPORTED, "_NSGetExecutablePath failed");
		buffer.resize(std::strlen(buffer.c_str()));
		// Unlike /proc/self/exe the result may contain symlinks or "..".
		std::filesystem::path location = std::filesystem::weakly_canonical(buffer, error);
		if (error)
			location = buffer;
		return location;
#elif defined(__FreeBSD__)
		int         mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
		std::size_t size = 0;
		if (::sysctl(mib, 4, nullptr, &size, nullptr, 0) != 0)
			return failure(EDllError::NOT_SUPPORTED, "sysctl failed", std::error_code(errno, std::generic_category()));
		std::string buffer(size, '\0');
		if (::sysctl(mib, 4, buffer.data(), &size, nullptr, 0) != 0)
			return failure(EDllError::NOT_SUPPORTED, "sysctl failed", std::error_code(errno, std::generic_category()));
		buffer.resize(std::strlen(buffer.c_str()));
		return std::filesystem::path(buffer);
#else
#if defined(__NetBSD__)
		const char* link = "/proc/curproc/exe";
#else
		const char* link = "/proc/self/exe";
#endif
		std::filesystem::path location = std::filesystem::read_symlink(link, error);
		if (error)
		{
			const std::string message = std::string("cannot read ") + link + ": " + error.message();
			return failure(EDllError::NOT_SUPPORTED, message, error);
		}
		return location;
#endif
	}

	DllResult<std::filesystem::path> addressLocation(const void* address)
	{
		Dl_info    info{};
		const bool found = address != nullptr && ::dladdr(const_cast<void*>(address), &info) != 0
			&& info.dli_fname != nullptr;
		if (!found)
			return failure(EDllError::INVALID_ARGUMENT, "address is not inside a loaded image");
		std::filesystem::path location(info.dli_fname);
		// The main program can be reported with an empty or argv[0]-style relative name.
		if (location.empty() || !location.is_absolute())
			return programLocation();
		return location;
	}

	DllResult<DllDirectory> DllDirectory::add(const std::filesystem::path& directory)
	{
		if (!directory.is_absolute())
		{
			const std::string message = "DLL directory '" + detail::toUtf8(directory) + "' is not absolute";
			return failure(EDllError::INVALID_ARGUMENT, message);
		}
		return DllDirectory();
	}

	void DllDirectory::remove() noexcept
	{
		cookie_ = nullptr;
	}
} // namespace lux::cxx::dll

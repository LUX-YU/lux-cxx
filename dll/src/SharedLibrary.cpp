#include <lux/cxx/dll/Decoration.hpp>
#include <lux/cxx/dll/DllDirectory.hpp>
#include <lux/cxx/dll/SharedLibrary.hpp>

#include "DllDetail.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <system_error>
#include <utility>
#include <vector>

namespace lux::cxx::dll
{
	namespace detail
	{
		std::string toUtf8(const std::filesystem::path& path)
		{
			const std::u8string text = path.u8string();
			return std::string(text.begin(), text.end());
		}

		TerminatedName::TerminatedName(std::string_view name)
		{
			if (name.size() < kStackCapacity)
			{
				std::memcpy(stack_, name.data(), name.size());
				stack_[name.size()] = '\0';
				c_str_ = stack_;
			}
			else
			{
				heap_.assign(name);
				c_str_ = heap_.c_str();
			}
		}
	} // namespace detail

	namespace
	{
		/// A file name with no directory or drive part, e.g. "foo.dll" but not "./foo.dll" or "C:foo.dll".
		[[nodiscard]] bool isBareName(const std::filesystem::path& path)
		{
			return !path.has_root_path() && !path.has_parent_path();
		}

		[[nodiscard]] std::string lowerAscii(std::string text)
		{
			for (char& c : text)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return text;
		}

		[[nodiscard]] bool startsWithPrefix(const std::filesystem::path& file_name)
		{
			if (kLibraryPrefix.empty())
				return true;
			return detail::toUtf8(file_name).starts_with(kLibraryPrefix);
		}

		[[nodiscard]] std::filesystem::path withName(
			const std::filesystem::path& path,
			std::string_view             prefix,
			std::string_view             suffix
		)
		{
			std::filesystem::path file_name = std::filesystem::path(std::u8string(prefix.begin(), prefix.end()));
			file_name += path.filename();
			file_name += std::filesystem::path(std::u8string(suffix.begin(), suffix.end()));
			return path.parent_path() / file_name;
		}

		void appendUnique(std::vector<std::filesystem::path>& paths, std::filesystem::path path)
		{
			if (std::find(paths.begin(), paths.end(), path) == paths.end())
				paths.push_back(std::move(path));
		}
	} // namespace

	std::string_view toString(EDllError code) noexcept
	{
		switch (code)
		{
		case EDllError::INVALID_ARGUMENT:
			return "INVALID_ARGUMENT";
		case EDllError::FILE_NOT_FOUND:
			return "FILE_NOT_FOUND";
		case EDllError::DEPENDENCY_NOT_FOUND:
			return "DEPENDENCY_NOT_FOUND";
		case EDllError::BAD_FORMAT:
			return "BAD_FORMAT";
		case EDllError::LOAD_FAILED:
			return "LOAD_FAILED";
		case EDllError::NOT_LOADED:
			return "NOT_LOADED";
		case EDllError::SYMBOL_NOT_FOUND:
			return "SYMBOL_NOT_FOUND";
		case EDllError::NOT_SUPPORTED:
			return "NOT_SUPPORTED";
		}
		return "UNKNOWN";
	}

	// ---- Decoration -------------------------------------------------------------------------------------

	std::filesystem::path decorate(const std::filesystem::path& path)
	{
		const std::string_view prefix = startsWithPrefix(path.filename()) ? std::string_view{} : kLibraryPrefix;
		return withName(path, prefix, kLibrarySuffix);
	}

	bool hasLibrarySuffix(const std::filesystem::path& path)
	{
		const std::string name = lowerAscii(detail::toUtf8(path.filename()));
#if defined(_WIN32) || defined(__CYGWIN__)
		return name.ends_with(".dll");
#elif defined(__APPLE__)
		return name.ends_with(".dylib") || name.ends_with(".so");
#else
		if (name.ends_with(".so"))
			return true;
		// libfoo.so.1 / libfoo.so.1.2.3
		const std::size_t marker = name.rfind(".so.");
		if (marker == std::string::npos)
			return false;
		const std::string_view version = std::string_view(name).substr(marker + 4);
		const bool is_version = !version.empty()
			&& std::all_of(version.begin(), version.end(), [](char c) { return c == '.' || (c >= '0' && c <= '9'); });
		return is_version;
#endif
	}

	std::vector<std::filesystem::path> decorationCandidates(const std::filesystem::path& path)
	{
		std::vector<std::filesystem::path> candidates;
		if (hasLibrarySuffix(path) || path.filename().empty())
		{
			candidates.push_back(path);
			return candidates;
		}
#if defined(_WIN32) || defined(__CYGWIN__)
		appendUnique(candidates, withName(path, "", ".dll"));
		appendUnique(candidates, withName(path, "lib", ".dll")); // MinGW naming
#elif defined(__APPLE__)
		const std::string_view prefix = startsWithPrefix(path.filename()) ? std::string_view{} : kLibraryPrefix;
		appendUnique(candidates, withName(path, prefix, ".dylib"));
		appendUnique(candidates, withName(path, "", ".dylib"));
		appendUnique(candidates, withName(path, prefix, ".so")); // CMake MODULE libraries
		appendUnique(candidates, withName(path, "", ".so"));
#else
		const std::string_view prefix = startsWithPrefix(path.filename()) ? std::string_view{} : kLibraryPrefix;
		appendUnique(candidates, withName(path, prefix, ".so"));
		appendUnique(candidates, withName(path, "", ".so"));
#endif
		appendUnique(candidates, path);
		return candidates;
	}

	// ---- SharedLibrary ----------------------------------------------------------------------------------

	SharedLibrary::SharedLibrary(native_handle_type handle, std::filesystem::path location) noexcept
		: handle_(handle), location_(std::move(location))
	{
	}

	SharedLibrary::~SharedLibrary()
	{
		close();
	}

	SharedLibrary::SharedLibrary(SharedLibrary&& other) noexcept
		: handle_(std::exchange(other.handle_, nullptr)), location_(std::move(other.location_))
	{
		other.location_.clear();
	}

	SharedLibrary& SharedLibrary::operator=(SharedLibrary&& other) noexcept
	{
		if (this != &other)
		{
			close();
			handle_ = std::exchange(other.handle_, nullptr);
			location_ = std::move(other.location_);
			other.location_.clear();
		}
		return *this;
	}

	DllResult<SharedLibrary> SharedLibrary::open(const std::filesystem::path& path, const LoadOptions& options)
	{
		if (path.empty())
			return lux::cxx::unexpected(detail::makeError(EDllError::INVALID_ARGUMENT, "cannot load: empty path"));

		const bool system_search = options.flags.containsAny(ELoadFlags::SEARCH_SYSTEM_PATHS) && isBareName(path);
		std::filesystem::path resolved = path;
		if (!system_search)
		{
			std::error_code error;
			resolved = std::filesystem::absolute(path, error);
			if (error)
			{
				return lux::cxx::unexpected(detail::makeError(
					EDllError::INVALID_ARGUMENT,
					"cannot make '" + detail::toUtf8(path) + "' absolute: " + error.message(),
					error
				));
			}
			resolved = resolved.lexically_normal();
		}

		std::vector<std::filesystem::path> candidates;
		if (options.flags.containsAny(ELoadFlags::APPEND_DECORATIONS))
			candidates = decorationCandidates(resolved);
		else
			candidates.push_back(std::move(resolved));

		DllError last_error;
		for (std::size_t i = 0; i < candidates.size(); ++i)
		{
			auto opened = detail::platformOpen(candidates[i], options, system_search);
			if (opened)
				return SharedLibrary(opened->handle, std::move(opened->location));

			last_error = std::move(opened.error());
			const bool is_last = i + 1 == candidates.size();
			if (is_last || system_search)
				continue;
			// A candidate that exists but does not load is the real answer: report it instead of letting a
			// later candidate's "file not found" hide it.
			std::error_code exists_error;
			if (std::filesystem::exists(candidates[i], exists_error))
				break;
		}
		return lux::cxx::unexpected(std::move(last_error));
	}

	DllResult<SharedLibrary> SharedLibrary::openProgram()
	{
		auto opened = detail::platformOpenProgram();
		if (!opened)
			return lux::cxx::unexpected(std::move(opened.error()));
		return SharedLibrary(opened->handle, std::move(opened->location));
	}

	void SharedLibrary::close() noexcept
	{
		if (handle_ != nullptr)
		{
			detail::platformClose(handle_);
			handle_ = nullptr;
		}
		location_.clear();
	}

	SharedLibrary::native_handle_type SharedLibrary::release() noexcept
	{
		location_.clear();
		return std::exchange(handle_, nullptr);
	}

	void* SharedLibrary::symbolAddress(const char* name) const noexcept
	{
		const bool has_name = name != nullptr && name[0] != '\0';
		if (handle_ == nullptr || !has_name)
			return nullptr;
		return detail::platformSymbol(handle_, name);
	}

	void* SharedLibrary::symbolAddress(std::string_view name) const noexcept
	{
		if (handle_ == nullptr || name.empty())
			return nullptr;
		const detail::TerminatedName terminated(name);
		return detail::platformSymbol(handle_, terminated.c_str());
	}

	DllResult<void*> SharedLibrary::findSymbol(std::string_view name) const
	{
		if (handle_ == nullptr)
		{
			return lux::cxx::unexpected(detail::makeError(
				EDllError::NOT_LOADED,
				"cannot look up '" + std::string(name) + "': no library is loaded"
			));
		}
		if (name.empty())
			return lux::cxx::unexpected(detail::makeError(EDllError::INVALID_ARGUMENT, "empty symbol name"));
		const detail::TerminatedName terminated(name);
		return detail::platformFindSymbol(handle_, terminated.c_str(), location_);
	}

	// ---- DllDirectory (platform-independent part) -------------------------------------------------------

	DllDirectory::~DllDirectory()
	{
		remove();
	}

	DllDirectory::DllDirectory(DllDirectory&& other) noexcept
		: cookie_(std::exchange(other.cookie_, nullptr))
	{
	}

	DllDirectory& DllDirectory::operator=(DllDirectory&& other) noexcept
	{
		if (this != &other)
		{
			remove();
			cookie_ = std::exchange(other.cookie_, nullptr);
		}
		return *this;
	}
} // namespace lux::cxx::dll

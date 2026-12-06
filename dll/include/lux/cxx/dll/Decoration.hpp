#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

namespace lux::cxx::dll
{
#if defined(_WIN32) || defined(__CYGWIN__)
	inline constexpr std::string_view kLibraryPrefix = "";
	inline constexpr std::string_view kLibrarySuffix = ".dll";
#elif defined(__APPLE__)
	inline constexpr std::string_view kLibraryPrefix = "lib";
	inline constexpr std::string_view kLibrarySuffix = ".dylib";
#else
	inline constexpr std::string_view kLibraryPrefix = "lib";
	inline constexpr std::string_view kLibrarySuffix = ".so";
#endif

	/// The platform's conventional shared-library file name: `dir/foo` -> `dir/foo.dll`, `dir/libfoo.so`,
	/// `dir/libfoo.dylib`. The prefix is not doubled for names that already start with it.
	[[nodiscard]] std::filesystem::path decorate(const std::filesystem::path& path);

	/// True when the file name already ends in a library suffix of this platform: `.dll` (Windows),
	/// `.so` or `.so.<version>` (Linux and other ELF systems), `.dylib` or `.so` (macOS).
	[[nodiscard]] bool hasLibrarySuffix(const std::filesystem::path& path);

	/// The file names ELoadFlags::APPEND_DECORATIONS tries, in order; the exact path is always last.
	[[nodiscard]] std::vector<std::filesystem::path> decorationCandidates(const std::filesystem::path& path);
} // namespace lux::cxx::dll

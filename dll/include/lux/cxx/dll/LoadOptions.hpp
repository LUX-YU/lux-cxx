#pragma once

#include <cstdint>
#include <type_traits>

#include <lux/cxx/core/EnumFlags.hpp>

namespace lux::cxx::dll
{
	/// Portable load flags. Each flag documents what it does on platforms where its concept does not exist;
	/// platform-only switches go through LoadOptions::native_flags instead of growing this enum.
	enum class ELoadFlags : std::uint32_t
	{
		NONE = 0,

		/// Try the platform's decorated file names before the exact path: `dir/foo` tries `dir/foo.dll`,
		/// `dir/libfoo.dll` (Windows), `dir/libfoo.so`, `dir/foo.so` (Linux), `dir/libfoo.dylib`,
		/// `dir/foo.dylib`, `dir/libfoo.so`, `dir/foo.so` (macOS), then `dir/foo`. A name that already
		/// ends in a library suffix is not decorated. A candidate that exists but fails to load stops the
		/// search with its own error instead of being masked by a later candidate.
		APPEND_DECORATIONS = 1u << 0,

		/// Hand a bare file name (no directory part) to the platform's library search (PATH / system
		/// directories on Windows, LD_LIBRARY_PATH / ld.so.cache on Linux, dyld paths on macOS). Without
		/// it, every relative path is made absolute against the current directory first, so the platform
		/// search is never consulted by accident.
		SEARCH_SYSTEM_PATHS = 1u << 1,

		/// POSIX: RTLD_LAZY instead of the default RTLD_NOW. Windows: no effect (imports are always bound
		/// at load time). The eager default turns a missing symbol into a load error rather than a crash
		/// at first call.
		LAZY_BINDING = 1u << 2,

		/// POSIX: RTLD_GLOBAL instead of the default RTLD_LOCAL, making the library's symbols available
		/// to libraries loaded later. Windows: no effect (there is no global symbol namespace).
		GLOBAL_SYMBOLS = 1u << 3,

		/// Keep the image mapped until the process exits, even after every handle is closed.
		/// POSIX: RTLD_NODELETE. Windows: GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN).
		/// Use it for libraries that register process-wide state or whose objects may outlive the handle.
		PIN = 1u << 4,

		/// Do not load: succeed only when the library is already loaded, adding a reference to it.
		/// POSIX: RTLD_NOLOAD. Windows: GetModuleHandleExW. Fails with EDllError::NOT_LOADED otherwise.
		NO_LOAD = 1u << 5,
	};
} // namespace lux::cxx::dll

template <>
struct lux::cxx::enable_enum_flags<lux::cxx::dll::ELoadFlags> : std::true_type
{
};

namespace lux::cxx::dll
{
	/// Where the loader looks for the libraries that the requested library itself depends on.
	/// POSIX resolves dependencies through RUNPATH / LD_LIBRARY_PATH / dyld paths in every mode (none of
	/// them consults the current directory), so the choice only changes behaviour on Windows.
	enum class EDependencySearch : std::uint8_t
	{
		/// Windows: LOAD_WITH_ALTERED_SEARCH_PATH for absolute paths, i.e. the standard search order
		/// starting in the library's own directory instead of the application's (PATH is searched).
		LIBRARY_DIRECTORY_FIRST,

		/// Windows: LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS: the library's
		/// directory, the application directory, System32 and directories added with DllDirectory.
		/// PATH and the current directory are not searched. Recommended for plugins.
		RESTRICTED,

		/// Windows: no search flags, i.e. LoadLibraryExW's process-wide default order.
		SYSTEM_DEFAULT,
	};

	struct LoadOptions
	{
		EnumFlags<ELoadFlags> flags{};
		EDependencySearch     dependency_search = EDependencySearch::LIBRARY_DIRECTORY_FIRST;
		std::uint32_t         native_flags = 0; ///< OR-ed into the dlopen mode / LoadLibraryExW flags unchanged.
	};
} // namespace lux::cxx::dll

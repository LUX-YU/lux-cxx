#pragma once

#include <filesystem>
#include <string_view>

#include <lux/cxx/dll/DllError.hpp>
#include <lux/cxx/dll/LoadOptions.hpp>
#include <lux/cxx/dll/detail/SymbolCast.hpp>

namespace lux::cxx::dll
{
	/// One reference to a loaded shared library (dlopen / LoadLibraryExW handle).
	///
	/// - Move-only. Each object owns exactly one OS reference, released by close() or the destructor;
	///   opening the same file twice yields two references to the same image. Share ownership with
	///   std::shared_ptr<const SharedLibrary> (see Import.hpp) instead of re-opening by path.
	/// - Symbol lookups are const, allocation-free for `const char*` names and safe to call from
	///   several threads at once. Cache the returned pointers on hot paths: a lookup is a hash probe
	///   in the loader, a call through the cached pointer is a plain indirect call.
	/// - location() is resolved once at open time and stored, so it is free to query.
	class SharedLibrary final
	{
	public:
		using native_handle_type = void*;

		SharedLibrary() noexcept = default;
		~SharedLibrary();

		SharedLibrary(const SharedLibrary&) = delete;
		SharedLibrary& operator=(const SharedLibrary&) = delete;

		SharedLibrary(SharedLibrary&& other) noexcept;
		/// Releases this object's current reference immediately, then takes over `other`'s.
		SharedLibrary& operator=(SharedLibrary&& other) noexcept;

		/// Loads `path`. Relative paths are made absolute against the current directory unless
		/// ELoadFlags::SEARCH_SYSTEM_PATHS is set and the path is a bare file name. The path is taken
		/// literally: no extension is added unless ELoadFlags::APPEND_DECORATIONS is set (on Windows a
		/// trailing '.' is passed for extension-less names so the loader does not append ".dll").
		[[nodiscard]] static DllResult<SharedLibrary> open(
			const std::filesystem::path& path,
			const LoadOptions&           options = {}
		);

		/// A reference to the running executable, for looking up symbols it exports
		/// (Linux needs -rdynamic / ENABLE_EXPORTS for those to be visible).
		[[nodiscard]] static DllResult<SharedLibrary> openProgram();

		/// Releases the reference (the image stays mapped while other references exist or if pinned).
		void close() noexcept;

		/// Gives up ownership without releasing the reference; the caller now owns the native handle.
		[[nodiscard]] native_handle_type release() noexcept;

		[[nodiscard]] bool isLoaded() const noexcept
		{
			return handle_ != nullptr;
		}

		explicit operator bool() const noexcept
		{
			return handle_ != nullptr;
		}

		[[nodiscard]] native_handle_type nativeHandle() const noexcept
		{
			return handle_;
		}

		/// Absolute path of the loaded file; empty for a default-constructed or closed object.
		[[nodiscard]] const std::filesystem::path& location() const noexcept
		{
			return location_;
		}

		/// Address of an exported symbol, nullptr when absent. `name` must be NUL-terminated.
		[[nodiscard]] void* symbolAddress(const char* name) const noexcept;

		/// As above; copies `name` into a stack buffer (heap only past 255 characters) to terminate it.
		[[nodiscard]] void* symbolAddress(std::string_view name) const noexcept;

		/// Diagnostic lookup: distinguishes "not found" (with the loader's message) from an exported
		/// symbol whose value is genuinely null (returned as a successful nullptr).
		[[nodiscard]] DllResult<void*> findSymbol(std::string_view name) const;

		[[nodiscard]] bool has(std::string_view name) const noexcept
		{
			return symbolAddress(name) != nullptr;
		}

		/// Typed lookup for functions (`get<int(int)>`) and objects (`get<int>`); nullptr when absent.
		/// The type is not checked: it must match the definition in the library.
		template <typename T>
		[[nodiscard]] T* get(const char* name) const noexcept
		{
			return detail::symbolCast<T>(symbolAddress(name));
		}

		template <typename T>
		[[nodiscard]] T* get(std::string_view name) const noexcept
		{
			return detail::symbolCast<T>(symbolAddress(name));
		}

		/// Looks up an alias exported with LUX_CXX_DLL_ALIAS (a `const void*` holding the address of a
		/// C++ function or object) and returns the aliased entity; nullptr when absent.
		template <typename T>
		[[nodiscard]] T* getAlias(std::string_view name) const noexcept
		{
			const auto* slot = static_cast<const void* const*>(symbolAddress(name));
			if (slot == nullptr)
				return nullptr;
			return detail::symbolCast<T>(const_cast<void*>(*slot));
		}

	private:
		SharedLibrary(native_handle_type handle, std::filesystem::path location) noexcept;

		native_handle_type    handle_ = nullptr;
		std::filesystem::path location_;
	};
} // namespace lux::cxx::dll

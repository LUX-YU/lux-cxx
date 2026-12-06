#pragma once

#include <filesystem>

#include <lux/cxx/dll/DllError.hpp>

namespace lux::cxx::dll
{
	/// Adds a directory to the process-wide dependency search used by EDependencySearch::RESTRICTED
	/// (Windows AddDllDirectory), and removes it again when destroyed. Move-only.
	///
	/// On POSIX there is no run-time equivalent (dependencies resolve through RUNPATH / LD_LIBRARY_PATH);
	/// add() succeeds and the object does nothing. `kEffective` tells which case applies.
	class DllDirectory final
	{
	public:
#if defined(_WIN32)
		static constexpr bool kEffective = true;
#else
		static constexpr bool kEffective = false;
#endif

		DllDirectory() noexcept = default;
		~DllDirectory();

		DllDirectory(const DllDirectory&) = delete;
		DllDirectory& operator=(const DllDirectory&) = delete;
		DllDirectory(DllDirectory&& other) noexcept;
		DllDirectory& operator=(DllDirectory&& other) noexcept;

		/// `directory` must be absolute.
		[[nodiscard]] static DllResult<DllDirectory> add(const std::filesystem::path& directory);

		void remove() noexcept;

	private:
		explicit DllDirectory(void* cookie) noexcept
			: cookie_(cookie)
		{
		}

		void* cookie_ = nullptr;
	};
} // namespace lux::cxx::dll

#include <lux/cxx/dll/Dll.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace fs = std::filesystem;
namespace dll = lux::cxx::dll;

using dll::EDependencySearch;
using dll::EDllError;
using dll::ELoadFlags;
using dll::LoadOptions;
using dll::SharedLibrary;

extern "C" LUX_CXX_DLL_EXPORT int lux_dll_test_host_value()
{
	return 99;
}

namespace
{
	int g_failures = 0;

#define CHECK(condition)                                                                                       \
	do                                                                                                         \
	{                                                                                                          \
		if (!(condition))                                                                                      \
		{                                                                                                      \
			std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition);                 \
			++g_failures;                                                                                      \
		}                                                                                                      \
	} while (false)

	template <typename T>
	void expectError(const dll::DllResult<T>& result, EDllError expected, int line)
	{
		if (result)
		{
			std::fprintf(stderr, "line %d: expected %s, got success\n", line, dll::toString(expected).data());
			++g_failures;
			return;
		}
		const bool matches = result.error().code == expected;
		std::fprintf(
			matches ? stdout : stderr,
			"line %d: %s %s: %s\n",
			line,
			matches ? "ok" : "MISMATCH, got",
			dll::toString(result.error().code).data(),
			result.error().message.c_str()
		);
		if (!matches)
			++g_failures;
	}

#define EXPECT_ERROR(result, code) expectError(result, code, __LINE__)

	template <typename T>
	bool reportFailure(const dll::DllResult<T>& result, int line)
	{
		if (result)
			return false;
		std::fprintf(stderr, "line %d: unexpected %s: %s\n", line, dll::toString(result.error().code).data(),
			result.error().message.c_str());
		++g_failures;
		return true;
	}

#define REQUIRE_OK(result)                                                                                     \
	if (reportFailure(result, __LINE__))                                                                       \
	return

	[[nodiscard]] bool sameFile(const fs::path& left, const fs::path& right)
	{
		std::error_code error;
		return fs::equivalent(left, right, error);
	}

	[[nodiscard]] fs::path withSuffix(const fs::path& directory, std::string_view stem)
	{
		fs::path name(stem);
		name += std::string(dll::kLibrarySuffix);
		return directory / name;
	}

	struct Config
	{
		int         version;
		const char* name;
	};

	void testDecoration()
	{
		CHECK(dll::hasLibrarySuffix(withSuffix("dir", "plugin")));
		CHECK(!dll::hasLibrarySuffix("dir/plugin"));
		CHECK(!dll::hasLibrarySuffix("dir/plugin.txt"));
#if defined(_WIN32)
		CHECK(dll::decorate("dir/foo") == fs::path("dir/foo.dll"));
		CHECK(dll::hasLibrarySuffix("dir/FOO.DLL"));
#elif defined(__APPLE__)
		CHECK(dll::decorate("dir/foo") == fs::path("dir/libfoo.dylib"));
		CHECK(dll::hasLibrarySuffix("dir/foo.so"));
#else
		CHECK(dll::decorate("dir/foo") == fs::path("dir/libfoo.so"));
		CHECK(dll::decorate("dir/libfoo") == fs::path("dir/libfoo.so"));
		CHECK(dll::hasLibrarySuffix("dir/libfoo.so.1.2"));
		CHECK(!dll::hasLibrarySuffix("dir/libfoo.so.x"));
#endif
		const auto candidates = dll::decorationCandidates("dir/foo");
		CHECK(candidates.size() >= 2);
		CHECK(!candidates.empty() && candidates.front() == dll::decorate("dir/foo"));
		CHECK(!candidates.empty() && candidates.back() == fs::path("dir/foo"));
		CHECK(dll::decorationCandidates(withSuffix("dir", "foo")).size() == 1);
	}

	void testOpenAndSymbols(const fs::path& module_path)
	{
		auto opened = SharedLibrary::open(module_path);
		REQUIRE_OK(opened);
		SharedLibrary& library = *opened;
		CHECK(library.isLoaded());
		CHECK(sameFile(library.location(), module_path));
		CHECK(library.location().is_absolute());

		auto* add = library.get<int(int, int)>("lux_dll_test_add");
		CHECK(add != nullptr && add(2, 3) == 5);
		auto* counter = library.get<int>(std::string_view("lux_dll_test_counter"));
		CHECK(counter != nullptr && *counter == 42);
		CHECK(library.has("lux_dll_test_add"));
		CHECK(!library.has("lux_dll_test_missing"));

		const auto missing = library.findSymbol("lux_dll_test_missing");
		EXPECT_ERROR(missing, EDllError::SYMBOL_NOT_FOUND);
		CHECK(!missing && missing.error().message.find("lux_dll_test_missing") != std::string::npos);
		EXPECT_ERROR(library.findSymbol(""), EDllError::INVALID_ARGUMENT);

		auto* multiply = library.getAlias<int(int, int) noexcept>("lux_dll_test_multiply");
		CHECK(multiply != nullptr && multiply(6, 7) == 42);
		const auto* config = library.getAlias<const Config>("lux_dll_test_config");
		CHECK(config != nullptr && config->version == 3 && std::string_view(config->name) == "module");
		CHECK(library.getAlias<int()>("lux_dll_test_missing_alias") == nullptr);

		// thisModuleLocation() evaluated inside the module names the module, not the host.
		auto* where = library.get<const char*()>("lux_dll_test_module_location");
		CHECK(where != nullptr && sameFile(fs::path(reinterpret_cast<const char8_t*>(where())), module_path));
		if (add != nullptr)
		{
			const auto location = dll::symbolLocation(*add);
			CHECK(location && sameFile(*location, module_path));
		}

		// string_view names: empty, and longer than the stack buffer.
		const std::string long_name(400, 'x');
		CHECK(library.symbolAddress(long_name) == nullptr);
		CHECK(library.symbolAddress(std::string_view{}) == nullptr);
		CHECK(library.symbolAddress(static_cast<const char*>(nullptr)) == nullptr);

		// A second open is another reference to the same image.
		auto second = SharedLibrary::open(module_path);
		REQUIRE_OK(second);
		CHECK(second->nativeHandle() == library.nativeHandle());
		if (counter != nullptr)
		{
			*counter = 43;
			const auto* other = second->get<int>("lux_dll_test_counter");
			CHECK(other != nullptr && *other == 43);
			*counter = 42;
		}

		SharedLibrary moved = std::move(*second);
		CHECK(!second->isLoaded() && second->location().empty());
		CHECK(moved.isLoaded() && sameFile(moved.location(), module_path));
		moved = SharedLibrary{};
		CHECK(!moved && moved.location().empty());
		CHECK(moved.symbolAddress("lux_dll_test_add") == nullptr);
		EXPECT_ERROR(moved.findSymbol("lux_dll_test_add"), EDllError::NOT_LOADED);
	}

	void testImport(const fs::path& module_path)
	{
		static_assert(noexcept(std::declval<const dll::ImportedFunction<int(int) noexcept>&>()(1)));
		static_assert(!noexcept(std::declval<const dll::ImportedFunction<int(int)>&>()(1)));
		static_assert(std::is_same_v<dll::Imported<int>, std::shared_ptr<int>>);

		auto opened = SharedLibrary::open(module_path);
		REQUIRE_OK(opened);
		std::shared_ptr<const SharedLibrary> shared = std::make_shared<SharedLibrary>(std::move(*opened));

		auto add = dll::importSymbol<int(int, int)>(shared, "lux_dll_test_add");
		REQUIRE_OK(add);
		CHECK((*add)(4, 5) == 9);
		auto counter = dll::importSymbol<int>(shared, "lux_dll_test_counter");
		REQUIRE_OK(counter);
		CHECK(**counter == 42);
		auto multiply = dll::importAlias<int(int, int) noexcept>(shared, "lux_dll_test_multiply");
		REQUIRE_OK(multiply);
		CHECK((*multiply)(3, 4) == 12);
		auto config = dll::importAlias<const Config>(shared, "lux_dll_test_config");
		REQUIRE_OK(config);
		CHECK((*config)->version == 3);

		EXPECT_ERROR(dll::importSymbol<int()>(shared, "lux_dll_test_missing"), EDllError::SYMBOL_NOT_FOUND);
		EXPECT_ERROR(dll::importSymbol<int()>(std::shared_ptr<const SharedLibrary>{}, "x"), EDllError::NOT_LOADED);

		// The imports keep the library loaded after the last direct owner is gone.
		shared.reset();
		CHECK((*add)(1, 1) == 2);
		CHECK(**counter == 42);
		CHECK(add->library() != nullptr && add->library().use_count() >= 4);
		auto still_loaded = SharedLibrary::open(module_path, {.flags = ELoadFlags::NO_LOAD});
		CHECK(still_loaded.has_value());

		auto reopened = SharedLibrary::open(module_path);
		REQUIRE_OK(reopened);
		auto owning = dll::importSymbol<int(int, int)>(std::move(*reopened), "lux_dll_test_add");
		CHECK(owning && (*owning)(10, 1) == 11);
	}

	void testDecoratedOpen(const fs::path& module_path)
	{
		const fs::path stem = module_path.parent_path() / module_path.stem();
		EXPECT_ERROR(SharedLibrary::open(stem), EDllError::FILE_NOT_FOUND);
		auto decorated = SharedLibrary::open(stem, {.flags = ELoadFlags::APPEND_DECORATIONS});
		REQUIRE_OK(decorated);
		CHECK(sameFile(decorated->location(), module_path));
	}

	void testErrors(const fs::path& scratch_directory)
	{
		EXPECT_ERROR(SharedLibrary::open(fs::path{}), EDllError::INVALID_ARGUMENT);
		EXPECT_ERROR(SharedLibrary::open(withSuffix(scratch_directory, "does_not_exist")), EDllError::FILE_NOT_FOUND);
		// Relative paths resolve against the current directory, never through the platform search.
		EXPECT_ERROR(SharedLibrary::open(withSuffix("", "lux_dll_relative_missing")), EDllError::FILE_NOT_FOUND);

		const fs::path not_a_library = withSuffix(scratch_directory, "lux_dll_not_a_library");
		{
			std::ofstream file(not_a_library, std::ios::binary);
			file << std::string(256, 'x');
		}
		EXPECT_ERROR(SharedLibrary::open(not_a_library), EDllError::BAD_FORMAT);
		std::error_code error;
		fs::remove(not_a_library, error);
	}

	void testSystemSearch()
	{
#if defined(_WIN32)
		const char* system_library = "kernel32.dll";
#elif defined(__APPLE__)
		const char* system_library = "libSystem.B.dylib";
#else
		const char* system_library = "libc.so.6";
#endif
		auto found = SharedLibrary::open(system_library, {.flags = ELoadFlags::SEARCH_SYSTEM_PATHS});
		REQUIRE_OK(found);
		CHECK(found->location().is_absolute());
		std::printf("system library %s -> %s\n", system_library, found->location().string().c_str());
		// Without the flag a bare name is a path relative to the current directory.
		EXPECT_ERROR(SharedLibrary::open(system_library), EDllError::FILE_NOT_FOUND);
	}

	void testDependencies(const fs::path& dependent_path, const fs::path& dependency_path)
	{
		EXPECT_ERROR(SharedLibrary::open(dependency_path, {.flags = ELoadFlags::NO_LOAD}), EDllError::NOT_LOADED);
		EXPECT_ERROR(dll::DllDirectory::add("relative/directory"), EDllError::INVALID_ARGUMENT);

		const LoadOptions restricted{.dependency_search = EDependencySearch::RESTRICTED};
#if defined(_WIN32)
		static_assert(dll::DllDirectory::kEffective);
		// The dependency lives in a directory the restricted search does not cover.
		EXPECT_ERROR(SharedLibrary::open(dependent_path, restricted), EDllError::DEPENDENCY_NOT_FOUND);
		EXPECT_ERROR(SharedLibrary::open(dependent_path), EDllError::DEPENDENCY_NOT_FOUND);
#else
		static_assert(!dll::DllDirectory::kEffective);
#endif
		auto directory = dll::DllDirectory::add(dependency_path.parent_path());
		REQUIRE_OK(directory);
		auto plugin = SharedLibrary::open(dependent_path, restricted); // POSIX: found through the build RPATH
		REQUIRE_OK(plugin);
		auto* value = plugin->get<int()>("lux_dll_test_dependent_value");
		CHECK(value != nullptr && value() == 42);
		CHECK(SharedLibrary::open(dependency_path, {.flags = ELoadFlags::NO_LOAD}).has_value());

		// PIN keeps the image mapped after every handle is closed.
		{
			auto pinned = SharedLibrary::open(dependent_path, {.flags = ELoadFlags::PIN});
			CHECK(pinned.has_value());
		}
		plugin->close();
		directory->remove();
		auto after = SharedLibrary::open(dependent_path, {.flags = ELoadFlags::NO_LOAD});
		CHECK(after.has_value());
	}

	void testProgram()
	{
		const auto program = dll::programLocation();
		REQUIRE_OK(program);
		CHECK(program->is_absolute() && fs::exists(*program));

		auto self = SharedLibrary::openProgram();
		REQUIRE_OK(self);
		CHECK(sameFile(self->location(), *program));
		auto* host = self->get<int()>("lux_dll_test_host_value");
		CHECK(host != nullptr && host() == 99);

		const auto host_location = dll::symbolLocation(lux_dll_test_host_value);
		CHECK(host_location && sameFile(*host_location, *program));
		static int static_object = 0;
		const auto object_location = dll::symbolLocation(static_object);
		CHECK(object_location && sameFile(*object_location, *program));
		const auto this_module = dll::thisModuleLocation();
		CHECK(this_module && sameFile(*this_module, *program));

		int stack_object = 0;
		EXPECT_ERROR(dll::addressLocation(&stack_object), EDllError::INVALID_ARGUMENT);
		EXPECT_ERROR(dll::addressLocation(nullptr), EDllError::INVALID_ARGUMENT);
	}
} // namespace

int main(int argc, char** argv)
{
	if (argc != 4)
	{
		std::fprintf(stderr, "usage: dll_test <module> <dependent> <dependency>\n");
		return 2;
	}
	const fs::path module_path = fs::absolute(argv[1]);
	const fs::path dependent_path = fs::absolute(argv[2]);
	const fs::path dependency_path = fs::absolute(argv[3]);

	testDecoration();
	testOpenAndSymbols(module_path);
	testImport(module_path);
#if defined(_WIN32)
	// Every reference from the two tests above is gone, so Windows has unloaded the module.
	EXPECT_ERROR(SharedLibrary::open(module_path, {.flags = ELoadFlags::NO_LOAD}), EDllError::NOT_LOADED);
#endif
	testDecoratedOpen(module_path);
	testErrors(module_path.parent_path());
	testSystemSearch();
	testDependencies(dependent_path, dependency_path);
	testProgram();

	if (g_failures != 0)
	{
		std::fprintf(stderr, "dll_test: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("dll_test: all checks passed\n");
	return 0;
}

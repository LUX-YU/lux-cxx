# dll

Run-time loading of shared libraries for Windows, Linux and macOS (other ELF systems best-effort):
open a library, look up symbols, import functions and objects with the library's lifetime attached,
locate the executable or the module that contains a given address, and export plugin entry points.

The component is neutral: it knows nothing about plugins, manifests or versioning. Those policies
belong to the code that uses it (for example a plugin registry in lux-dataset or lux-engine).

```cpp
#include <lux/cxx/dll/Dll.hpp>
namespace dll = lux::cxx::dll;

auto opened = dll::SharedLibrary::open(
	plugin_path,
	{.flags = dll::ELoadFlags::PIN, .dependency_search = dll::EDependencySearch::RESTRICTED}
);
if (!opened)
	report(opened.error().code, opened.error().message);   // e.g. DEPENDENCY_NOT_FOUND + the loader's text

using Entry = const PluginInfo*() noexcept;
auto* entry = opened->get<Entry>("my_plugin_entry_v1");    // raw lookup, no ownership

std::shared_ptr<const dll::SharedLibrary> library = std::make_shared<dll::SharedLibrary>(std::move(*opened));
auto create = dll::importSymbol<Widget*(int)>(library, "create_widget");
// `*create` keeps the library loaded while it (or any copy) exists; calling it is a direct call.
```

## Headers

| Header | Contents |
|---|---|
| `SharedLibrary.hpp` | `SharedLibrary`: move-only owner of one OS reference; `open`, `openProgram`, `get<T>`, `getAlias<T>`, `findSymbol`, `location` |
| `LoadOptions.hpp` | `ELoadFlags` (`APPEND_DECORATIONS`, `SEARCH_SYSTEM_PATHS`, `LAZY_BINDING`, `GLOBAL_SYMBOLS`, `PIN`, `NO_LOAD`), `EDependencySearch`, `LoadOptions::native_flags` |
| `Import.hpp` | `importSymbol<T>` / `importAlias<T>` → `ImportedFunction<Sig>` or `std::shared_ptr<T>` sharing the library's ownership |
| `RuntimeSymbolInfo.hpp` | `programLocation()`, `addressLocation(ptr)`, `symbolLocation(symbol)`, `thisModuleLocation()` |
| `Export.hpp` | `LUX_CXX_DLL_EXPORT` / `LUX_CXX_DLL_IMPORT`, `LUX_CXX_DLL_ALIAS(symbol, name)` |
| `DllDirectory.hpp` | RAII `AddDllDirectory` for `EDependencySearch::RESTRICTED` (no-op on POSIX) |
| `Decoration.hpp` | `decorate`, `hasLibrarySuffix`, `decorationCandidates`, `kLibraryPrefix` / `kLibrarySuffix` |
| `DllError.hpp` | `EDllError`, `DllError {code, native, message}`, `DllResult<T>` (`lux::cxx::expected`) |

## Semantics

- **Paths are exact.** Relative paths are made absolute against the current directory; the platform
  search (PATH, `LD_LIBRARY_PATH`, dyld paths) is only used for bare names with `SEARCH_SYSTEM_PATHS`.
  No extension is appended unless `APPEND_DECORATIONS` is set; on Windows a trailing `.` is passed
  for extension-less names so `LoadLibraryExW` does not add `.dll`, and `/` is converted to `\`.
- **Eager and local by default** on POSIX (`RTLD_NOW | RTLD_LOCAL`): a missing symbol fails the load
  instead of crashing at the first call, and libraries do not leak symbols into each other.
- **Dependency search** is explicit. `LIBRARY_DIRECTORY_FIRST` (default) makes Windows look in the
  library's own directory before the application's. `RESTRICTED` is the recommended mode for plugins:
  the library directory, the application directory, System32 and `DllDirectory` entries only.
- **Errors are categorized and readable.** `FILE_NOT_FOUND` vs `DEPENDENCY_NOT_FOUND` vs `BAD_FORMAT`
  vs `LOAD_FAILED`, with the system message, the path and (on Windows) the dependency-search mode.
  The loader's modal error dialogs are suppressed for the loading thread.
- **Unloading** happens when the last reference is closed. `PIN` keeps an image mapped until the
  process exits, which is what plugins that register process-wide state usually want.

## Performance

- `SharedLibrary` is a handle plus the resolved path; lookups never allocate for `const char*` names
  and use a 256-byte stack buffer for `std::string_view` names. Lookups are lock-free and const.
- `location()` is resolved once at open time; querying it is free.
- `ImportedFunction` stores the function pointer next to the `shared_ptr`, so a call is one indirect
  call: no `std::function`, no type erasure, no dereference of the owner.
- Errors (strings) are only built on the failure path.

## Relation to Boost.DLL

The design follows Boost.DLL's `shared_library`, `import_symbol`, `runtime_symbol_info` and `alias`.
No code was copied. Differences:

| Topic | Boost.DLL | lux::cxx::dll |
|---|---|---|
| Dependencies | Boost.Filesystem/System/Winapi/Config/Core... | none beyond lux-cxx core |
| Errors | `error_code` or exceptions; POSIX errors become a generic code | `expected` with category, native code and full message |
| Copying a library | copy re-opens it by path (expensive) | move-only; share with `std::shared_ptr` |
| Windows dependency search | raw flags only | `EDependencySearch` + `DllDirectory` |
| Windows paths | `/` passed unchanged | converted to `\` (required by `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`) |
| Decorations | suffix appended unconditionally (`foo.so` → `libfoo.so.so`) | names already ending in a library suffix are left alone |
| Location of a handle | recomputed on every call; macOS probes with `dlopen(RTLD_LAZY)` | stored at open; macOS probes with `RTLD_NOLOAD` |
| Null-valued symbols | treated as "not found" | distinguished via `dlerror()` in `findSymbol` |
| PIN / NO_LOAD | not available | `ELoadFlags::PIN` / `ELoadFlags::NO_LOAD` |
| Section enumeration (`library_info`) | parses PE / ELF / Mach-O | not provided |
| Mangled-name import (`smart_library`) | experimental | not provided |

`thisModuleLocation()` keeps Boost's technique: an internal-linkage function whose own address is
looked up, so it always reports the image that contains the calling translation unit.

## Platform notes

- Linux: symbols of the executable are only visible to `openProgram()` lookups when it is linked with
  `-rdynamic` (CMake `ENABLE_EXPORTS`). `dlerror()` is per-thread on glibc, musl and macOS.
- Windows: `LAZY_BINDING` and `GLOBAL_SYMBOLS` have no effect; `DllDirectory` changes the process-wide
  search list for `RESTRICTED` loads.
- The POSIX implementation has been reviewed but, as of this writing, only the Windows build is
  exercised locally; CI on Linux is the first real run.

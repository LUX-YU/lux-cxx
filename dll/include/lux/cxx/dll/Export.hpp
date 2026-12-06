#pragma once

#include <cstdint>

/// Symbol visibility attributes for code that is compiled into a shared library and looked up at run
/// time. They do not depend on any build-system macro, so a plugin can export its entry points without
/// a generated visibility header.
#if defined(_WIN32) || defined(__CYGWIN__)
#define LUX_CXX_DLL_EXPORT __declspec(dllexport)
#define LUX_CXX_DLL_IMPORT __declspec(dllimport)
#elif defined(__GNUC__) || defined(__clang__)
#define LUX_CXX_DLL_EXPORT __attribute__((visibility("default")))
#define LUX_CXX_DLL_IMPORT __attribute__((visibility("default")))
#else
#define LUX_CXX_DLL_EXPORT
#define LUX_CXX_DLL_IMPORT
#endif

/// Exports `symbol` (a non-overloaded function or an object with static storage, including C++ entities in
/// namespaces; not a non-static member) under the unmangled C name `alias_name`. The alias is an
/// exported `const void*` holding the symbol's address; read it with SharedLibrary::getAlias<T>() or
/// importAlias<T>(). This gives C++ entities stable, compiler-independent lookup names without changing
/// their own linkage.
///
/// Use it at namespace scope in exactly one translation unit of the library. The address goes through
/// std::intptr_t because casting a function pointer straight to an object pointer is only conditionally
/// supported.
#define LUX_CXX_DLL_ALIAS(symbol, alias_name)                                                                  \
	extern "C" LUX_CXX_DLL_EXPORT const void* alias_name;                                                      \
	extern "C" LUX_CXX_DLL_EXPORT const void* alias_name =                                                     \
		reinterpret_cast<const void*>(reinterpret_cast<std::intptr_t>(&symbol));

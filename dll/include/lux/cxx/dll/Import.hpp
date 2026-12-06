#pragma once

#include <concepts>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <lux/cxx/dll/SharedLibrary.hpp>

namespace lux::cxx::dll
{
	namespace detail
	{
		/// Shared implementation of both ImportedFunction specializations (MSVC cannot deduce
		/// `noexcept(N)` in a partial specialization, so plain and noexcept signatures are spelled out).
		template <bool NoExcept, typename R, typename... Args>
		class ImportedFunctionBase
		{
		public:
			using signature_type = std::conditional_t<NoExcept, R(Args...) noexcept, R(Args...)>;
			using pointer = signature_type*;

			ImportedFunctionBase() noexcept = default;

			ImportedFunctionBase(std::shared_ptr<const SharedLibrary> library, pointer function) noexcept
				: function_(function), library_(std::move(library))
			{
			}

			template <typename... CallArgs>
				requires std::is_invocable_r_v<R, pointer, CallArgs&&...>
			R operator()(CallArgs&&... args) const noexcept(NoExcept)
			{
				return function_(std::forward<CallArgs>(args)...);
			}

			[[nodiscard]] pointer get() const noexcept
			{
				return function_;
			}

			[[nodiscard]] const std::shared_ptr<const SharedLibrary>& library() const noexcept
			{
				return library_;
			}

			explicit operator bool() const noexcept
			{
				return function_ != nullptr;
			}

		private:
			pointer                              function_ = nullptr;
			std::shared_ptr<const SharedLibrary> library_;
		};
	} // namespace detail

	template <typename Signature>
	class ImportedFunction;

	/// A function imported from a shared library that keeps the library loaded while any copy exists.
	/// The call is a direct call through the stored pointer: no type erasure, no shared_ptr dereference.
	template <typename R, typename... Args>
	class ImportedFunction<R(Args...)> : public detail::ImportedFunctionBase<false, R, Args...>
	{
	public:
		using detail::ImportedFunctionBase<false, R, Args...>::ImportedFunctionBase;
	};

	template <typename R, typename... Args>
	class ImportedFunction<R(Args...) noexcept> : public detail::ImportedFunctionBase<true, R, Args...>
	{
	public:
		using detail::ImportedFunctionBase<true, R, Args...>::ImportedFunctionBase;
	};

	/// `ImportedFunction<T>` for function types, `std::shared_ptr<T>` (aliasing the library's control
	/// block) for object types. Either way the library outlives the imported entity.
	template <typename T>
	using Imported = std::conditional_t<std::is_function_v<T>, ImportedFunction<T>, std::shared_ptr<T>>;

	namespace detail
	{
		template <typename T>
		[[nodiscard]] Imported<T> makeImported(std::shared_ptr<const SharedLibrary> library, void* address)
		{
			if constexpr (std::is_function_v<T>)
				return ImportedFunction<T>(std::move(library), symbolCast<T>(address));
			else
				return std::shared_ptr<T>(std::move(library), symbolCast<T>(address));
		}

		[[nodiscard]] inline DllError notLoadedError(std::string_view name)
		{
			return DllError{EDllError::NOT_LOADED, {}, "cannot import '" + std::string(name) + "': no library"};
		}
	} // namespace detail

	/// Imports symbol `name` of type `T`. The result shares ownership of `library`.
	template <typename T>
	[[nodiscard]] DllResult<Imported<T>> importSymbol(
		std::shared_ptr<const SharedLibrary> library,
		std::string_view                     name
	)
	{
		if (library == nullptr)
			return lux::cxx::unexpected(detail::notLoadedError(name));
		auto address = library->findSymbol(name);
		if (!address)
			return lux::cxx::unexpected(std::move(address.error()));
		return detail::makeImported<T>(std::move(library), *address);
	}

	/// Imports the entity behind an alias exported with LUX_CXX_DLL_ALIAS.
	template <typename T>
	[[nodiscard]] DllResult<Imported<T>> importAlias(
		std::shared_ptr<const SharedLibrary> library,
		std::string_view                     name
	)
	{
		if (library == nullptr)
			return lux::cxx::unexpected(detail::notLoadedError(name));
		auto slot = library->findSymbol(name);
		if (!slot)
			return lux::cxx::unexpected(std::move(slot.error()));
		const void* target = *slot != nullptr ? *static_cast<const void* const*>(*slot) : nullptr;
		return detail::makeImported<T>(std::move(library), const_cast<void*>(target));
	}

	/// Convenience overloads that take ownership of an opened library.
	template <typename T>
	[[nodiscard]] DllResult<Imported<T>> importSymbol(SharedLibrary&& library, std::string_view name)
	{
		std::shared_ptr<const SharedLibrary> shared = std::make_shared<SharedLibrary>(std::move(library));
		return importSymbol<T>(std::move(shared), name);
	}

	template <typename T>
	[[nodiscard]] DllResult<Imported<T>> importAlias(SharedLibrary&& library, std::string_view name)
	{
		std::shared_ptr<const SharedLibrary> shared = std::make_shared<SharedLibrary>(std::move(library));
		return importAlias<T>(std::move(shared), name);
	}
} // namespace lux::cxx::dll

// Pure logic: no GD / Geode / cocos headers allowed in src/core.
// C++23 shim: uses std::expected when the standard library has it, otherwise a
// small C++20 fallback with the same surface that the mod actually uses.
#pragma once
#include <version>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <cstdint>

#if defined(__cpp_lib_expected) && __cpp_lib_expected >= 202211L
	#include <expected>
	#define LTL_HAS_STD_EXPECTED 1
#else
	#define LTL_HAS_STD_EXPECTED 0
#endif

namespace ltl {

#if LTL_HAS_STD_EXPECTED
	template <class T, class E> using Expected = std::expected<T, E>;
	template <class E> using Unexpected = std::unexpected<E>;
	template <class E> constexpr Unexpected<std::decay_t<E>> unexpected(E&& e) {
		return Unexpected<std::decay_t<E>>(std::forward<E>(e));
	}
#else
	template <class E> struct Unexpected { E error_; };
	template <class E> constexpr Unexpected<std::decay_t<E>> unexpected(E&& e) {
		return Unexpected<std::decay_t<E>>{std::forward<E>(e)};
	}
	// Fallback with the subset of std::expected that the mod uses: value()/error()/has_value()/
	// operator bool/operator*/operator->/value_or. (Phase 1 added operator-> and Expected<void, E>.)
	template <class T, class E> class Expected {
		std::variant<T, Unexpected<E>> v_;
	public:
		Expected(T t) : v_(std::in_place_index<0>, std::move(t)) {}
		Expected(Unexpected<E> u) : v_(std::in_place_index<1>, std::move(u)) {}
		bool has_value() const { return v_.index() == 0; }
		explicit operator bool() const { return has_value(); }
		T& value() { return std::get<0>(v_); }
		const T& value() const { return std::get<0>(v_); }
		T& operator*() { return value(); }
		const T& operator*() const { return value(); }
		T* operator->() { return &value(); }
		const T* operator->() const { return &value(); }
		E& error() { return std::get<1>(v_).error_; }
		const E& error() const { return std::get<1>(v_).error_; }
		template <class U> T value_or(U&& d) const { return has_value() ? value() : T(std::forward<U>(d)); }
	};
	template <class E> class Expected<void, E> {
		std::variant<std::monostate, Unexpected<E>> v_;
	public:
		Expected() : v_(std::in_place_index<0>) {}
		Expected(Unexpected<E> u) : v_(std::in_place_index<1>, std::move(u)) {}
		bool has_value() const { return v_.index() == 0; }
		explicit operator bool() const { return has_value(); }
		void value() const { if (!has_value()) throw std::bad_variant_access(); }
		void operator*() const {}
		E& error() { return std::get<1>(v_).error_; }
		const E& error() const { return std::get<1>(v_).error_; }
	};
#endif

// Report of what this build's standard library provides (logged at startup).
struct FeatureReport {
	bool expected, span, ranges, string_view, format, jthread;
	long cplusplus;
};

constexpr FeatureReport featureReport() {
	return FeatureReport{
		LTL_HAS_STD_EXPECTED != 0,
#ifdef __cpp_lib_span
		true,
#else
		false,
#endif
#ifdef __cpp_lib_ranges
		true,
#else
		false,
#endif
		true, // std::string_view is C++17
#ifdef __cpp_lib_format
		true,
#else
		false,
#endif
#ifdef __cpp_lib_jthread
		true,
#else
		false,
#endif
#ifdef _MSVC_LANG
		static_cast<long>(_MSVC_LANG)
#else
		static_cast<long>(__cplusplus)
#endif
	};
}

// Hard floor for the project: C++20.
static_assert(featureReport().cplusplus >= 202002L, "Level Timelapse needs at least C++20");

} // namespace ltl

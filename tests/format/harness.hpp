// Minimal dependency-free test harness (no network needed, builds with any C++20 compiler).
#pragma once
#include <cstdio>
#include <exception>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include "core/result.hpp"

namespace th {

struct TestCase { const char* name; void (*fn)(); };
inline std::vector<TestCase>& registry() { static std::vector<TestCase> r; return r; }
struct Registrar { Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); } };
inline int& failures() { static int n = 0; return n; }
inline long& checks() { static long n = 0; return n; }
struct RequireFailed {};

inline void report(const char* file, int line, const std::string& msg) {
	std::printf("    FAIL %s:%d  %s\n", file, line, msg.c_str());
	++failures();
}

template <class T> std::string str(const T& v) {
	if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
	else if constexpr (std::is_enum_v<T>) return std::to_string(static_cast<long long>(v));
	else if constexpr (std::is_same_v<T, unsigned char> || std::is_same_v<T, signed char> || std::is_same_v<T, char>)
		return std::to_string(static_cast<int>(v));
	else if constexpr (requires(std::ostringstream& os) { os << v; }) { std::ostringstream os; os << v; return os.str(); }
	else return "?";
}

template <class T> inline constexpr bool isPlainInt =
	std::is_integral_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char>;

template <class A, class B> bool equalValues(const A& a, const B& b) {
	if constexpr (isPlainInt<A> && isPlainInt<B>) return std::cmp_equal(a, b);
	else return a == b;
}

template <class A, class B> void checkEq(const char* file, int line, const char* ea, const char* eb, const A& a, const B& b, bool fatal) {
	++checks();
	if (!equalValues(a, b)) {
		report(file, line, std::string(ea) + " == " + eb + "    (" + str(a) + " vs " + str(b) + ")");
		if (fatal) throw RequireFailed{};
	}
}

} // namespace th

#define TEST(name) \
	static void test_##name(); \
	static th::Registrar reg_##name(#name, &test_##name); \
	static void test_##name()

#define CHECK(c) do { ++th::checks(); if (!(c)) th::report(__FILE__, __LINE__, #c); } while (0)
#define REQUIRE(c) do { ++th::checks(); if (!(c)) { th::report(__FILE__, __LINE__, #c); throw th::RequireFailed{}; } } while (0)
#define CHECK_EQ(a, b) th::checkEq(__FILE__, __LINE__, #a, #b, (a), (b), false)
#define REQUIRE_EQ(a, b) th::checkEq(__FILE__, __LINE__, #a, #b, (a), (b), true)
#define CHECK_OK(r) do { ++th::checks(); auto&& r_ = (r); \
	if (!r_) th::report(__FILE__, __LINE__, std::string(#r) + " -> " + ltl::describe(r_.error())); } while (0)
#define REQUIRE_OK(r) do { ++th::checks(); auto&& r_ = (r); \
	if (!r_) { th::report(__FILE__, __LINE__, std::string(#r) + " -> " + ltl::describe(r_.error())); throw th::RequireFailed{}; } } while (0)
#define CHECK_ERR(r, codeValue) do { ++th::checks(); auto&& r_ = (r); \
	if (r_) th::report(__FILE__, __LINE__, std::string(#r) + " unexpectedly succeeded"); \
	else if (r_.error().code != (codeValue)) th::report(__FILE__, __LINE__, std::string(#r) + " failed with " + ltl::describe(r_.error()) + ", expected " #codeValue); } while (0)

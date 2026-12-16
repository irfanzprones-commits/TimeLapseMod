// Standalone test (no GD, no Geode): g++ -std=c++23 -I../src test_core.cpp
#include <cstdio>
#include <cmath>
#include <string>
#include "core/compat.hpp"
#include "core/frame_stats.hpp"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static ltl::Expected<int, std::string> parsePositive(int x) {
	if (x > 0) return x;
	return ltl::unexpected(std::string("not positive"));
}

int main() {
	auto ok = parsePositive(5);
	auto bad = parsePositive(-1);
	CHECK(ok.has_value() && *ok == 5);
	CHECK(!bad.has_value() && bad.error() == "not positive");
	CHECK(bad.value_or(7) == 7);
	auto fr = ltl::featureReport();
	std::printf("std::expected=%d span=%d ranges=%d format=%d jthread=%d cxx=%ld\n",
		fr.expected, fr.span, fr.ranges, fr.format, fr.jthread, fr.cplusplus);

	ltl::SampleSet s;
	for (int i = 1; i <= 100; ++i) s.add(i);
	auto r = s.summarize();
	CHECK(r.n == 100);
	CHECK(std::fabs(r.mean - 50.5) < 1e-9);
	CHECK(r.p50 == 50);
	CHECK(r.p95 == 95);
	CHECK(r.p99 == 99);
	CHECK(r.max == 100);

	ltl::SampleSet t;
	for (int i = 100; i >= 1; --i) t.add(i);
	CHECK(t.summarize().p95 == 95);

	ltl::SampleSet e;
	CHECK(e.summarize().n == 0 && e.summarize().max == 0);
	e.add(3.5);
	CHECK(e.summarize().p99 == 3.5 && e.summarize().p50 == 3.5);

	std::printf(fails ? "FAILED (%d)\n" : "ALL PASSED\n", fails);
	return fails ? 1 : 0;
}

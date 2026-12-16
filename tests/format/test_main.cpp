#include <chrono>
#include <cstring>
#include <string>
#include "harness.hpp"

namespace {
// The filter is a part of a test name; "a|b" selects the tests whose name contains a or b.
bool selected(const char* name, const char* filter) {
	if (!filter) return true;
	const std::string f = filter;
	std::size_t from = 0;
	while (true) {
		const std::size_t bar = f.find('|', from);
		const std::string part = f.substr(from, bar == std::string::npos ? std::string::npos : bar - from);
		if (!part.empty() && std::strstr(name, part.c_str())) return true;
		if (bar == std::string::npos) return false;
		from = bar + 1;
	}
}
} // namespace

int main(int argc, char** argv) {
	const char* filter = argc > 1 ? argv[1] : nullptr;
	int ran = 0, failed = 0;
	const auto t0 = std::chrono::steady_clock::now();
	for (const th::TestCase& t : th::registry()) {
		if (!selected(t.name, filter)) continue;
		th::failures() = 0;
		const auto s = std::chrono::steady_clock::now();
		try { t.fn(); }
		catch (const th::RequireFailed&) {}
		catch (const std::exception& e) { th::report("(exception)", 0, e.what()); }
		catch (...) { th::report("(exception)", 0, "unknown exception"); }
		const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - s).count());
		++ran;
		if (th::failures() != 0) ++failed;
		std::printf("%-58s %s (%ld ms)\n", t.name, th::failures() == 0 ? "ok" : "FAILED", ms);
	}
	const long total = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
	std::printf("\n%d tests, %d failed, %ld checks, %ld ms\n", ran, failed, th::checks(), total);
	return failed == 0 && ran > 0 ? 0 : 1;
}

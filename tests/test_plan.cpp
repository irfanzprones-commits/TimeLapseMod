#include <cstdio>
#include <set>
#include <string>
#include <algorithm>
#include "core/benchmark_plan.hpp"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static int countChar(const std::string& s, char c) { return (int)std::count(s.begin(), s.end(), c); }

int main() {
	auto plan = ltl::buildPlan({1000, 5000, 10000, 25000, 50000});
	CHECK(plan.size() == 21);
	CHECK(plan.front().mode == ltl::Mode::Baseline);
	std::set<std::string> names;
	for (auto& s : plan) names.insert(ltl::scenarioName(s));
	CHECK(names.size() == plan.size());           // names unique
	CHECK(ltl::scenarioName(plan[1]) == "A_sprites_d1_1000_on");
	CHECK(ltl::scenarioName(plan[2]) == "A_sprites_d2_1000_on");
	CHECK(ltl::scenarioName(plan[3]) == "C_boxes_d1_1000_on");
	CHECK(ltl::scenarioName(plan[4]) == "A_sprites_d1_1000_off");
	CHECK(ltl::spriteCount(plan[2]) == 2000);
	CHECK(ltl::spriteCount(plan[0]) == 0);

	ltl::ResultRow r; r.scenario = plan[2]; r.buildMs = 100.0;
	r.frame.n = 180; r.frame.mean = 16.7; r.visit.mean = 1.25;
	std::string hdr = ltl::csvHeader(), row = ltl::csvRow(r);
	CHECK(countChar(hdr, ',') == countChar(row, ','));   // same column count
	CHECK(row.find("A_sprites_d2_1000_on,A_sprites,1000,2,1,2000,100.000,50.000,180,") == 0);

	std::printf(fails ? "FAILED (%d)\n" : "ALL PASSED\n", fails);
	return fails ? 1 : 0;
}

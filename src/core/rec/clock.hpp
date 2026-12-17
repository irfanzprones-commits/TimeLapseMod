// Pure logic: time sources for the recorder, behind an interface so tests can drive time by hand.
// steadyMs() is the monotonic clock every event time is measured on (design sec. 6.6); wallUnixMs()
// and utcOffsetMinutes() only label sessions. No GD headers.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>

namespace ltl::rec {

class IClock {
public:
	virtual ~IClock() = default;
	virtual std::uint64_t steadyMs() const = 0;
	virtual std::int64_t wallUnixMs() const = 0;
	virtual std::int32_t utcOffsetMinutes() const = 0;
};

// Local offset from UTC in minutes (east positive), from the C library only.
inline std::int32_t localUtcOffsetMinutes() {
	const std::time_t now = std::time(nullptr);
	std::tm lt{};
	std::tm gm{};
#ifdef _WIN32
	localtime_s(&lt, &now);
	gmtime_s(&gm, &now);
#else
	localtime_r(&now, &lt);
	gmtime_r(&now, &gm);
#endif
	int dayDiff = lt.tm_yday - gm.tm_yday;
	if (dayDiff > 1) dayDiff = -1;       // local is Jan 1 and UTC is still Dec 31 (or the reverse)
	else if (dayDiff < -1) dayDiff = 1;
	return static_cast<std::int32_t>((lt.tm_hour - gm.tm_hour) * 60 + (lt.tm_min - gm.tm_min) + dayDiff * 1440);
}

class SystemClock final : public IClock {
public:
	std::uint64_t steadyMs() const override {
		using namespace std::chrono;
		return static_cast<std::uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
	}
	std::int64_t wallUnixMs() const override {
		using namespace std::chrono;
		return static_cast<std::int64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
	}
	std::int32_t utcOffsetMinutes() const override { return localUtcOffsetMinutes(); }
};

// A clock that only moves when a test says so. Thread-safe (the writer thread reads it too).
class ManualClock final : public IClock {
public:
	explicit ManualClock(std::uint64_t startSteadyMs = 1'000, std::int64_t startWallMs = 1'700'000'000'000, std::int32_t utcOffset = 480)
		: steady_(startSteadyMs), wallBase_(startWallMs - static_cast<std::int64_t>(startSteadyMs)), offset_(utcOffset) {}
	void advance(std::uint64_t ms) { steady_.fetch_add(ms); }
	void set(std::uint64_t steadyMs) { steady_.store(steadyMs); }
	std::uint64_t steadyMs() const override { return steady_.load(); }
	std::int64_t wallUnixMs() const override { return wallBase_ + static_cast<std::int64_t>(steady_.load()); }
	std::int32_t utcOffsetMinutes() const override { return offset_; }
private:
	std::atomic<std::uint64_t> steady_;
	std::int64_t wallBase_;
	std::int32_t offset_;
};

} // namespace ltl::rec

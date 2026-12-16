// Pure logic: the storage settings with their defaults. The mod's settings (src/core/settings, storagePolicy()) fill this in; the
// defaults here are what the earlier phases were tested with and are the same as the settings' defaults. Every value is clamped by
// sanitized(), so a bad setting can never turn the policy off by accident. No GD headers.
#pragma once
#include <algorithm>
#include <cstdint>

namespace ltl::store {

struct RetentionPolicy {
	bool enabled = true;
	// Recordings are deleted, oldest first (recordings of levels that no longer exist first of all), until the folder
	// is under this many bytes. 0 = no size limit.
	std::uint64_t maxTotalBytes = 4ull << 30;
	// A recording whose last session ended longer ago than this many days is deleted. 0 = keep forever (the default:
	// a level you come back to after a year still has its history).
	std::uint32_t maxAgeDays = 0;
	// Whatever the limits say, this many recordings always stay, and the recording being written is never deleted.
	std::uint32_t minKeep = 5;
};

struct StoragePolicy {
	// Autosave: unflushed events reach the disk at least this often, so a crash of the game loses at most this much.
	std::uint64_t autosaveIntervalMs = 5'000;
	// Every autosave also makes the data durable on the device (FlushFileBuffers), so even a power cut loses no more.
	bool durableAutosave = true;
	// A recording over this size is reported in the log when it is opened (nothing is trimmed or stopped because of it).
	std::uint64_t warnFileBytes = 1ull << 30;
	RetentionPolicy retention;
};

inline constexpr std::uint64_t kMinAutosaveMs = 1'000;
inline constexpr std::uint64_t kMaxAutosaveMs = 300'000;

inline StoragePolicy sanitized(StoragePolicy p) {
	p.autosaveIntervalMs = (std::clamp)(p.autosaveIntervalMs, kMinAutosaveMs, kMaxAutosaveMs);
	p.retention.minKeep = (std::min)(p.retention.minKeep, 100000u);
	p.retention.maxAgeDays = (std::min)(p.retention.maxAgeDays, 36500u);
	return p;
}

} // namespace ltl::store

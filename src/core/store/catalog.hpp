// Pure logic: what is in the recordings folder, read from the files themselves (header, metadata tags, index).
// There is no separate database: the .gdtl files are the only source of truth, so a folder that is copied,
// restored from a backup or edited by hand is understood as it is. No GD headers.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "core/gdtl/format.hpp"
#include "core/rec/log.hpp"
#include "core/store/directory.hpp"
#include "core/store/identity.hpp"

namespace ltl::store {

struct CatalogEntry {
	std::string file;                   // name inside the recordings folder
	gdtl::Uuid id{};                    // the "timelapse id"
	gdtl::Uuid parent{};                // all zero = this recording is not a copy of another
	std::uint64_t createdUnixMs = 0;    // when the file was created
	gdtl::MetaTags tags;                // header tags overlaid with every Meta chunk (the effective values)
	RecordedIdentity identity;          // the level's identity as recorded (name, localId, created, sketch, fingerprint)
	std::uint32_t sessions = 0;
	std::uint64_t events = 0;
	std::uint64_t recordedMs = 0;
	bool lastSessionOpen = false;       // the last session has no SessionEnd: the game (or the mod) stopped in the middle of it
	bool recovered = false;             // the file was not closed cleanly (no usable footer); it is repairable
	std::int64_t lastActivityUnixMs = 0;  // end of the last session (or start + duration, or when the file was created)
	std::uint64_t fileBytes = 0;
	std::int64_t mtimeUnixMs = 0;
	bool duplicateId = false;           // another file has the same id; only the newest file of the group is used
};

struct ScanResult {
	std::vector<CatalogEntry> entries;   // sorted by file name
	std::vector<std::string> unreadable; // .gdtl files whose header could not be read: never touched, never counted
};

// Reads one recording's summary. Opens the file read-only; never writes.
Result<CatalogEntry> readCatalogEntry(IDirectory& dir, const std::string& name, const FileStat& st);

class Catalog {
public:
	explicit Catalog(IDirectory& dir, rec::LogFn log = {}) : dir_(dir), log_(std::move(log)) {}
	// Lists the folder and reads every .gdtl file's summary. A file whose size and time did not change since the
	// last scan is not read again.
	Result<ScanResult> scan();
	// Forget what is cached about a file the store itself just changed.
	void invalidate(const std::string& name) { cache_.erase(name); }

private:
	struct Cached {
		FileStat stat;
		bool readable = false;
		CatalogEntry entry;
	};
	IDirectory& dir_;
	rec::LogFn log_;
	std::map<std::string, Cached> cache_;
};

} // namespace ltl::store

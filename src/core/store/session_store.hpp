// Pure logic: one recording file per level. The SessionStore is the recorder's ISessionStorage (src/core/rec/storage.hpp):
// when a session begins it finds the level's recording in the folder (or starts one), repairs it if the game died
// while it was being written, applies the retention limits, and hands the Writer to the pipeline. After an editor
// save it updates the identity stored in the recording, so the level is recognised next time even if it was renamed.
// Everything runs on the writer thread: this is background I/O. No GD headers.
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "core/rec/log.hpp"
#include "core/rec/storage.hpp"
#include "core/store/catalog.hpp"
#include "core/store/matching.hpp"
#include "core/store/policy.hpp"
#include "core/store/uuid.hpp"

namespace ltl::store {

struct SessionStoreConfig {
	StoragePolicy policy;
	gdtl::WriterOptions writer;
	MatchConfig match;
	std::string platform = "windows";
};

// What the last openSession() did (for the log and for tests).
struct OpenReport {
	std::string file;                  // the recording the session is written to
	std::string reason;                // why (one line)
	Decision::Kind kind = Decision::Kind::NewRecording;
	Relation relation = Relation::Unrelated;
	bool renamed = false;              // continued under a new level name
	bool recoveredSession = false;     // the previous session was cut off (crash) and got a SessionEnd(Recovered)
	bool fellBackToNew = false;        // the matching recording could not be opened: a new one was started instead
	std::string id;                    // the recording's timelapse id
	std::string parent;                // its parent's id, if it is a copy
	std::uint32_t sessionsBefore = 0;  // sessions the file already had
	std::uint64_t fileBytesBefore = 0;
	bool large = false;                // the file is over policy.warnFileBytes
	std::vector<std::string> deleted;  // recordings the retention limits removed
	std::vector<std::string> unreadable;  // .gdtl files that were left alone because their header could not be read
	std::uint64_t sequence = 0;        // 1 for the first successful open of this store, then 2, 3, ...: "did the open I am waiting for happen?"
};

// "My Level 2" -> "My_Level_2-1a2b3c4d.gdtl": a stable, ASCII-only name that does not change when the level is renamed.
std::string recordingFileName(const std::string& levelName, const Uuid& id);

class SessionStore final : public rec::ISessionStorage {
public:
	SessionStore(IDirectory& dir, IEntropy& entropy, SessionStoreConfig cfg, rec::LogFn log = {});

	Result<std::unique_ptr<gdtl::Writer>> openSession(const rec::SessionParams& params, const gdtl::Snapshot& initial) override;
	void onSave(gdtl::Writer& writer, const gdtl::State& shadow, const LevelInfo& level) noexcept override;

	OpenReport lastOpen() const;
	void setPolicy(const StoragePolicy& policy);
	StoragePolicy policy() const;

private:
	Result<std::unique_ptr<gdtl::Writer>> appendTo(const CatalogEntry& e, OpenReport& rep);
	Result<std::unique_ptr<gdtl::Writer>> createNew(const rec::SessionParams& p, const Sketch& sketch, const gdtl::Fingerprint& fp,
		const Uuid* parent, OpenReport& rep);
	void applyRetention(const ScanResult& scan, const std::string& activeFile, bool activeIsNew, const rec::SessionParams& p, OpenReport& rep);

	IDirectory& dir_;
	IEntropy& entropy_;
	SessionStoreConfig cfg_;
	rec::LogFn log_;
	Catalog catalog_;
	gdtl::MetaTags current_;   // the effective tags of the file being written (writer thread only)
	mutable std::mutex mu_;    // guards last_ and cfg_.policy (read from other threads)
	OpenReport last_;
};

} // namespace ltl::store

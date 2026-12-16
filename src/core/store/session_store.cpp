#include "core/store/session_store.hpp"

#include <algorithm>
#include "core/store/retention.hpp"

namespace ltl::store {

std::string recordingFileName(const std::string& levelName, const Uuid& id) {
	std::string stem;
	for (const char c : levelName) {
		if (stem.size() >= 40) break;
		const auto ch = static_cast<unsigned char>(c);
		const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
		stem.push_back(ok ? static_cast<char>(ch) : '_');
	}
	if (stem.empty()) stem = "level";
	return stem + "-" + shortId(id) + ".gdtl";
}

namespace {

enum class Tri : std::uint8_t { Unknown, Equal, Different };
Tri compare(const std::string& a, const std::string& b) {
	if (a.empty() || b.empty()) return Tri::Unknown;
	return a == b ? Tri::Equal : Tri::Different;
}

// Does this level of the level list look like the level the recording was made of?
bool looksLike(const LevelInfo& live, const RecordedIdentity& rec) {
	const Tri id = compare(live.localId, rec.level.localId);
	if (id != Tri::Unknown) return id == Tri::Equal;
	const Tri created = compare(live.created, rec.level.created);
	if (created != Tri::Unknown) return created == Tri::Equal;
	return live.name == rec.level.name;
}

std::string describeSize(std::uint64_t bytes) {
	if (bytes >= (1ull << 30)) return std::to_string(bytes >> 30) + " GB";
	if (bytes >= (1ull << 20)) return std::to_string(bytes >> 20) + " MB";
	return std::to_string(bytes >> 10) + " KB";
}

} // namespace

SessionStore::SessionStore(IDirectory& dir, IEntropy& entropy, SessionStoreConfig cfg, rec::LogFn log)
	: dir_(dir), entropy_(entropy), cfg_(std::move(cfg)), log_(std::move(log)), catalog_(dir, log_) {
	cfg_.policy = sanitized(cfg_.policy);
}

OpenReport SessionStore::lastOpen() const {
	std::lock_guard<std::mutex> lock(mu_);
	return last_;
}

void SessionStore::setPolicy(const StoragePolicy& policy) {
	std::lock_guard<std::mutex> lock(mu_);
	cfg_.policy = sanitized(policy);
}

StoragePolicy SessionStore::policy() const {
	std::lock_guard<std::mutex> lock(mu_);
	return cfg_.policy;
}

Result<std::unique_ptr<gdtl::Writer>> SessionStore::appendTo(const CatalogEntry& e, OpenReport& rep) {
	LTL_ASSIGN(auto file, dir_.open(e.file, OpenMode::ReadWrite));
	LTL_ASSIGN(auto writer, gdtl::Writer::openForAppend(std::move(file), cfg_.writer));
	LTL_ASSIGN(const bool closed, writer->closeDanglingSession());
	rep.recoveredSession = closed;
	return writer;
}

Result<std::unique_ptr<gdtl::Writer>> SessionStore::createNew(const rec::SessionParams& p, const Sketch& sketch,
	const gdtl::Fingerprint& fp, const Uuid* parent, OpenReport& rep) {
	Error lastError{ErrorCode::Io, "no free file name", 0};
	for (int attempt = 0; attempt < 16; ++attempt) {
		const Uuid id = makeUuidV4(entropy_);
		const std::string name = recordingFileName(p.level.name, id);
		if (dir_.exists(name)) continue;
		auto file = dir_.open(name, OpenMode::CreateNew);
		if (!file) { lastError = file.error(); continue; }

		gdtl::HeaderInfo h;
		h.gdVersion = p.gdVersion;
		h.createdUnixMs = static_cast<std::uint64_t>(p.wallClockUnixMs);
		h.id = id;
		if (parent) h.parent = *parent;
		h.fingerprint = fp;
		h.tags.setString(gdtl::meta_tag::kModVersion, p.modVersion);
		h.tags.setString(gdtl::meta_tag::kPlatform, cfg_.platform);
		writeIdentity(h.tags, p.level, sketch, fp);
		auto writer = gdtl::Writer::create(std::move(*file), h, cfg_.writer);
		if (writer) {
			// The header reaches the device now: a power cut can then never leave an empty .gdtl file behind, even
			// when the autosave itself is not set to the durable mode.
			const auto synced = (*writer)->flush(gdtl::Durability::Device);
			if (!synced) {
				writer->reset();
				(void)dir_.remove(name);
				return unexpected(synced.error());
			}
		}
		if (!writer) {
			(void)dir_.remove(name);  // do not leave an empty file behind
			return unexpected(writer.error());
		}
		current_ = h.tags;
		rep.file = name;
		rep.id = toString(id);
		if (parent) rep.parent = toString(*parent);
		return writer;
	}
	return unexpected(lastError);
}

void SessionStore::applyRetention(const ScanResult& scan, const std::string& activeFile, bool activeIsNew, const rec::SessionParams& p,
	OpenReport& rep) {
	const StoragePolicy pol = policy();
	std::vector<RetentionItem> items;
	for (const CatalogEntry& e : scan.entries) {
		RetentionItem it;
		it.file = e.file;
		it.bytes = e.fileBytes;
		it.lastActivityUnixMs = e.lastActivityUnixMs;
		it.protectedNow = e.file == activeFile;
		bool lives = looksLike(p.level, e.identity);
		for (const LevelInfo& o : p.otherLevels) lives = lives || looksLike(o, e.identity);
		it.orphan = !lives;
		items.push_back(std::move(it));
	}
	if (activeIsNew) {
		RetentionItem it;
		it.file = activeFile;
		it.lastActivityUnixMs = p.wallClockUnixMs;
		it.protectedNow = true;
		items.push_back(std::move(it));
	}
	for (const RetentionAction& a : planRetention(items, pol.retention, p.wallClockUnixMs)) {
		const auto removed = dir_.remove(a.file);
		catalog_.invalidate(a.file);
		if (!removed) {
			if (log_) log_(rec::LogLevel::Warn, "could not delete the old recording " + a.file + ": " + describe(removed.error()));
			continue;
		}
		rep.deleted.push_back(a.file);
		if (log_) log_(rec::LogLevel::Warn, "deleted the recording " + a.file + " (" + describeSize(a.bytes) + "): " + a.reason + " (docs/storage.md)");
	}
}

Result<std::unique_ptr<gdtl::Writer>> SessionStore::openSession(const rec::SessionParams& p, const gdtl::Snapshot& initial) {
	OpenReport rep;
	LTL_TRY(dir_.ensureExists());
	const Sketch sketch = sketchOf(initial.objects);
	const gdtl::Fingerprint fp = computeFingerprint(p.level, sketch);

	LTL_ASSIGN(const ScanResult scan, catalog_.scan());
	rep.unreadable = scan.unreadable;

	Decision d = decide(p.level, sketch, scan.entries, p.otherLevels, cfg_.match);
	rep.reason = d.reason;
	std::unique_ptr<gdtl::Writer> writer;
	bool isNew = true;

	if (d.kind == Decision::Kind::Continue) {
		const CatalogEntry& e = scan.entries[d.entry];
		auto w = appendTo(e, rep);
		if (w) {
			writer = std::move(*w);
			isNew = false;
			rep.file = e.file;
			rep.id = toString(e.id);
			if (!isNil(e.parent)) rep.parent = toString(e.parent);
			rep.sessionsBefore = e.sessions;
			rep.fileBytesBefore = e.fileBytes;
			rep.renamed = d.renamed;
			rep.large = e.fileBytes > policy().warnFileBytes;
			if (log_ && e.recovered && !rep.recoveredSession)
				log_(rec::LogLevel::Info, e.file + " had no footer (the game was closed abruptly); it was repaired when it was opened");

			// The identity this session starts from: the level on disk is the level as it was loaded just now.
			gdtl::MetaTags wanted;
			writeIdentity(wanted, p.level, sketch, fp);
			wanted.setString(gdtl::meta_tag::kModVersion, p.modVersion);
			wanted.setString(gdtl::meta_tag::kPlatform, cfg_.platform);
			const gdtl::MetaTags changed = changedTags(e.tags, wanted);
			current_ = e.tags;
			if (!changed.empty()) {
				LTL_TRY(writer->appendMeta(changed));
				current_.merge(changed);
			}
		} else {
			// The recording that matched cannot be written (locked by another program, damaged beyond repair, ...).
			// Never lose the level's history and never block the editor: leave that file alone, start a new one.
			if (log_) log_(rec::LogLevel::Warn, "cannot append to " + e.file + " (" + describe(w.error()) + "): starting a new recording instead, " + e.file + " is left as it is");
			rep.fellBackToNew = true;
			rep.reason += "; but it could not be opened for writing";
			d.kind = Decision::Kind::NewRecording;
			d.entry = Decision::kNone;
			d.relation = Relation::Unrelated;
		}
	}
	if (!writer) {
		const Uuid* parent = (d.kind == Decision::Kind::NewRecording && d.entry != Decision::kNone) ? &scan.entries[d.entry].id : nullptr;
		LTL_ASSIGN(auto w, createNew(p, sketch, fp, parent, rep));
		writer = std::move(w);
	}
	rep.kind = isNew ? Decision::Kind::NewRecording : Decision::Kind::Continue;
	rep.relation = d.relation;

	applyRetention(scan, rep.file, isNew, p, rep);
	catalog_.invalidate(rep.file);

	if (log_) {
		std::string line = "recording file " + rep.file + ": ";
		line += isNew ? (rep.parent.empty() ? "new recording" : "new recording, a copy (parent " + rep.parent.substr(0, 8) + ")")
			: "continues, " + std::to_string(rep.sessionsBefore) + " earlier session(s), " + describeSize(rep.fileBytesBefore);
		if (rep.recoveredSession) line += ", the previous session was cut off and has been closed as recovered";
		line += " - " + rep.reason;
		line += p.level.localId.empty() ? " [the game gave no usable level id]" : " [level id present]";
		log_(rec::LogLevel::Info, line);
		if (rep.large) log_(rec::LogLevel::Warn, rep.file + " is larger than " + describeSize(policy().warnFileBytes) + "; nothing is trimmed automatically, see docs/storage.md");
	}
	{
		std::lock_guard<std::mutex> lock(mu_);
		rep.sequence = last_.sequence + 1;
		last_ = rep;
	}
	return writer;
}

void SessionStore::onSave(gdtl::Writer& writer, const gdtl::State& shadow, const LevelInfo& level) noexcept {
	try {
		const Sketch sketch = sketchOf(shadow.objects);
		gdtl::MetaTags wanted;
		writeIdentity(wanted, level, sketch, computeFingerprint(level, sketch));
		const gdtl::MetaTags changed = changedTags(current_, wanted);
		if (changed.empty()) return;
		const auto r = writer.appendMeta(changed);
		if (!r) {
			if (log_) log_(rec::LogLevel::Warn, "could not record the level's identity at the save: " + describe(r.error()));
			return;  // the writer has latched the failure; the pipeline stops recording at its next append
		}
		current_.merge(changed);
	} catch (...) {
	}
}

} // namespace ltl::store

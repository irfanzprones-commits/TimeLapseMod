#include "core/rec/pipeline.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <unordered_map>

namespace ltl::rec {

using namespace gdtl;

namespace {

constexpr std::uint64_t kNever = std::numeric_limits<std::uint64_t>::max();

// Scalar columns only: ObjectsTransformed does not carry properties, so copying them would be waste.
ObjectRecord lightCopy(const ObjectRecord& r) {
	ObjectRecord c;
	c.rid = r.rid;
	c.key = r.key;
	c.x = r.x;
	c.y = r.y;
	c.rotation = r.rotation;
	c.scaleX = r.scaleX;
	c.scaleY = r.scaleY;
	c.flags = r.flags;
	c.zLayer = r.zLayer;
	c.zOrder = r.zOrder;
	c.colorBase = r.colorBase;
	c.colorDetail = r.colorDetail;
	return c;
}

void sortByRid(std::vector<ObjectRecord>& v) {
	std::sort(v.begin(), v.end(), [](const ObjectRecord& a, const ObjectRecord& b) { return a.rid < b.rid; });
}

// Splits `items` into pieces of at most `maxPer` and hands each piece to `make`, which builds the event.
template <class Item, class Make>
void emitChunks(std::vector<EventPayload>& out, std::vector<Item>& items, std::size_t maxPer, Make&& make) {
	if (maxPer == 0) maxPer = items.size();
	for (std::size_t i = 0; i < items.size(); i += maxPer) {
		const std::size_t n = std::min(maxPer, items.size() - i);
		std::vector<Item> piece;
		piece.reserve(n);
		for (std::size_t j = 0; j < n; ++j) piece.push_back(std::move(items[i + j]));
		out.emplace_back(make(std::move(piece)));
	}
}

} // namespace

namespace {

class FactoryStorage final : public ISessionStorage {
public:
	explicit FactoryStorage(WriterFactory f) : factory_(std::move(f)) {}
	Result<std::unique_ptr<gdtl::Writer>> openSession(const SessionParams& params, const gdtl::Snapshot&) override { return factory_(params); }
private:
	WriterFactory factory_;
};

} // namespace

std::shared_ptr<ISessionStorage> makeFactoryStorage(WriterFactory factory) {
	return std::make_shared<FactoryStorage>(std::move(factory));
}

Pipeline::Pipeline(const PipelineConfig& cfg, std::shared_ptr<ISessionStorage> storage, const IClock& clock, LogFn log)
	: cfg_(cfg), storage_(std::move(storage)), clock_(clock), log_(std::move(log)) {}

Pipeline::Pipeline(const PipelineConfig& cfg, WriterFactory factory, const IClock& clock, LogFn log)
	: Pipeline(cfg, makeFactoryStorage(std::move(factory)), clock, std::move(log)) {}

PipelineCounters Pipeline::counters() const {
	std::lock_guard<std::mutex> lock(publishMu_);
	return published_;
}

void Pipeline::publish() {
	std::lock_guard<std::mutex> lock(publishMu_);
	published_ = counters_;
}

void Pipeline::fail(const Error& e) {
	if (failed_) return;
	failed_ = true;
	open_ = false;
	counters_.failed = true;
	counters_.error = describe(e);
	if (log_) log_(LogLevel::Error, "recording stopped, the editor is not affected: " + counters_.error);
	writer_.reset();  // leaves the file as a crash would; the reader recovers whatever was flushed
	withTap([](ILiveTap& t) { t.onEnd(true); });
}

template <class F> void Pipeline::withTap(F&& f) noexcept {
	if (!tap_) return;
	try {
		f(*tap_);
	} catch (...) {
		tap_.reset();  // a viewer problem must never stop the recording
	}
}

void Pipeline::process(Message&& m) noexcept {
	const auto t0 = std::chrono::steady_clock::now();
	try {
		++counters_.messages;
		std::visit([this](auto&& x) { handle(std::move(x)); }, std::move(m));
	} catch (const std::exception& e) {
		fail(Error{ErrorCode::InvalidState, std::string("exception in the recorder pipeline: ") + e.what(), 0});
	} catch (...) {
		fail(Error{ErrorCode::InvalidState, "unknown exception in the recorder pipeline", 0});
	}
	const auto d = std::chrono::steady_clock::now() - t0;
	counters_.processCost.add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()));
	publish();
}

// ---------------------------------------------------------------------------------------------
// writing
// ---------------------------------------------------------------------------------------------

bool Pipeline::append(std::uint64_t t, std::uint64_t action, EventPayload p) {
	if (failed_ || !writer_) return false;
	if (t < lastT_) t = lastT_;
	if (!paused_) activeSinceKeyframe_ += t - lastT_;  // time since the previous event counts as active unless paused
	Event e{t, action, std::move(p)};
	const auto r = writer_->appendEvent(e);
	if (!r) {
		fail(r.error());
		return false;
	}
	shadow_.apply(e);
	lastT_ = t;
	++eventsSinceKeyframe_;
	++sessionEvents_;
	++counters_.events;
	dirty_ = true;
	withTap([&e](ILiveTap& tap) { tap.onEvent(e); });
	if (std::holds_alternative<RecordingPaused>(e.payload)) paused_ = true;
	else if (std::holds_alternative<RecordingResumed>(e.payload)) paused_ = false;
	return true;
}

void Pipeline::keyframe(std::uint64_t t, KeyframeReason reason) {
	if (failed_ || !writer_) return;
	if (t < lastT_) t = lastT_;
	std::shared_ptr<const Snapshot> shared;
	if (tap_) shared = std::make_shared<const Snapshot>(shadow_.toSnapshot());
	const auto r = shared ? writer_->appendKeyframe(t, reason, *shared) : writer_->appendKeyframe(t, reason, shadow_.toSnapshot());
	if (!r) {
		fail(r.error());
		return;
	}
	if (shared) withTap([&](ILiveTap& tap) { tap.onKeyframe(t, reason, shared); });
	lastT_ = t;
	eventsSinceKeyframe_ = 0;
	activeSinceKeyframe_ = 0;
	++counters_.keyframes;
	dirty_ = true;
}

void Pipeline::scheduledKeyframe(std::uint64_t t) {
	if (paused_ || failed_) return;
	if (cfg_.keyframeEveryEvents != 0 && eventsSinceKeyframe_ >= cfg_.keyframeEveryEvents) keyframe(t, KeyframeReason::EventCount);
	else if (cfg_.keyframeEveryActiveMs != 0 && activeSinceKeyframe_ >= cfg_.keyframeEveryActiveMs) keyframe(t, KeyframeReason::Interval);
}

void Pipeline::flushWriter() {
	if (failed_ || !writer_) return;
	const auto r = writer_->flush(cfg_.durableFlush ? Durability::Device : Durability::Os);
	if (!r) {
		fail(r.error());
		return;
	}
	dirty_ = false;
	lastFlushAt_ = clock_.steadyMs();
	++counters_.flushes;
}

void Pipeline::flushIfDue() noexcept {
	try {
		if (!open_ || failed_ || !dirty_) return;
		if (clock_.steadyMs() - lastFlushAt_ >= cfg_.flushIntervalMs) {
			flushWriter();
			publish();
		}
	} catch (const std::exception& e) {
		fail(Error{ErrorCode::InvalidState, std::string("exception while flushing: ") + e.what(), 0});
	} catch (...) {
		fail(Error{ErrorCode::InvalidState, "unknown exception while flushing", 0});
	}
}

std::uint64_t Pipeline::msUntilFlushDue() const {
	if (!open_ || failed_ || !dirty_) return kNever;
	const std::uint64_t due = lastFlushAt_ + cfg_.flushIntervalMs;
	const std::uint64_t now = clock_.steadyMs();
	return due > now ? due - now : 0;
}

void Pipeline::endOpenSession(std::uint64_t t, std::int64_t wallMs, SessionEndReason reason) {
	if (!open_) return;
	keyframe(t, KeyframeReason::SessionEnd);
	append(t, 0, SessionEnd{wallMs, reason});
	if (!failed_ && writer_) {
		const auto r = writer_->close();
		if (!r) fail(r.error());
	}
	open_ = false;
	paused_ = false;
	dirty_ = false;
	writer_.reset();
	if (!failed_) withTap([](ILiveTap& tap) { tap.onEnd(false); });
}

void Pipeline::finishOnExit() noexcept {
	try {
		if (open_ && !failed_) endOpenSession((std::max)(lastT_, rel(clock_.steadyMs())), clock_.wallUnixMs(), SessionEndReason::GameClosed);
	} catch (const std::exception& e) {
		fail(Error{ErrorCode::InvalidState, std::string("exception while closing: ") + e.what(), 0});
	} catch (...) {
		fail(Error{ErrorCode::InvalidState, "unknown exception while closing", 0});
	}
	publish();
}

// ---------------------------------------------------------------------------------------------
// message handlers
// ---------------------------------------------------------------------------------------------

void Pipeline::handle(msg::BeginSession&& m) {
	if (failed_) {
		++counters_.ignored;
		return;
	}
	if (open_) endOpenSession(lastT_, m.params.wallClockUnixMs, SessionEndReason::Unknown);  // defensive: never two sessions at once
	if (failed_) return;

	auto w = storage_->openSession(m.params, m.initial);
	if (!w) {
		fail(w.error());
		return;
	}
	writer_ = std::move(*w);
	startSteady_ = m.at;
	lastT_ = 0;
	paused_ = false;
	activeSinceKeyframe_ = 0;
	eventsSinceKeyframe_ = 0;
	shadow_ = State::fromSnapshot(m.initial);
	open_ = true;
	sessionEvents_ = 0;
	++counters_.sessions;
	{
		const std::uint32_t ordinal = writer_->sessionCount();
		withTap([ordinal](ILiveTap& tap) { tap.onSession(ordinal); });
	}

	SessionStart ss;
	ss.wallClockUnixMs = m.params.wallClockUnixMs;
	ss.utcOffsetMinutes = m.params.utcOffsetMinutes;
	ss.gdVersion = m.params.gdVersion;
	ss.modVersion = std::move(m.params.modVersion);
	ss.recordingFlags = m.params.recordingFlags;
	ss.cosmeticSampleMs = m.params.cosmeticSampleMs;
	if (!append(0, 0, std::move(ss))) return;
	keyframe(0, KeyframeReason::SessionStart);
	flushWriter();  // the start of a session reaches the disk at once
}

void Pipeline::handle(msg::Edit&& e) {
	if (failed_ || !open_) {
		++counters_.ignored;
		return;
	}
	++counters_.batches;
	const std::uint64_t t = rel(e.at);

	// 1. deletions: the reported ones that exist, plus (after a resync) everything the editor no longer lists
	std::vector<ObjectId> del;
	for (ObjectId id : e.gone)
		if (shadow_.objects.count(id) != 0) del.push_back(id);
	if (e.present) {
		std::vector<ObjectId> present = *e.present;
		std::sort(present.begin(), present.end());
		for (const auto& [rid, rec] : shadow_.objects)
			if (!std::binary_search(present.begin(), present.end(), rid)) del.push_back(rid);
	}
	std::sort(del.begin(), del.end());
	del.erase(std::unique(del.begin(), del.end()), del.end());

	// 2. observed objects: only the last observation of each rid counts; objects this batch deletes are skipped
	std::unordered_map<ObjectId, std::size_t> lastIndex;
	if (e.observed.size() > 1) {
		lastIndex.reserve(e.observed.size());
		for (std::size_t i = 0; i < e.observed.size(); ++i) lastIndex[e.observed[i].record.rid] = i;
	}
	std::array<std::vector<ObjectRecord>, 3> created;
	std::vector<ObjectRecord> transformed, changed;
	std::uint32_t transformCols = 0, propertyCols = 0;
	for (std::size_t i = 0; i < e.observed.size(); ++i) {
		msg::Observed& o = e.observed[i];
		const ObjectId rid = o.record.rid;
		if (rid == 0) continue;
		if (!lastIndex.empty() && lastIndex[rid] != i) continue;
		if (std::binary_search(del.begin(), del.end(), rid)) continue;
		normalizeProps(o.record.props);
		const auto it = shadow_.objects.find(rid);
		if (it == shadow_.objects.end()) {
			const std::size_t slot = (std::min)(static_cast<std::size_t>(o.origin), std::size_t{2});
			created[slot].push_back(std::move(o.record));
			continue;
		}
		ObjectDelta d = diffObjects(it->second, o.record);
		if (d.transformCols != 0) {
			transformCols |= d.transformCols;
			transformed.push_back(lightCopy(o.record));
		}
		if (d.propertyCols != 0 || !d.props.empty()) {
			propertyCols |= d.propertyCols | (d.props.empty() ? 0u : col::kProps);
			ObjectRecord r = lightCopy(o.record);
			r.props = std::move(d.props);
			changed.push_back(std::move(r));
		}
	}

	// 3. the events that explain the difference, in a fixed order
	std::vector<EventPayload> events;
	if (e.undoSteps != 0) events.emplace_back(UndoApplied{e.undoSteps});
	if (e.redoSteps != 0) events.emplace_back(RedoApplied{e.redoSteps});

	std::uint64_t nCreated = 0;
	if (!del.empty()) {
		counters_.objectsDeleted += del.size();
		emitChunks(events, del, cfg_.maxRecordsPerEvent, [](std::vector<ObjectId>&& ids) { return ObjectsDeleted{std::move(ids)}; });
	}
	for (std::size_t slot = 0; slot < created.size(); ++slot) {
		if (created[slot].empty()) continue;
		sortByRid(created[slot]);
		nCreated += created[slot].size();
		const auto origin = static_cast<CreateOrigin>(slot);
		emitChunks(events, created[slot], cfg_.maxRecordsPerEvent, [origin](std::vector<ObjectRecord>&& recs) {
			return ObjectsCreated{origin, std::move(recs)};
		});
	}
	counters_.objectsCreated += nCreated;
	const std::uint64_t nTransformed = transformed.size(), nChanged = changed.size();
	if (!transformed.empty()) {
		sortByRid(transformed);
		counters_.objectsTransformed += nTransformed;
		emitChunks(events, transformed, cfg_.maxRecordsPerEvent, [transformCols](std::vector<ObjectRecord>&& recs) {
			return ObjectsTransformed{transformCols, std::move(recs)};
		});
	}
	if (!changed.empty()) {
		sortByRid(changed);
		counters_.objectsPropertyChanged += nChanged;
		emitChunks(events, changed, cfg_.maxRecordsPerEvent, [propertyCols](std::vector<ObjectRecord>&& recs) {
			return ObjectsPropertyChanged{propertyCols, std::move(recs)};
		});
	}
	if (e.settings) {
		std::vector<SettingEntry> changes = diffSettings(shadow_.settings, *e.settings);
		if (!changes.empty()) events.emplace_back(LevelSettingsChanged{std::move(changes)});
	}

	if (e.thorough) {
		++counters_.thoroughBatches;
		counters_.thoroughChanges += del.size() + nCreated + nTransformed + nChanged;
	}

	// 4. write them: events of one user action share its id (a lone event is "not part of a multi-event action")
	const std::uint64_t action = events.size() >= 2 ? e.action : 0;
	const bool any = !events.empty();
	for (EventPayload& ev : events)
		if (!append(t, action, std::move(ev))) return;
	if (!any) {
		++counters_.emptyBatches;
		return;
	}
	scheduledKeyframe(t);
}

void Pipeline::handle(msg::Pause&& m) {
	if (failed_ || !open_) {
		++counters_.ignored;
		return;
	}
	if (paused_) return;
	append(rel(m.at), 0, RecordingPaused{m.wallClockUnixMs, m.reason});
}

void Pipeline::handle(msg::Resume&& m) {
	if (failed_ || !open_) {
		++counters_.ignored;
		return;
	}
	if (!paused_) return;
	append(rel(m.at), 0, RecordingResumed{m.wallClockUnixMs});
}

void Pipeline::handle(msg::Bookmark&& m) {
	if (failed_ || !open_) {
		++counters_.ignored;
		return;
	}
	append(rel(m.at), 0, Bookmark{std::move(m.label)});
}

void Pipeline::handle(msg::KeyframeNow&& m) {
	if (failed_ || !open_) {
		++counters_.ignored;
		return;
	}
	keyframe(rel(m.at), m.reason);
	if (m.flush) flushWriter();
	// The editor just saved: the level on disk is exactly the shadow now. The storage layer records that as the
	// level's identity (name, sample of objects) so the next session can recognise the level, even renamed.
	if (m.reason == KeyframeReason::EditorSave && m.level && writer_ && !failed_) storage_->onSave(*writer_, shadow_, *m.level);
}

void Pipeline::handle(msg::EndSession&& m) {
	if (failed_ || !open_) {
		++counters_.ignored;
		return;
	}
	endOpenSession(rel(m.at), m.wallClockUnixMs, m.reason);
}

} // namespace ltl::rec

namespace ltl::rec {

void Pipeline::handle(msg::AttachTap&& m) {
	withTap([](ILiveTap& tap) { tap.onEnd(false); });  // a viewer that is replaced is told that its feed is over
	tap_ = std::move(m.tap);
	if (!tap_) return;
	LiveAttach a;
	if (open_ && !failed_ && writer_) {
		// what the viewer will read from the file must be in it: hand the data to the operating system now
		const auto flushed = writer_->flush(Durability::Os);
		if (!flushed) {
			withTap([](ILiveTap& tap) { tap.onAttach(LiveAttach{}); });  // the viewer hears that it is attached, and then that nothing will come
			fail(flushed.error());
			return;
		}
		a.sessionOpen = true;
		a.session = writer_->sessionCount() - 1;
		a.sessionEvents = sessionEvents_;
		a.t = lastT_;
		a.state = std::make_shared<const Snapshot>(shadow_.toSnapshot());
	}
	withTap([&a](ILiveTap& tap) { tap.onAttach(a); });
	if (failed_) withTap([](ILiveTap& tap) { tap.onEnd(true); });  // nothing will ever come: say so at once
}

void Pipeline::handle(msg::DetachTap&& m) {
	if (m.only && tap_.get() != m.only) return;  // that tap was replaced already: the one attached now is not its to let go
	withTap([](ILiveTap& tap) { tap.onEnd(false); });  // ... and so is one that is let go: it must not wait for more
	tap_.reset();
}

} // namespace ltl::rec

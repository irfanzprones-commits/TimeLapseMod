#include "core/rec/recorder.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include "core/rec/save_string.hpp"

namespace ltl::rec {

using namespace gdtl;

namespace {

// A fast 64-bit hash of a save string. Only used to notice "this object's string is not what I sent
// last time": a collision would make the recorder miss one change until the next thorough pass reads
// the object again with a fresh state, and the chance of that is about 2^-64 per comparison.
std::uint64_t hashBytes(std::string_view s) noexcept {
	constexpr std::uint64_t kMul = 0x9FB21C651E98DF25ull;
	std::uint64_t h = 0x9E3779B97F4A7C15ull ^ (static_cast<std::uint64_t>(s.size()) * 0xFF51AFD7ED558CCDull);
	const char* p = s.data();
	std::size_t n = s.size();
	while (n >= 8) {
		std::uint64_t v;
		std::memcpy(&v, p, 8);
		h = (h ^ v) * kMul;
		h ^= h >> 32;
		p += 8;
		n -= 8;
	}
	std::uint64_t tail = 0;
	if (n != 0) std::memcpy(&tail, p, n);
	h = (h ^ tail) * kMul;
	h ^= h >> 29;
	h *= 0xBF58476D1CE4E5B9ull;
	h ^= h >> 32;
	return h;
}

std::uint64_t nsSince(std::chrono::steady_clock::time_point t0) {
	return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
}

} // namespace

Recorder::Recorder(const RecorderConfig& cfg, IEditorModel& model, IMessageSink& sink, const IClock& clock, ArmTimerFn armTimer, LogFn log)
	: cfg_(cfg), model_(model), sink_(sink), clock_(clock), arm_(std::move(armTimer)), log_(std::move(log)) {}

// ---------------------------------------------------------------------------------------------
// failure handling: a problem in the recorder switches the recorder off, never the editor
// ---------------------------------------------------------------------------------------------

void Recorder::stopRecording(const char* where, const char* what) noexcept {
	try {
		const bool wasOpen = sessionOpen();
		stats_.stopped = true;
		stats_.lastError = std::string(where) + ": " + what;
		++stats_.exceptions;
		if (log_) log_(LogLevel::Error, "recording stopped, the editor is not affected (" + stats_.lastError + ")");
		if (wasOpen) {
			// Try to close the file properly; if that fails too, the reader recovers what was flushed.
			sink_.push(Message{msg::EndSession{clock_.steadyMs(), static_cast<std::int64_t>(wallNow()), SessionEndReason::Unknown}}, false);
		}
	} catch (...) {
	}
	state_ = State::Stopped;
	depth_ = 0;
	++generation_;
	try {
		pending_.clear();
		explicit_.clear();
		candidates_.clear();
	} catch (...) {
	}
}

// ---------------------------------------------------------------------------------------------
// session
// ---------------------------------------------------------------------------------------------

bool Recorder::beginSession() noexcept {
	try {
		if (state_ != State::NoSession) return false;
		if (!sink_.healthy()) {
			stopRecording("begin", "the writer is not available");
			return false;
		}
		const std::uint64_t now = clock_.steadyMs();
		// Room for the level plus a quarter more: the registry's hash table is not rebuilt (a pause of tens of
		// milliseconds on a huge level) by the first few thousand objects the user adds.
		const std::size_t known = (std::min)(model_.objectCount(), std::size_t{4'000'000});  // only a sizing hint
		registry_.reset(1, known + known / 4 + 1024);
		pending_.clear();
		explicit_.clear();
		candidates_.clear();
		depth_ = 0;
		needResync_ = false;
		settingsHashValid_ = false;
		timerArmed_ = false;
		watching_ = false;
		bursting_ = false;
		burstCount_ = 0;
		actionCounter_ = 0;

		msg::BeginSession b;
		b.at = now;
		b.params.wallClockUnixMs = clock_.wallUnixMs();
		b.params.utcOffsetMinutes = clock_.utcOffsetMinutes();
		b.params.gdVersion = cfg_.gdVersion;
		b.params.modVersion = cfg_.modVersion;
		b.params.level = model_.levelInfo();
		b.params.otherLevels = model_.otherLevels();
		b.params.recordingFlags = cfg_.recordingFlags;
		b.params.cosmeticSampleMs = cfg_.cosmeticSampleMs;

		++flushSerial_;
		scan_.clear();
		model_.forEachObject([&](Handle h, std::uint64_t id) { scan_.push_back({h, id}); });
		b.initial.objects.reserve(scan_.size());
		for (const Seen& s : scan_) {
			IdRegistry::Entry& ent = registry_.assign(s.h, s.identity);
			const ObjectId rid = ent.rid;
			if (!model_.readObject(s.h, scratch_)) {
				++stats_.readFailures;
				registry_.erase(s.h);
				continue;
			}
			++stats_.objectsRead;
			auto parsed = parseObjectString(scratch_);
			if (!parsed) {
				++stats_.parseFailures;
				registry_.erase(s.h);
				continue;
			}
			ObjectRecord rec = std::move(*parsed);
			rec.rid = rid;
			ent.sentHash = hashBytes(scratch_);
			ent.hashValid = true;
			b.initial.objects.push_back(std::move(rec));
		}
		std::string settings;
		if (model_.readSettings(settings)) {
			b.initial.settings = parseSettingsString(settings);
			settingsHash_ = hashBytes(settings);
			settingsHashValid_ = true;
		}
		b.initial.nextRid = registry_.nextRid();

		if (!sink_.push(Message{std::move(b)}, false)) {
			stopRecording("begin", "the writer refused the session");
			return false;
		}
		state_ = State::Active;
		++generation_;
		lastActivity_ = now;
		return true;
	} catch (const std::exception& e) {
		stopRecording("beginSession", e.what());
	} catch (...) {
		stopRecording("beginSession", "unknown exception");
	}
	return false;
}

void Recorder::endSession(SessionEndReason reason, bool readFinalState) noexcept {
	try {
		if (state_ == State::NoSession) return;
		if (sessionOpen()) {
			const std::uint64_t now = clock_.steadyMs();
			depth_ = 0;
			bool ok = true;
			// A long quiet stretch before the end is marked as idle BEFORE the final reads, so everything after
			// the pause (the final reads and the end itself) stays out of the active time.
			if (state_ == State::Active && now - lastActivity_ > cfg_.idleMs) {
				const std::uint64_t gap = now - lastActivity_;
				ok = sendControl(Message{msg::Pause{lastActivity_, clock_.wallUnixMs() - static_cast<std::int64_t>(gap), PauseReason::Idle}});
				if (ok) ++stats_.idleGaps;
			}
			if (ok && readFinalState) {
				flush(Why::Boundary);
				if (sessionOpen()) thoroughPass(Why::Thorough);
			}
			if (sessionOpen()) sendControl(Message{msg::EndSession{clock_.steadyMs(), clock_.wallUnixMs(), reason}});
		}
	} catch (const std::exception& e) {
		stopRecording("endSession", e.what());
	} catch (...) {
		stopRecording("endSession", "unknown exception");
	}
	// Whatever happened, the recorder is ready for the next editor session.
	state_ = State::NoSession;
	++generation_;
	depth_ = 0;
	needResync_ = false;
	watching_ = false;
	timerArmed_ = false;
	try {
		pending_.clear();
		explicit_.clear();
		candidates_.clear();
		registry_.reset(1);
	} catch (...) {
	}
}

void Recorder::pause(PauseReason reason) noexcept {
	try {
		if (state_ != State::Active) return;
		depth_ = 0;
		explicit_.clear();
		candidates_.clear();
		if (watching_) {
			pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kSelection);
			watching_ = false;
		}
		flush(Why::Boundary);
		if (state_ != State::Active) return;
		if (!sendControl(Message{msg::Pause{clock_.steadyMs(), clock_.wallUnixMs(), reason}})) return;
		state_ = State::Paused;
		pauseReason_ = reason;
		watching_ = false;
		++generation_;  // scopes that are still open must not touch the paused recorder
	} catch (const std::exception& e) {
		stopRecording("pause", e.what());
	} catch (...) {
		stopRecording("pause", "unknown exception");
	}
}

void Recorder::resume() noexcept {
	try {
		if (state_ != State::Paused) return;
		const std::uint64_t now = clock_.steadyMs();
		if (!sendControl(Message{msg::Resume{now, clock_.wallUnixMs()}})) return;
		state_ = State::Active;
		lastActivity_ = now;
		++generation_;
		// The editor can be edited while the recording is paused (the playtest is the exception): catch up now.
		if (pauseReason_ != PauseReason::Playtest) {
			thoroughPass(Why::Thorough);
			if (state_ == State::Active) sendControl(Message{msg::KeyframeNow{clock_.steadyMs(), KeyframeReason::Resume, false, std::nullopt}});
		}
	} catch (const std::exception& e) {
		stopRecording("resume", e.what());
	} catch (...) {
		stopRecording("resume", "unknown exception");
	}
}

void Recorder::bookmark(std::string label) noexcept {
	try {
		if (!sessionOpen()) return;
		if (state_ == State::Active) flush(Why::Boundary);
		if (sessionOpen()) sendControl(Message{msg::Bookmark{clock_.steadyMs(), std::move(label)}});
	} catch (const std::exception& e) {
		stopRecording("bookmark", e.what());
	} catch (...) {
		stopRecording("bookmark", "unknown exception");
	}
}

void Recorder::onPlaytestBegin() noexcept { pause(PauseReason::Playtest); }

void Recorder::onPlaytestEnd() noexcept {
	if (state_ == State::Paused && pauseReason_ == PauseReason::Playtest) resume();
}

void Recorder::beforeSave() noexcept {
	try {
		if (state_ != State::Active) return;
		touchActivity(clock_.steadyMs());
		if (watching_) {
			pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kSelection);
			watching_ = false;
		}
		flush(Why::Boundary);
		if (state_ == State::Active && cfg_.thoroughOnSave) thoroughPass(Why::Thorough);
	} catch (const std::exception& e) {
		stopRecording("beforeSave", e.what());
	} catch (...) {
		stopRecording("beforeSave", "unknown exception");
	}
}

void Recorder::afterSave() noexcept {
	try {
		if (state_ != State::Active) return;
		msg::KeyframeNow k{clock_.steadyMs(), KeyframeReason::EditorSave, true, std::nullopt};
		k.level = model_.levelInfo();  // the name it was saved under (the player may have renamed the level)
		sendControl(Message{std::move(k)});
	} catch (const std::exception& e) {
		stopRecording("afterSave", e.what());
	} catch (...) {
		stopRecording("afterSave", "unknown exception");
	}
}

// ---------------------------------------------------------------------------------------------
// hook scopes
// ---------------------------------------------------------------------------------------------

Recorder::Scope Recorder::scope(Hook h) noexcept {
	if (state_ != State::Active || inFlush_) return Scope{};
	if (!sink_.healthy()) {  // disk full, writer thread gone: stop reading the editor for nothing
		stopRecording("scope", "the writer reported a failure");
		return Scope{};
	}
	try {
		enter(h);
	} catch (const std::exception& e) {
		stopRecording("hook entry", e.what());
		return Scope{};
	} catch (...) {
		stopRecording("hook entry", "unknown exception");
		return Scope{};
	}
	return Scope(this, h, generation_);
}

void Recorder::enter(Hook h) {
	ScopedCost cost(stats_.hookCost, enterCounter_, cfg_.costSampleMask);
	const HookSpec& spec = specOf(h);
	if (depth_ == 0) {
		const std::uint64_t now = clock_.steadyMs();
		enterNow_ = now;
		touchActivity(now);
		if (bursting_ && now - burstLastAt_ > cfg_.burstWindowMs) bursting_ = false;
		// A different action starts: write what the previous one left pending first (reads the editor BEFORE
		// the new action changes it). Deferred scopes of the same gesture merge instead; so does a bulk operation.
		if (watching_) {  // a popup edited the selection since it was last read; whatever starts now may change the selection
			pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kSelection);
			watching_ = false;
		}
		const bool sameGesture = spec.role != Role::Flush && spec.gesture != Gesture::None && spec.gesture == pending_.gesture;
		// A bulk operation's reads (membership, deletions) can be merged across scopes; a pending read of the
		// SELECTION cannot: the selection may change before it is read, so it is written before anything else runs.
		const bool mergeable = sameGesture || (bursting_ && (pending_.reads & reads::kSelection) == 0);
		if (pending_.any() && !mergeable) {
			++stats_.entryFlushes;
			cost.cancel();
			flush(Why::Entry);
		}
		outer_ = h;
		curReads_ = 0;
		originSet_ = false;
		origin_ = CreateOrigin::Placed;
		explicit_.clear();
		candidates_.clear();
		++stats_.scopes;
	} else {
		++stats_.nestedScopes;
	}
	++depth_;
	curReads_ = static_cast<std::uint8_t>(curReads_ | spec.reads);
	if (spec.origin >= 0 && !originSet_) {
		origin_ = static_cast<CreateOrigin>(spec.origin);
		originSet_ = true;
	}
}

void Recorder::leave(Hook /*h*/, std::uint32_t gen) noexcept {
	try {
		if (gen != generation_ || depth_ <= 0) return;  // the session ended or paused under this scope
		ScopedCost cost(stats_.hookCost, leaveCounter_, cfg_.costSampleMask);
		if (--depth_ > 0) return;
		if (state_ != State::Active) {
			explicit_.clear();
			candidates_.clear();
			return;
		}
		endOutermost();
		if (stats_.flushes != 0 && inFlush_) cost.cancel();
	} catch (const std::exception& e) {
		stopRecording("hook exit", e.what());
	} catch (...) {
		stopRecording("hook exit", "unknown exception");
	}
}

bool Recorder::burst(std::uint64_t now) {
	if (now - burstStart_ > cfg_.burstWindowMs) {
		burstStart_ = now;
		burstCount_ = 0;
	}
	return ++burstCount_ > cfg_.burstFlushes;
}

void Recorder::armTimerIfNeeded(std::uint64_t delayMs, std::uint64_t now) {
	if (timerArmed_ && now - timerArmedAt_ > 10'000 + delayMs) timerArmed_ = false;  // the host lost the callback
	if (timerArmed_) return;
	timerArmed_ = true;
	timerArmedAt_ = now;
	if (arm_) arm_(delayMs);
}

void Recorder::endOutermost() {
	const HookSpec& spec = specOf(outer_);
	pending_.reads = static_cast<std::uint8_t>(pending_.reads | curReads_);
	const std::uint64_t now = enterNow_;

	bool doFlush = spec.role == Role::Flush;
	// Only scopes that read no selection can be merged into a bulk read (see enter()).
	if (doFlush && (pending_.reads & reads::kSelection) == 0 && burst(now)) {
		doFlush = false;
		bursting_ = true;
		burstLastAt_ = now;
		++stats_.burstDeferred;
	}
	if (doFlush) {
		flushOrigin_ = originSet_ ? origin_ : CreateOrigin::Placed;
		flush(Why::Scope);
		flushOrigin_ = CreateOrigin::Placed;
		return;
	}

	// Deferred: nothing is read now. Objects this scope noted cannot be kept (they may be freed before the
	// timer fires), so the later read finds them by comparing the editor's list with the registry.
	++stats_.deferredScopes;
	if (!explicit_.empty() || !candidates_.empty()) pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kMembership);
	explicit_.clear();
	candidates_.clear();
	if (spec.role != Role::Flush) pending_.gesture = spec.gesture;
	else pending_.gesture = Gesture::None;
	settleDeadline_ = now + cfg_.settleMs;
	if (spec.role == Role::Watch) {
		watching_ = true;
		watchUntil_ = now + cfg_.watchMs;
	}
	armTimerIfNeeded(cfg_.settleMs, now);
}

void Recorder::noteTouched(Handle h) noexcept {
	if (state_ != State::Active || h == 0 || inFlush_) return;
	try {
		if (depth_ > 0) {
			explicit_.push_back(h);
		} else {  // outside any scope nothing may be kept: look for it with the membership scan a moment later
			pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kMembership);
			const std::uint64_t now = clock_.steadyMs();
			settleDeadline_ = now + cfg_.settleMs;
			armTimerIfNeeded(cfg_.settleMs, now);
		}
	} catch (const std::exception& e) {
		stopRecording("noteTouched", e.what());
	} catch (...) {
		stopRecording("noteTouched", "unknown exception");
	}
}

void Recorder::noteCandidate(Handle h) noexcept {
	if (state_ != State::Active || depth_ == 0 || h == 0 || inFlush_) return;
	try {
		candidates_.push_back(h);
	} catch (const std::exception& e) {
		stopRecording("noteCandidate", e.what());
	} catch (...) {
		stopRecording("noteCandidate", "unknown exception");
	}
}

void Recorder::noteDeleting(Handle h) noexcept {
	if (state_ != State::Active || h == 0 || inFlush_) return;
	try {
		const ObjectId rid = registry_.erase(h);
		if (rid != 0) {
			pending_.gone.push_back(rid);
			++stats_.deletedNoted;
		}
		if (depth_ > 0) {
			if (!explicit_.empty()) std::erase(explicit_, h);
			if (!candidates_.empty()) std::erase(candidates_, h);
		} else if (rid != 0) {
			const std::uint64_t now = clock_.steadyMs();
			settleDeadline_ = now + cfg_.settleMs;
			armTimerIfNeeded(cfg_.settleMs, now);
		}
	} catch (const std::exception& e) {
		stopRecording("noteDeleting", e.what());
	} catch (...) {
		stopRecording("noteDeleting", "unknown exception");
	}
}

void Recorder::beforeSelectionChange() noexcept {
	if (state_ != State::Active || depth_ > 0 || inFlush_) return;
	if (!pending_.any() && !watching_) return;
	try {
		if (watching_) {  // a popup that edits the selected objects was opened; it is closed by the time the selection changes
			pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kSelection);
			watching_ = false;
		}
		++stats_.boundaryFlushes;
		flush(Why::Boundary);
	} catch (const std::exception& e) {
		stopRecording("selection boundary", e.what());
	} catch (...) {
		stopRecording("selection boundary", "unknown exception");
	}
}

void Recorder::poll() noexcept {
	try {
		timerArmed_ = false;
		if (state_ != State::Active || depth_ > 0 || inFlush_) return;
		const std::uint64_t now = clock_.steadyMs();
		bool flushed = false;
		if (pending_.any() || needResync_) {
			if (now < settleDeadline_) {  // the gesture is still going: come back when it has been quiet long enough
				armTimerIfNeeded(settleDeadline_ - now, now);
				return;
			}
			flushed = true;
			if (flush(Why::Timer)) lastActivity_ = now;
		}
		if (watching_) {
			if (now >= watchUntil_) {
				watching_ = false;
			} else {
				if (!flushed && model_.selectedCount() <= cfg_.watchMaxSelection) {
					++stats_.watchPolls;
					pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kSelection);
					if (flush(Why::Watch)) {
						watchUntil_ = now + cfg_.watchMs;
						lastActivity_ = now;
					}
				}
				armTimerIfNeeded(cfg_.watchPollMs, now);
			}
		}
	} catch (const std::exception& e) {
		stopRecording("poll", e.what());
	} catch (...) {
		stopRecording("poll", "unknown exception");
	}
}

// ---------------------------------------------------------------------------------------------
// activity / idle
// ---------------------------------------------------------------------------------------------

void Recorder::touchActivity(std::uint64_t now) {
	if (state_ == State::Active && now - lastActivity_ > cfg_.idleMs) markIdleGap(now);
	lastActivity_ = now;
}

void Recorder::markIdleGap(std::uint64_t now) {
	// What an earlier action left pending belongs BEFORE the gap.
	if (pending_.any()) flush(Why::Boundary, lastActivity_);
	if (state_ != State::Active) return;
	const std::uint64_t gap = now - lastActivity_;
	if (!sendControl(Message{msg::Pause{lastActivity_, clock_.wallUnixMs() - static_cast<std::int64_t>(gap), PauseReason::Idle}})) return;
	sendControl(Message{msg::Resume{now, clock_.wallUnixMs()}});
	++stats_.idleGaps;
}

// ---------------------------------------------------------------------------------------------
// reading the editor and sending what changed
// ---------------------------------------------------------------------------------------------

bool Recorder::sendControl(Message&& m) {
	if (sink_.push(std::move(m), false)) return true;
	stopRecording("send", "the writer thread is not accepting messages");
	return false;
}

bool Recorder::send(msg::Edit&& e, bool droppable) {
	const bool resyncBatch = e.present.has_value();
	if (sink_.push(Message{std::move(e)}, droppable)) {
		if (resyncBatch) needResync_ = false;
		return true;
	}
	++stats_.droppedMessages;
	if (!sink_.healthy()) {
		stopRecording("send", "the writer thread stopped");
		return false;
	}
	// The writer is overloaded and refused this edit. Forget what was sent: the next read starts over with
	// every object and the complete membership list, so the log catches up without a gap in its final state.
	needResync_ = true;
	registry_.invalidateHashes();
	settingsHashValid_ = false;
	pending_.reads = static_cast<std::uint8_t>(pending_.reads | reads::kMembership);  // so poll() has something to do
	const std::uint64_t now = clock_.steadyMs();
	settleDeadline_ = now + cfg_.settleMs;
	armTimerIfNeeded(cfg_.settleMs, now);
	return false;
}

void Recorder::observe(Handle h, std::uint64_t identity, CreateOrigin origin, msg::Edit& e) {
	IdRegistry::Entry* ent = registry_.find(h);
	bool fresh = false;
	if (ent == nullptr) {
		ent = &registry_.assign(h, identity);
		fresh = true;
	} else if (ent->identity != identity) {
		// The game freed an object and put a new one at the same address without telling a hook.
		e.gone.push_back(ent->rid);
		ent = &registry_.assign(h, identity);
		fresh = true;
	}
	if (!fresh && ent->readStamp == flushSerial_) return;  // already read by this very flush (an object cannot change meanwhile)
	ent->readStamp = flushSerial_;
	if (!model_.readObject(h, scratch_)) {
		++stats_.readFailures;
		if (fresh) registry_.erase(h);
		return;
	}
	++stats_.objectsRead;
	const std::uint64_t hash = hashBytes(scratch_);
	if (!fresh && ent->hashValid && ent->sentHash == hash) {
		++stats_.objectsUnchanged;
		return;
	}
	auto parsed = parseObjectString(scratch_);
	if (!parsed) {
		++stats_.parseFailures;
		if (fresh) registry_.erase(h);
		return;
	}
	msg::Observed o;
	o.record = std::move(*parsed);
	o.record.rid = ent->rid;
	o.origin = origin;
	ent->sentHash = hash;
	ent->hashValid = true;
	e.observed.push_back(std::move(o));
	++stats_.objectsSent;
}

void Recorder::scanMembership(msg::Edit& e, bool all) {
	++stats_.membershipScans;
	registry_.beginScan();
	scan_.clear();
	model_.forEachObject([&](Handle h, std::uint64_t id) {
		IdRegistry::Entry* ent = registry_.find(h);
		bool fresh = false;
		if (ent == nullptr) {
			ent = &registry_.assign(h, id);
			fresh = true;
		} else if (ent->identity != id) {
			e.gone.push_back(ent->rid);
			ent = &registry_.assign(h, id);
			fresh = true;
		}
		registry_.markSeen(*ent);
		if (fresh) ++stats_.membershipNew;
		if (fresh || all) scan_.push_back({h, id});
	});
	std::vector<ObjectId> gone = registry_.takeUnseen();
	stats_.membershipGone += gone.size();
	e.gone.insert(e.gone.end(), gone.begin(), gone.end());
}

void Recorder::buildEdit(msg::Edit& e, const Wants& w) {
	if (w.undo) e.undoSteps = 1;
	if (w.redo) e.redoSteps = 1;
	const CreateOrigin origin = flushOrigin_;

	// Objects the hooks handed over (arguments / results of the game functions that ran in this scope). They go
	// first: reading them registers them, and the count check below needs a registry that is up to date.
	if (!explicit_.empty()) {
		std::sort(explicit_.begin(), explicit_.end());
		explicit_.erase(std::unique(explicit_.begin(), explicit_.end()), explicit_.end());
		for (Handle h : explicit_) observe(h, model_.identityOf(h), origin, e);
	}

	// The membership scan compares the editor's WHOLE object list with the registry: O(level), the one read
	// whose cost grows with the size of the level. Its job is to find creations and deletions the hooks did not
	// report, so it is skipped when there is nothing to find as far as a count can tell: the registry already
	// holds exactly as many objects as the editor (the hooks reported every creation and deletion of the action).
	// It always runs for an all-object pass, and for undo/redo (the candidates need the editor's list to tell
	// which of them are still alive). What a coincidence could hide - an unreported creation and an unreported
	// deletion in ONE action cancelling out in the count - is repaired by the next thorough pass (editor save,
	// end of session), which never skips the scan.
	bool scanned = false;
	if (w.all || (w.membership && (!candidates_.empty() || model_.objectCount() != registry_.size()))) {
		scanMembership(e, w.all);
		scanned = true;
		for (const Seen& s : scan_) observe(s.h, s.identity, origin, e);
		if (w.all) stats_.thoroughObjectsRead += scan_.size();
	} else if (w.membership) {
		++stats_.membershipSkipped;
	}
	// Objects an undo/redo may have touched: read only the ones the scan saw in the editor's list.
	if (!candidates_.empty() && scanned && !w.all) {
		std::sort(candidates_.begin(), candidates_.end());
		candidates_.erase(std::unique(candidates_.begin(), candidates_.end()), candidates_.end());
		for (Handle h : candidates_) {
			IdRegistry::Entry* ent = registry_.find(h);
			if (ent == nullptr || !registry_.isSeen(*ent)) continue;
			observe(h, ent->identity, origin, e);
		}
	}
	// The selection (a deferred gesture, a button that acts on it, a popup that edits it).
	if (w.selection && !w.all) {
		sel_.clear();
		model_.forEachSelected([&](Handle h, std::uint64_t id) { sel_.push_back({h, id}); });
		for (const Seen& s : sel_) {
			const IdRegistry::Entry* ent = registry_.find(s.h);
			if (ent == nullptr || ent->identity != s.identity) ++stats_.unknownInSelection;
			observe(s.h, s.identity, origin, e);
		}
	}
	if (w.settings) {
		std::string text;
		if (model_.readSettings(text)) {
			const std::uint64_t hash = hashBytes(text);
			if (!settingsHashValid_ || hash != settingsHash_) {
				e.settings = parseSettingsString(text);
				settingsHash_ = hash;
				settingsHashValid_ = true;
			}
		}
	}
	if (w.present) {
		std::vector<ObjectId> present;
		present.reserve(registry_.size());
		registry_.forEach([&](Handle, const IdRegistry::Entry& ent) { present.push_back(ent.rid); });
		e.present = std::move(present);
	}
}

bool Recorder::flush(Why why, std::optional<std::uint64_t> at) {
	if (!sessionOpen() || inFlush_) return false;
	inFlush_ = true;
	struct Guard {
		bool& f;
		~Guard() { f = false; }
	} guard{inFlush_};
	const auto t0 = std::chrono::steady_clock::now();
	++stats_.flushes;
	++flushSerial_;
	switch (why) {
		case Why::Timer: ++stats_.timerFlushes; break;
		default: break;
	}

	Wants w;
	w.selection = (pending_.reads & reads::kSelection) != 0;
	w.membership = (pending_.reads & reads::kMembership) != 0;
	w.settings = (pending_.reads & reads::kSettings) != 0;
	w.undo = (pending_.reads & reads::kUndo) != 0;
	w.redo = (pending_.reads & reads::kRedo) != 0;
	if (needResync_) {
		w.all = w.membership = w.settings = true;
		w.present = true;
		++stats_.resyncs;
	}

	msg::Edit e;
	e.at = at.value_or(clock_.steadyMs());
	e.gone = std::move(pending_.gone);
	pending_.clear();
	bursting_ = false;
	buildEdit(e, w);
	explicit_.clear();
	candidates_.clear();

	std::sort(e.gone.begin(), e.gone.end());
	e.gone.erase(std::unique(e.gone.begin(), e.gone.end()), e.gone.end());

	const bool nonEmpty = !e.observed.empty() || !e.gone.empty() || e.undoSteps != 0 || e.redoSteps != 0 || e.settings.has_value() || e.present.has_value();
	if (!nonEmpty) {
		++stats_.emptyFlushes;
		stats_.flushCost.add(nsSince(t0));
		return false;
	}
	e.action = ++actionCounter_;
	e.thorough = w.all;
	const bool sent = send(std::move(e), !w.all);
	stats_.flushCost.add(nsSince(t0));
	return sent;
}

bool Recorder::thoroughPass(Why why) {
	if (!sessionOpen() || inFlush_) return false;
	const auto t0 = std::chrono::steady_clock::now();
	inFlush_ = true;
	struct Guard {
		bool& f;
		~Guard() { f = false; }
	} guard{inFlush_};
	++stats_.thoroughPasses;
	++flushSerial_;
	(void)why;

	Wants w;
	w.all = w.membership = w.settings = true;
	w.present = needResync_;
	const bool wasResync = needResync_;
	if (wasResync) ++stats_.resyncs;

	msg::Edit e;
	e.at = clock_.steadyMs();
	e.gone = std::move(pending_.gone);
	pending_.clear();
	bursting_ = false;
	buildEdit(e, w);
	explicit_.clear();
	candidates_.clear();
	std::sort(e.gone.begin(), e.gone.end());
	e.gone.erase(std::unique(e.gone.begin(), e.gone.end()), e.gone.end());

	if (!wasResync) stats_.thoroughFound += e.observed.size() + e.gone.size();
	const bool nonEmpty = !e.observed.empty() || !e.gone.empty() || e.settings.has_value() || e.present.has_value();
	bool sent = false;
	if (nonEmpty) {
		e.action = ++actionCounter_;
		e.thorough = true;
		sent = send(std::move(e), false);
	}
	stats_.thoroughCost.add(nsSince(t0));
	return sent;
}

} // namespace ltl::rec

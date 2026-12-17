// Pure logic: append-only .gdtl writer. No GD headers.
//
// Threading: a Writer is single-threaded. Phase 2 owns it on the background writer thread; the
// editor thread never touches it. Destroying a Writer without close() leaves a file that the
// reader recovers (exactly like a crash); close() writes the index + footer.
#pragma once
#include <memory>
#include <optional>
#include "core/gdtl/codec.hpp"
#include "core/gdtl/format.hpp"
#include "core/gdtl/index.hpp"
#include "core/gdtl/io.hpp"
#include "core/gdtl/model.hpp"
#include "core/gdtl/reader.hpp"

namespace ltl::gdtl {

struct WriterOptions {
	std::size_t maxEventsPerChunk = 4096;       // an event chunk is closed after this many events...
	std::size_t maxChunkRawBytes = 256 * 1024;  // ...or this many uncompressed bytes
	Codec codec = Codec::Lz4Block;              // chunks fall back to Stored when compression does not pay
	bool syncOnClose = true;                    // close() makes the finished file durable (IFile::sync), not just handed to the OS
};

// How far flush() pushes the data: to the operating system (survives the process dying, what a crash of the
// game needs) or onto the device (survives power loss too; slower, so the recorder does it on its autosave).
enum class Durability { Os, Device };

struct WriterStats {
	std::uint64_t events = 0;             // events appended through this Writer
	std::uint64_t keyframes = 0;
	std::uint64_t chunks = 0;             // data chunks written (not the index)
	std::uint64_t rawBytes = 0;           // uncompressed payload bytes of those chunks
	std::uint64_t storedBytes = 0;        // payload bytes as stored
	std::uint64_t clampedTimestamps = 0;  // events whose time went backwards and was raised
};

class Writer {
public:
	// Starts a new file (an existing file is truncated). `header` supplies the identity fields.
	static Result<std::unique_ptr<Writer>> create(std::unique_ptr<IFile> file, const HeaderInfo& header,
		const WriterOptions& opt = {});
	// Continues an existing recording: opens it with the Reader (rebuilding the index if the file was
	// not closed cleanly), drops a torn tail and the old index + footer, and appends from there.
	// The next event must be a SessionStart.
	static Result<std::unique_ptr<Writer>> openForAppend(std::unique_ptr<IFile> file, const WriterOptions& opt = {},
		OpenReport* report = nullptr);

	// A SessionStart event begins a new session (the event chunk is closed first, so no chunk ever
	// spans two sessions). Any other event needs an open session. Times are ms since the session
	// start and must not decrease inside a session: a smaller time is raised to the previous one and
	// counted in stats().clampedTimestamps.
	Result<void> appendEvent(const Event& e);

	// A full snapshot at time `t` of the current session. The open event chunk is closed first, so
	// a keyframe always sits between two event chunks: it reflects every event written before it.
	Result<void> appendKeyframe(TimeMs t, KeyframeReason reason, const Snapshot& snapshot);

	// Appends a Meta chunk; its tags override earlier values for the same tag (rename, fingerprint...).
	Result<void> appendMeta(const MetaTags& tags);

	// Writes the open event chunk and flushes the file (autosave). The footer is NOT written, so a
	// crash after flush() loses nothing that was flushed.
	Result<void> flush(Durability how = Durability::Os);

	// Crash recovery for a file opened with openForAppend(): if its last session has no SessionEnd (the game
	// or the mod died mid-session), appends one at the last time the session reached, with reason Recovered
	// and the wall clock estimated as start + duration, and writes it out. Returns whether one was written.
	// Call it before the SessionStart of the next session.
	Result<bool> closeDanglingSession();

	// flush() + index chunk + footer. Idempotent. The file is complete and opens on the fast path.
	Result<void> close();

	const WriterStats& stats() const { return stats_; }
	bool isClosed() const { return closed_; }
	// Chunks written so far (events still buffered in the open chunk are not included).
	const Index& index() const { return builder_.index(); }
	std::uint64_t totalEvents() const { return totalEvents_; }
	// Sessions in the file so far (the one being written included). The next SessionStart gets this number.
	std::uint32_t sessionCount() const { return sessionCount_; }

private:
	Writer(std::unique_ptr<IFile> f, const WriterOptions& o) : file_(std::move(f)), opt_(o) {}
	Result<void> ready() const;
	Result<void> flushEventChunk();
	Result<ChunkInfo> emitChunk(ChunkType type, std::uint32_t session, std::uint32_t count, TimeMs tStart, TimeMs tEnd,
		std::uint64_t firstSeq, ByteSpan raw);

	std::unique_ptr<IFile> file_;
	WriterOptions opt_;
	std::optional<Error> failed_;  // sticky: after an I/O error every call returns it
	bool closed_ = false;
	std::uint64_t endOffset_ = 0;
	IndexBuilder builder_;
	WriterStats stats_;

	bool sessionOpen_ = false;
	std::uint32_t sessionCount_ = 0;  // sessions in the file so far
	std::uint32_t curSession_ = 0;
	TimeMs lastT_ = 0;
	std::uint64_t totalEvents_ = 0;

	ByteWriter pending_;  // the open event chunk (uncompressed)
	ByteWriter scratch_;  // payload of the event being appended
	std::uint32_t pendingCount_ = 0;
	std::uint32_t pendingSession_ = 0;
	TimeMs pendingStart_ = 0, pendingPrevT_ = 0;
	std::uint64_t pendingFirstSeq_ = 0;
};

} // namespace ltl::gdtl

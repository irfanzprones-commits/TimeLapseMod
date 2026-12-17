// Pure logic: .gdtl reader. Opens through the footer + index when they are intact; otherwise
// rebuilds the index by scanning the chunks and drops a torn or corrupt tail. No GD headers.
// open(IFile&) does not own the file (the caller keeps it alive for as long as the Reader is used);
// open(std::unique_ptr<IFile>) takes ownership. A Reader is not thread-safe.
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "core/gdtl/codec.hpp"
#include "core/gdtl/format.hpp"
#include "core/gdtl/index.hpp"
#include "core/gdtl/io.hpp"
#include "core/gdtl/model.hpp"

namespace ltl::gdtl {

struct ReaderOptions {
	bool forceRebuild = false;  // ignore the footer and index; scan the chunks (tests, repair tools)
	std::size_t maxChunkRawSize = kMaxChunkRawSize;
};

struct OpenReport {
	bool usedFooter = false;      // the footer and index were intact (fast path)
	bool recovered = false;       // the index was rebuilt by scanning the chunks
	std::string reason;           // why the fast path was not used
	std::uint64_t fileSize = 0;
	std::uint64_t validEnd = 0;   // end of the last valid data chunk = where a writer appends
	std::uint64_t discardedBytes = 0;  // recovered only: bytes after validEnd (torn tail, old/damaged index + footer)
	std::uint32_t skippedMetaChunks = 0;  // Meta chunks that could not be read and were ignored
};

class Reader {
public:
	static Result<Reader> open(IFile& file, const ReaderOptions& opt = {});
	// The Reader owns the file: use this for a Reader that outlives the scope that opened the file.
	static Result<Reader> open(std::unique_ptr<IFile> file, const ReaderOptions& opt = {});

	const HeaderInfo& header() const { return header_; }
	std::uint32_t headerSize() const { return headerSize_; }
	// Header tags overlaid with every Meta chunk (later chunks win).
	const MetaTags& tags() const { return tags_; }
	// Fingerprint at the last save: the kFingerprint tag if present, else the header's.
	Fingerprint fingerprint() const;
	const Index& index() const { return index_; }
	const OpenReport& report() const { return report_; }
	// Indices into index().chunks of the Keyframe chunks, in file order.
	const std::vector<std::uint32_t>& keyframeChunks() const { return keyframes_; }

	// Verified (header + CRC) and decompressed payload of a chunk.
	Result<Bytes> readChunkPayload(std::size_t chunk) const;
	// skipUnknown drops UnknownEvent entries (their timing is still honoured by the neighbours).
	Result<std::vector<Event>> readEvents(std::size_t chunk, bool skipUnknown = false) const;
	Result<Keyframe> readKeyframe(std::size_t chunk) const;
	// Why the keyframe was written (the first byte of its payload), without decoding its object table: one chunk read.
	// A replay learns from it whether a session starts with a keyframe, and it has to ask for every session it opens.
	Result<KeyframeReason> readKeyframeReason(std::size_t chunk) const;

	// Chunk index of the last keyframe at or before (session, t), if any.
	std::optional<std::size_t> findKeyframe(std::uint32_t session, TimeMs t) const;

	// Calls fn for each event of chunks [firstChunk, endChunk) in file order (non-event chunks are
	// skipped). fn returns false to stop early.
	Result<void> forEachEvent(std::size_t firstChunk, std::size_t endChunk,
		const std::function<bool(const Event&, std::uint32_t session)>& fn, bool skipUnknown = true) const;

	// Reads and checks every chunk (CRC, decompression, decoding). Returns the first problem.
	Result<void> verify() const;

private:
	Reader() = default;
	Result<void> loadFromFooter();
	Result<void> rebuild(std::string why);
	Result<void> loadMeta();
	void indexKeyframes();

	std::unique_ptr<IFile> owned_;  // set by the owning overload; file_ points at it
	IFile* file_ = nullptr;
	ReaderOptions opt_;
	HeaderInfo header_;
	std::uint32_t headerSize_ = 0;
	MetaTags tags_;
	Index index_;
	OpenReport report_;
	std::vector<std::uint32_t> keyframes_;
};

} // namespace ltl::gdtl

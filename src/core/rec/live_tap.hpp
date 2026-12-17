// Pure logic: a way for a viewer to watch a recording AS IT IS WRITTEN (design sec. 6.7, live mode) without touching the
// file the writer owns. The pipeline (writer thread) calls the tap right after it appended something, in the order
// the file has it. A tap must be quick and must not throw: if it does, the pipeline drops it and carries on recording.
// No GD headers.
#pragma once
#include <cstdint>
#include <memory>
#include "core/gdtl/model.hpp"

namespace ltl::rec {

struct LiveAttach {
	bool sessionOpen = false;                       // a session is being recorded right now
	std::uint32_t session = 0;                      // its number in the file
	std::uint64_t sessionEvents = 0;                // events of it already written (the pipeline flushed them to the file before attaching)
	gdtl::TimeMs t = 0;                             // time of the last thing written
	std::shared_ptr<const gdtl::Snapshot> state;    // the level at this point (what a replay of everything before gives): a keyframe for the viewer
};

class ILiveTap {
public:
	virtual ~ILiveTap() = default;
	virtual void onAttach(const LiveAttach& a) = 0;
	// A session begins; `ordinal` is its number in the file. Its SessionStart event follows through onEvent().
	virtual void onSession(std::uint32_t ordinal) = 0;
	virtual void onEvent(const gdtl::Event& e) = 0;
	virtual void onKeyframe(gdtl::TimeMs t, gdtl::KeyframeReason reason, std::shared_ptr<const gdtl::Snapshot> snapshot) = 0;
	// The recording of this session is over: the file was closed, or recording stopped because of an error.
	virtual void onEnd(bool failed) = 0;
};

} // namespace ltl::rec

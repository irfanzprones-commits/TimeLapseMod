// Pure logic: the REC indicator of the viewer. The host reads the recorder's state a few times per second and hands it over as
// plain data (RecStatus); this turns it into what is shown. No GD headers.
#pragma once
#include <cstdint>
#include <string>

namespace ltl::ui {

struct RecStatus {
	enum class State : std::uint8_t { NoSession, Active, Paused, Stopped };
	State state = State::NoSession;
	bool writerHealthy = true;            // the writer thread is running and has not latched a failure
	std::uint64_t droppedMessages = 0;    // edits the writer queue refused (the recorder resynchronised)
	std::uint64_t sessionMs = 0;          // how long this editor session has been recording
	std::string error;                    // why the recorder stopped, when it did
};

struct RecView {
	enum class Kind : std::uint8_t { Off, Recording, Paused, Problem };
	Kind kind = Kind::Off;
	std::string text;     // "REC 12:34", "PAUSED", "REC OFF", "NOT REC"
	bool dotOn = false;   // the dot is lit (blinks once a second while recording)
	std::string tooltip;  // a longer explanation; empty when there is nothing to add
};

// `nowMs` is any monotonic clock; it only drives the blink (lit for the first 600 ms of every second while recording).
RecView recView(const RecStatus& s, double nowMs);

} // namespace ltl::ui

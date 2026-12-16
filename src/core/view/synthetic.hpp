// Pure logic: a synthetic recording, "a level of N objects and then a stream of edits", written with the real Writer into memory.
// It is not test code: the replay layer's in-game self-test (the hidden setting `p5-selftest`) plays one of these to see what
// 50,000 real sprites cost on the player's machine, and tests/bench/bench_view.cpp uses the same generator, so the number measured
// here and the one logged in the game describe the same workload. No GD headers.
//
// What the edits are: most are moves of a few objects, then placements, a few large pastes, deletes and colour changes; with
// `selectAllMoves` now and then every object moves at once (the worst single event for the viewer). Positions follow a level's
// layout: `rows` objects per column (seven by default), columns 30 units apart, so a level of 50,000 objects is a strip of about
// 210,000 units; with 200 rows it is a dense block of about 7,500 x 6,000 units (every 30 x 30 square filled: the worst case for
// the number of sprites in view).
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include "core/gdtl/io.hpp"
#include "core/result.hpp"

namespace ltl::view::synthetic {

struct Spec {
	std::size_t objects = 50000;        // in the level when the recording starts
	std::uint32_t events = 3000;        // edits after that
	std::uint32_t keyframeEvery = 1000; // a keyframe every this many events (like the recorder's interval keyframes)
	std::uint64_t seed = 1;
	bool selectAllMoves = true;         // now and then every object moves at once
	bool pastes = true;                 // and large pastes (200 - 2000 objects)
	std::uint32_t selectAllAt = 0;      // the 1-based index of an edit at which every object moves (0: only by chance, see selectAllMoves)
	std::uint32_t rows = 7;             // objects per column of the starting level (at least 1)
};

struct Made {
	std::shared_ptr<gdtl::MemoryFileState> file;  // the whole recording file
	std::uint64_t events = 0;
	std::uint64_t keyframes = 0;
	std::uint64_t bytes = 0;
	std::size_t objectsAtEnd = 0;
};

Result<Made> generate(const Spec& spec);

} // namespace ltl::view::synthetic

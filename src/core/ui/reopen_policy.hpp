// When the viewer may open the recording again, and when the live view has to give up (Phase 7).
//
// The viewer opens the recording again when the player asks (Reload) and, by itself, when what it shows has gone out of date: the live
// feed it was given overflowed its memory limit, or another session began (the "stale" case of live_follow.hpp). The second kind can
// loop: a level so big that its first snapshot is over the limit goes stale at the first edit after every opening. This class is the
// guard against that, kept apart from the game so that it can be tested:
//   * an open does not begin sooner than minGapMs after the previous one began (a reload that comes sooner waits for it);
//   * when the viewer's own reopenings come maxAutomatic times within windowMs, the live view gives up for good (until the policy is
//     made again, which the glue does with every editor session): from then on the recording is opened as it is, not live.
// Reopenings the player asked for are not counted: they are a human's pace.
#pragma once
#include <cstddef>
#include <vector>

namespace ltl::ui {

class ReopenPolicy {
public:
	struct Config {
		double minGapMs = 1500.0;      // an open waits until this long after the previous one began
		double windowMs = 90000.0;     // the viewer's own reopenings are counted over this long ...
		std::size_t maxAutomatic = 3;  // ... and this many of them make the live view give up
	};
	// (two constructors rather than a defaulted argument: a nested struct with default member initializers cannot be used as a default
	// argument inside its own enclosing class)
	ReopenPolicy() : cfg_() {}
	explicit ReopenPolicy(Config cfg) : cfg_(cfg) {}

	// May an open that is waiting begin at `nowMs`? (A clock that went backwards does not hold it up for ever.)
	bool ready(double nowMs) const noexcept;

	struct Begin {
		bool live = true;         // the live view may be used for this open
		bool justGaveUp = false;  // this open is the one that made it give up (say so once)
	};
	// An open begins at `nowMs`. `automatic`: the viewer asked for it itself because what it showed went out of date.
	Begin begin(double nowMs, bool automatic);

	bool gaveUp() const noexcept { return gaveUp_; }
	const Config& config() const noexcept { return cfg_; }

private:
	Config cfg_;
	double lastMs_ = -1e18;       // when the previous open began
	std::vector<double> autos_;   // when the latest automatic ones began (within windowMs of the latest)
	bool gaveUp_ = false;
};

} // namespace ltl::ui

#include "core/ui/rec_indicator.hpp"

#include <cmath>

#include "core/ui/format.hpp"

namespace ltl::ui {

RecView recView(const RecStatus& s, double nowMs) {
	RecView v;
	const bool problem = s.state == RecStatus::State::Stopped || (s.state != RecStatus::State::NoSession && !s.writerHealthy);
	if (problem) {
		v.kind = RecView::Kind::Problem;
		v.text = "REC OFF";
		v.dotOn = true;
		v.tooltip = s.error.empty() ? std::string("Recording stopped; this editor session is no longer being recorded.")
		                            : "Recording stopped: " + ellipsize(s.error, 120);
		return v;
	}
	switch (s.state) {
		case RecStatus::State::NoSession:
			v.kind = RecView::Kind::Off;
			v.text = "NOT REC";
			v.tooltip = "No editor session is being recorded.";
			break;
		case RecStatus::State::Paused:
			v.kind = RecView::Kind::Paused;
			v.text = "PAUSED";
			v.dotOn = true;
			v.tooltip = "Recording is paused (playtest or manual pause).";
			break;
		case RecStatus::State::Active: {
			v.kind = RecView::Kind::Recording;
			v.text = "REC " + formatClock(s.sessionMs);
			const double phase = std::isfinite(nowMs) ? std::fmod(std::fabs(nowMs), 1000.0) : 0.0;
			v.dotOn = phase < 600.0;
			if (s.droppedMessages > 0)
				v.tooltip = "Recording. The writer was overloaded and refused " + std::to_string(s.droppedMessages) +
				            " edits; the recorder caught up with a full pass.";
			break;
		}
		case RecStatus::State::Stopped: break;  // handled above
	}
	return v;
}

} // namespace ltl::ui

// Phase 6c: the arithmetic of the separate window, with no operating-system and no GD code, so that all of it can be tested.
//
// The separate window shows a picture the game rendered off screen (the viewer: the replay and its controls, laid out for a
// screen as big as the game's own). The picture is a block of pixels in the order OpenGL's glReadPixels gives them and a
// bottom-up Windows DIB wants them: bytes B, G, R, A per pixel, the BOTTOM row first. Nothing here depends on that order except
// the helpers that say so.
//
//   * reduceFactor / reducedSize / reduceBgra  make the picture smaller by a whole factor before it is handed to the window, so
//     that a big game window costs the editor little (the picture is up to 2277 x 1280 pixels at the game's default texture
//     quality, 11 MB; the window shows it at about a third of that);
//   * fitInside / clientToPicture / defaultClientSize  say where the picture sits in the window (centred, aspect ratio kept)
//     and which point of the picture a point of the window is;
//   * RefreshPolicy  decides when the picture is drawn again: only while something moves, and not more often than what a draw
//     costs allows.
#pragma once
#include <cstdint>

namespace ltl::ui {

struct PixelSize {
	int w = 0, h = 0;
	bool empty() const { return w <= 0 || h <= 0; }
	bool operator==(const PixelSize&) const = default;
};

// ---- making the picture smaller ------------------------------------------------------------------------------------

// The smallest whole number by which `srcWidth` divided (rounded down) is `maxWidth` or less (1 when it already fits, and for
// sizes that are not positive).
int reduceFactor(int srcWidth, int maxWidth);

// Each side divided by the factor, rounded down. Empty when the factor is below 1 or the picture is smaller than the factor on
// a side (the caller then has nothing to show).
PixelSize reducedSize(PixelSize src, int factor);

// Every output pixel is the average of the factor x factor source pixels it covers, each of the four bytes on its own, rounded
// to the nearest. Rows are tightly packed (a row is width * 4 bytes). `dst` holds reducedSize(srcSize, factor) pixels; columns
// and rows beyond the last whole block are not used. Factor 1 copies. Does nothing when the reduced size is empty.
void reduceBgra(const std::uint8_t* src, PixelSize srcSize, int factor, std::uint8_t* dst);

// ---- where the picture is in the window -----------------------------------------------------------------------------

// Pixels of the window's client area, y DOWN (as Windows has it).
struct ClientRect {
	double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
	bool empty() const { return !(w > 0.0 && h > 0.0); }
};

// The largest rectangle with the picture's aspect ratio that fits the client area, centred: the rest are bars. When either
// size is empty the result is all zero (empty, with no stray offset and never NaN).
ClientRect fitInside(PixelSize picture, PixelSize client);

// A point of the picture as a fraction of it: (0, 0) is its bottom left corner, (1, 1) its top right (y UP, as the viewer's
// screen has it). A point in a bar, or outside the client area, gives a fraction outside 0..1. (0, 0) when a size is empty.
struct Fraction {
	double x = 0.0, y = 0.0;
};
Fraction clientToPicture(PixelSize picture, PixelSize client, double clientX, double clientY);

// The client area the window opens with: the picture at its own size, made bigger (the same shape) when that is narrower than
// `minWidth`.
PixelSize defaultClientSize(PixelSize picture, int minWidth);

// ---- when to draw -----------------------------------------------------------------------------------------------------

// The picture is drawn again only while something moves, and the time between two draws grows with what a draw costs, so that
// the editor keeps its frame rate whatever the size of the game window. "Something moves" = playing, or an activity() in the
// last `settleMs` (input, a change of the viewer, the replay's picture changing; the tail lets the camera ease to a stop and
// shows the last state), or a window that has no picture yet (invalidate()).
class RefreshPolicy {
public:
	struct Config {
		double minIntervalMs = 33.0;    // about 30 pictures a second at most
		double maxIntervalMs = 250.0;   // however slow a draw is, at least 4 a second while something moves
		double costShare = 0.25;        // a draw may take this share of the time between two draws
		double settleMs = 500.0;        // how long after the last activity the picture is still drawn
		double smoothing = 0.2;         // weight of the newest cost in the running figure
	};
	RefreshPolicy() = default;
	explicit RefreshPolicy(const Config& c) : cfg_(c), intervalMs_(c.minIntervalMs) {}

	void activity(double nowMs);       // something changed
	void setPlaying(bool on) { playing_ = on; }
	void invalidate() { forced_ = true; }  // draw at the next chance, moving or not

	bool moving(double nowMs) const;   // playing, or recent activity, or forced
	bool due(double nowMs) const;      // moving, and the interval since the last draw has passed
	void drawn(double nowMs, double costMs);  // a draw ended; it took costMs

	double intervalMs() const { return intervalMs_; }
	double costMs() const { return costMs_; }

private:
	Config cfg_;
	double intervalMs_ = 33.0;
	double costMs_ = 0.0;
	double lastDrawMs_ = -1e18;
	double activeUntilMs_ = -1e18;
	bool playing_ = false;
	bool forced_ = false;
	bool haveCost_ = false;
};

} // namespace ltl::ui

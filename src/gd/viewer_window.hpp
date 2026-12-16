// Phase 6c: the operating-system window of the separate viewer. EXPERIMENTAL, off by default (the mod's "Separate window" setting).
//
// What it is: a plain Win32 window of its own (no OpenGL context, no GLFW) that shows a picture the controller hands it: bytes
// B, G, R, A per pixel, bottom row first (what glReadPixels gives and a bottom-up DIB wants), drawn with GDI. It turns the
// window's mouse messages into WindowEvents with positions as a fraction of the picture, which the controller feeds to the viewer.
// The window does not take the keyboard focus (WS_EX_NOACTIVATE): clicking its controls leaves the editor focused, so the hotkeys
// keep working in the game.
//
// What it is not: it renders nothing and knows nothing of the viewer or the game. The game's window and its OpenGL context are
// never touched. All of it is the main thread's; it names no game class (tools/check_isolation.py).
//
// Moving or resizing the window by its title bar runs Windows' own modal loop, during which the game does not draw. The game's own
// window does the same.
//
// Only built for Windows; elsewhere open() says it cannot.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/ui/window_math.hpp"

namespace ltl::gd {

// One thing that happened in the window, as the viewer wants it.
struct WindowEvent {
	enum class Kind : std::uint8_t {
		Down,        // the primary button went down at (fx, fy)
		Up,          // ... went up
		Move,        // the pointer moved (a run of moves is one)
		Leave,       // the pointer left the window
		Cancel,      // the window lost the pointer while a button was down (another window took the capture)
		Wheel,       // `notches` > 0: the wheel turned away from the user
		OtherDown,   // any other mouse button
		OtherUp,
		Close,       // the user closed the window (it is still there: the owner closes it)
	};
	Kind kind = Kind::Move;
	double fx = 0.0, fy = 0.0;  // where, as a fraction of the picture (0, 0 = bottom left, y up); may lie outside 0..1
	double notches = 0.0;
};

class ViewerWindow {
public:
	// Makes the window and shows it without taking the focus. `picture` is the size of the pixels it will show (it only decides the
	// size the window opens with). nullptr, with the reason in `whyNot`, when it cannot.
	static std::unique_ptr<ViewerWindow> open(const std::string& title, ltl::ui::PixelSize picture, std::string& whyNot);
	~ViewerWindow();
	ViewerWindow(const ViewerWindow&) = delete;
	ViewerWindow& operator=(const ViewerWindow&) = delete;

	bool alive() const;  // the window exists (false once it has been destroyed)

	// Takes this window's messages off the thread's queue (the game's own loop takes them too, whichever comes first) and appends
	// what happened to `out`, oldest first.
	void pump(std::vector<WindowEvent>& out);

	// The pixels to show: the buffer to fill, picture.w * picture.h * 4 bytes (re-sized when the size changed; contents are then
	// black). nullptr when the size is empty or the window is gone.
	std::uint8_t* pixels(ltl::ui::PixelSize picture);
	// Draws the buffer into the window now.
	void present();

	void setTitle(const std::string& title);

	struct Impl;  // opaque; public only so that the window procedure can name it

private:
	explicit ViewerWindow(std::unique_ptr<Impl> impl);
	std::unique_ptr<Impl> m_;
};

} // namespace ltl::gd

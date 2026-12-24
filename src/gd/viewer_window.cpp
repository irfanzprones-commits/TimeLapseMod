#include "gd/viewer_window.hpp"

#include <Geode/platform/cplatform.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>

#ifdef GEODE_IS_WINDOWS
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <windows.h>
#endif

namespace ltl::gd {

#ifdef GEODE_IS_WINDOWS

namespace {

constexpr wchar_t kClassName[] = L"LevelTimelapseViewerWindow";
constexpr int kMinClientW = 320, kMinClientH = 180;  // the smallest the user can make the window
constexpr int kOpenMinWidth = 640;                   // the window opens at least this wide
constexpr std::size_t kMaxQueued = 512;              // moves and wheel turns beyond this wait outside (buttons never do)

// The words of a message parameter (the macros of <windowsx.h>, written out).
unsigned lowWord(LPARAM l) { return static_cast<unsigned>(static_cast<unsigned long long>(l) & 0xFFFFu); }
unsigned highWord(LPARAM l) { return static_cast<unsigned>((static_cast<unsigned long long>(l) >> 16) & 0xFFFFu); }
int signedLow(LPARAM l) { return static_cast<short>(lowWord(l)); }
int signedHigh(LPARAM l) { return static_cast<short>(highWord(l)); }

std::wstring toWide(const std::string& s) {
	if (s.empty()) return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (n <= 0) return {};
	std::wstring w(static_cast<std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
	return w;
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

bool registerClass(std::string& whyNot) {
	static bool done = false;
	if (done) return true;
	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = &windowProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW: that macro is an ANSI string unless UNICODE is defined
	wc.lpszClassName = kClassName;
	if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
		whyNot = "RegisterClassEx failed (error " + std::to_string(GetLastError()) + ")";
		return false;
	}
	done = true;
	return true;
}

} // namespace

struct ViewerWindow::Impl {
	HWND hwnd = nullptr;
	ltl::ui::PixelSize picture;            // the size of `pixels`
	std::vector<std::uint8_t> pixels;
	ltl::ui::PixelSize client;             // the client area
	std::vector<WindowEvent> events;
	bool closeRequested = false;
	bool leftHeld = false;                 // the primary button is down (the window has the capture)
	bool tracking = false;                 // a WM_MOUSELEAVE is armed
	int minOuterW = 0, minOuterH = 0;      // the smallest window, frame included

	LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp);
	void push(const WindowEvent& e);
	WindowEvent at(WindowEvent::Kind kind, int x, int y) const;
	void paintTo(HDC dc);
};

namespace {

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_NCCREATE) {
		const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
	auto* self = reinterpret_cast<ViewerWindow::Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
	try {
		return self->handle(hwnd, msg, wp, lp);
	} catch (...) {  // nothing may be thrown through the system's frames
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
}

} // namespace

void ViewerWindow::Impl::push(const WindowEvent& e) {
	if (e.kind == WindowEvent::Kind::Move && !events.empty() && events.back().kind == WindowEvent::Kind::Move) {
		events.back() = e;  // a run of moves is one
		return;
	}
	const bool droppable = e.kind == WindowEvent::Kind::Move || e.kind == WindowEvent::Kind::Wheel;
	if (droppable && events.size() >= kMaxQueued) return;
	events.push_back(e);
}

WindowEvent ViewerWindow::Impl::at(WindowEvent::Kind kind, int x, int y) const {
	WindowEvent e;
	e.kind = kind;
	const ltl::ui::Fraction f = ltl::ui::clientToPicture(picture, client, x, y);
	e.fx = f.x;
	e.fy = f.y;
	return e;
}

LRESULT ViewerWindow::Impl::handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
	using Kind = WindowEvent::Kind;
	switch (msg) {
		case WM_CLOSE:
			closeRequested = true;  // the owner takes the window down (and decides what the viewer does)
			return 0;
		case WM_DESTROY:
			hwnd = nullptr;
			return 0;
		case WM_ERASEBKGND:
			return 1;  // paintTo covers everything
		case WM_PAINT: {
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(h, &ps);
			if (dc) paintTo(dc);
			EndPaint(h, &ps);
			return 0;
		}
		case WM_SIZE:
			client = {static_cast<int>(lowWord(lp)), static_cast<int>(highWord(lp))};
			InvalidateRect(h, nullptr, FALSE);
			return 0;
		case WM_GETMINMAXINFO: {
			auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
			if (mm && minOuterW > 0) {
				mm->ptMinTrackSize.x = minOuterW;
				mm->ptMinTrackSize.y = minOuterH;
			}
			return 0;
		}
		case WM_LBUTTONDOWN:
			leftHeld = true;
			SetCapture(h);  // the drag goes on when the pointer leaves the window
			push(at(Kind::Down, signedLow(lp), signedHigh(lp)));
			return 0;
		case WM_LBUTTONUP:
			if (leftHeld) {
				leftHeld = false;  // before the capture goes: its WM_CAPTURECHANGED is then not a cancel
				push(at(Kind::Up, signedLow(lp), signedHigh(lp)));
			}
			if (GetCapture() == h) ReleaseCapture();
			return 0;
		case WM_CAPTURECHANGED:
			if (leftHeld) {  // another window took the pointer in the middle of a press
				leftHeld = false;
				WindowEvent e;
				e.kind = Kind::Cancel;
				push(e);
			}
			return 0;
		case WM_MOUSEMOVE:
			if (!tracking) {
				TRACKMOUSEEVENT t = {};
				t.cbSize = sizeof(t);
				t.dwFlags = TME_LEAVE;
				t.hwndTrack = h;
				if (TrackMouseEvent(&t)) tracking = true;
			}
			push(at(Kind::Move, signedLow(lp), signedHigh(lp)));
			return 0;
		case WM_MOUSELEAVE:
			tracking = false;
			if (!leftHeld) {
				WindowEvent e;
				e.kind = Kind::Leave;
				push(e);
			}
			return 0;
		case WM_MOUSEWHEEL: {
			POINT pt;  // the position of this message is in screen coordinates
			pt.x = signedLow(lp);
			pt.y = signedHigh(lp);
			ScreenToClient(h, &pt);
			WindowEvent e = at(Kind::Wheel, static_cast<int>(pt.x), static_cast<int>(pt.y));
			const short delta = static_cast<short>(static_cast<unsigned long long>(wp) >> 16 & 0xFFFFu);
			e.notches = static_cast<double>(delta) / static_cast<double>(WHEEL_DELTA);  // > 0: forward, away from the user
			push(e);
			return 0;
		}
		case WM_RBUTTONDOWN:
		case WM_MBUTTONDOWN: {
			WindowEvent e;
			e.kind = Kind::OtherDown;
			push(e);
			return 0;
		}
		case WM_RBUTTONUP:
		case WM_MBUTTONUP: {
			WindowEvent e;
			e.kind = Kind::OtherUp;
			push(e);
			return 0;
		}
		default:
			return DefWindowProcW(h, msg, wp, lp);
	}
}

void ViewerWindow::Impl::paintTo(HDC dc) {
	RECT rc;
	if (!hwnd || !GetClientRect(hwnd, &rc)) return;
	const ltl::ui::PixelSize cli{static_cast<int>(rc.right - rc.left), static_cast<int>(rc.bottom - rc.top)};
	if (cli.empty()) return;
	if (picture.empty() || pixels.empty()) {
		PatBlt(dc, 0, 0, cli.w, cli.h, BLACKNESS);
		return;
	}
	const ltl::ui::ClientRect r = ltl::ui::fitInside(picture, cli);
	const int dx = static_cast<int>(std::lround(r.x)), dy = static_cast<int>(std::lround(r.y));
	const int dw = (std::max)(1, static_cast<int>(std::lround(r.w))), dh = (std::max)(1, static_cast<int>(std::lround(r.h)));
	// the bars (the picture's own area is painted by the blit)
	if (dx > 0) {
		PatBlt(dc, 0, 0, dx, cli.h, BLACKNESS);
		if (cli.w - dx - dw > 0) PatBlt(dc, dx + dw, 0, cli.w - dx - dw, cli.h, BLACKNESS);
	}
	if (dy > 0) {
		PatBlt(dc, 0, 0, cli.w, dy, BLACKNESS);
		if (cli.h - dy - dh > 0) PatBlt(dc, 0, dy + dh, cli.w, cli.h - dy - dh, BLACKNESS);
	}
	BITMAPINFO bmi = {};
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = picture.w;
	bmi.bmiHeader.biHeight = picture.h;  // positive: the first row of the buffer is the BOTTOM row, as ours is
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;
	if (dw != picture.w || dh != picture.h) {
		SetStretchBltMode(dc, HALFTONE);
		SetBrushOrgEx(dc, 0, 0, nullptr);  // required after HALFTONE
	} else {
		SetStretchBltMode(dc, COLORONCOLOR);
	}
	StretchDIBits(dc, dx, dy, dw, dh, 0, 0, picture.w, picture.h, pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
}

ViewerWindow::ViewerWindow(std::unique_ptr<Impl> impl) : m_(std::move(impl)) {}

ViewerWindow::~ViewerWindow() {
	if (m_ && m_->hwnd) {
		HWND h = m_->hwnd;
		m_->hwnd = nullptr;
		SetWindowLongPtrW(h, GWLP_USERDATA, 0);  // the window procedure no longer reaches what is going away
		DestroyWindow(h);
	}
}

std::unique_ptr<ViewerWindow> ViewerWindow::open(const std::string& title, ltl::ui::PixelSize picture, std::string& whyNot) {
	try {
		if (picture.empty()) {
			whyNot = "the picture has no size";
			return nullptr;
		}
		if (!registerClass(whyNot)) return nullptr;
		auto impl = std::make_unique<Impl>();
		const DWORD style = WS_OVERLAPPEDWINDOW;
		const DWORD exStyle = WS_EX_NOACTIVATE | WS_EX_APPWINDOW;  // clicks do not take the focus from the editor; still on the task bar
		const ltl::ui::PixelSize want = ltl::ui::defaultClientSize(picture, kOpenMinWidth);
		RECT rc;
		rc.left = 0;
		rc.top = 0;
		rc.right = want.w;
		rc.bottom = want.h;
		AdjustWindowRectEx(&rc, style, FALSE, exStyle);
		RECT mr;
		mr.left = 0;
		mr.top = 0;
		mr.right = kMinClientW;
		mr.bottom = kMinClientH;
		AdjustWindowRectEx(&mr, style, FALSE, exStyle);
		impl->minOuterW = static_cast<int>(mr.right - mr.left);
		impl->minOuterH = static_cast<int>(mr.bottom - mr.top);
		const std::wstring wtitle = toWide(title);
		HWND h = CreateWindowExW(exStyle, kClassName, wtitle.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
		                         static_cast<int>(rc.right - rc.left), static_cast<int>(rc.bottom - rc.top), nullptr, nullptr,
		                         GetModuleHandleW(nullptr), impl.get());
		if (!h) {
			whyNot = "CreateWindowEx failed (error " + std::to_string(GetLastError()) + ")";
			return nullptr;
		}
		impl->hwnd = h;
		RECT cr;
		if (GetClientRect(h, &cr)) impl->client = {static_cast<int>(cr.right - cr.left), static_cast<int>(cr.bottom - cr.top)};
		ShowWindow(h, SW_SHOWNOACTIVATE);
		return std::unique_ptr<ViewerWindow>(new ViewerWindow(std::move(impl)));
	} catch (const std::exception& e) {
		whyNot = e.what();
	} catch (...) {
		whyNot = "unknown exception";
	}
	return nullptr;
}

bool ViewerWindow::alive() const {
	return m_ && m_->hwnd != nullptr;
}

void ViewerWindow::pump(std::vector<WindowEvent>& out) {
	if (!m_ || !m_->hwnd) return;
	MSG msg;
	for (int budget = 256; budget > 0 && m_->hwnd && PeekMessageW(&msg, m_->hwnd, 0, 0, PM_REMOVE); --budget) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	out.insert(out.end(), m_->events.begin(), m_->events.end());
	m_->events.clear();
	if (m_->closeRequested) {
		m_->closeRequested = false;
		WindowEvent e;
		e.kind = WindowEvent::Kind::Close;
		out.push_back(e);
	}
}

std::uint8_t* ViewerWindow::pixels(ltl::ui::PixelSize picture) {
	if (!m_ || !m_->hwnd || picture.empty()) return nullptr;
	if (!(picture == m_->picture)) {
		m_->picture = picture;
		m_->pixels.assign(static_cast<std::size_t>(picture.w) * static_cast<std::size_t>(picture.h) * 4, 0);
	}
	return m_->pixels.data();
}

void ViewerWindow::present() {
	if (!m_ || !m_->hwnd) return;
	HDC dc = GetDC(m_->hwnd);
	if (!dc) return;
	m_->paintTo(dc);
	ReleaseDC(m_->hwnd, dc);
}

void ViewerWindow::setTitle(const std::string& title) {
	if (!m_ || !m_->hwnd) return;
	const std::wstring w = toWide(title);
	SetWindowTextW(m_->hwnd, w.c_str());
}

#else  // Android / iOS: there is no separate window (it is Win32 code); these keep the unit compiling and linking

struct ViewerWindow::Impl {};

ViewerWindow::ViewerWindow(std::unique_ptr<Impl> impl) : m_(std::move(impl)) {}
ViewerWindow::~ViewerWindow() = default;

std::unique_ptr<ViewerWindow> ViewerWindow::open(const std::string&, ltl::ui::PixelSize, std::string& whyNot) {
	whyNot = "the separate window only exists on Windows";
	return nullptr;
}
bool ViewerWindow::alive() const { return false; }
void ViewerWindow::pump(std::vector<WindowEvent>&) {}
std::uint8_t* ViewerWindow::pixels(ltl::ui::PixelSize) { return nullptr; }
void ViewerWindow::present() {}
void ViewerWindow::setTitle(const std::string&) {}

#endif

} // namespace ltl::gd

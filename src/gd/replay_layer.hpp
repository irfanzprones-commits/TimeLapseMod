// The replay layer, the game's side of src/core/view.
//
// A cocos2d layer that draws a ltl::view::ReplayView. It is a SIBLING of the editor: whoever opens it adds it to the running
// scene (never to the editor's object layer or any node of the editor), it owns what it draws, and it reads and writes nothing
// of the editor. It names no editor or level class and installs no hook; tools/check_isolation.py checks that mechanically, and
// docs/replay-layer.md says what is checked and what is not.
//
// What is drawn: every object as the editor draws it - the sprites the game itself builds for its type (src/gd/object_book.cpp:
// base, detail, glow, extra pieces), coloured by the level's channels with opacity, blending and per-object HSV, in the game's
// draw order. Behind them the level's background art, the grid and the ground, as in the editor. At every zoom level the real
// sprites are drawn; only an object beyond the node cap (SceneConfig::maxNodes) has none and is covered by an aggregate square.
// Not drawn: animations, particles, trigger labels.
//
// Everything here runs on the main thread. The layer does no disk I/O.
#pragma once
#include <Geode/Geode.hpp>

#include <cstddef>
#include <memory>
#include <string>

#include "core/replay/engine.hpp"
#include "core/view/view.hpp"

namespace ltl::gd {

class ReplayPort;
class ObjectBook;
class QuadNode;

// What the viewer (src/gd/viewer_controller) does around one frame of the layer. Called inside update(), on the main thread:
// an exception thrown by one of them fails the layer like any other (the editor is not affected).
class IFrameHooks {
public:
	virtual ~IFrameHooks() = default;
	virtual void beforeFrame(double nowMs) = 0;                          // before the view's frame()
	virtual void afterFrame(ltl::view::FrameReport const& report) = 0;   // after it
};

class ReplayLayer : public cocos2d::CCLayer {
public:
	// The layer owns `engine` from here on. `viewport` is the size of the picture in points; the layer's lower-left corner is
	// its position, so the caller places it with setPosition(). Returns nullptr when the game's sprite frames cannot be
	// found (nothing could be drawn).
	static ReplayLayer* create(std::unique_ptr<ltl::replay::ReplayEngine> engine, cocos2d::CCSize viewport, ltl::view::ViewConfig const& config);
	~ReplayLayer() override;

	ltl::view::ReplayView& view() { return *m_view; }
	ltl::replay::ReplayEngine& engine() { return *m_engine; }

	// What the view reported for the last frame, and how long that frame's logic took (engine + scene + port calls), in ms.
	ltl::view::FrameReport const& lastReport() const { return m_last; }
	double lastFrameMs() const { return m_lastFrameMs; }

	// What is drawn behind the objects, as the editor shows it.
	struct Options {
		bool background = true;  // the level's background art
		bool grid = true;        // the grid and the ground
	};
	void setOptions(Options const& options);

	// Export: runs one frame of the view at the given times (the layer is not scheduled: nothing else moves it) and then lets the
	// scene catch up completely, so that the next visit() draws the whole picture. Returns false when the scene did not settle.
	bool stepExact(double dtMs, double nowMs);
	// Draws what the layer shows, ignoring the scissor box (the caller has an off-screen target of its own).
	void drawUnclipped();

	// Changes the size of the picture (the viewport the camera works in). Cheap; the next frame redraws for it.
	void setViewportSize(cocos2d::CCSize size);

	// The viewer is hidden or collapsed: an inactive layer runs no frames, draws nothing and costs nothing per frame (its clock
	// stands still). A new layer is active.
	void setActive(bool on);
	bool active() const { return m_active; }

	// Calls the viewer makes around every frame; null (the default) for none. Not owned: the caller clears it before it dies.
	void setFrameHooks(IFrameHooks* hooks) { m_hooks = hooks; }

	// While the layer is drawn into an off-screen target (the separate viewer window) the clip is the node's rectangle times this scale,
	// in that target's pixels from its own origin, instead of what the game's view maps points to (which is for the game's own
	// window). Both 0 (the default): the game's view.
	void setScissorScale(float sx, float sy) {
		m_scissorScaleX = sx;
		m_scissorScaleY = sy;
	}

	// For the self-test: with this on, visit() ends with glFinish(), so lastVisitMs() includes the GPU's share. It stalls the
	// pipeline: never on outside a measurement.
	void setProfileVisit(bool on) { m_profileVisit = on; }
	double lastVisitMs() const { return m_lastVisitMs; }

	// True once something in the layer threw: the layer hides itself and does nothing more (the editor is not affected).
	bool failed() const { return m_failed; }

	// Quads the layer holds (the number is what the self-test calls sprites) and objects drawn.
	std::size_t spritesOwned() const;
	std::size_t spritesInUse() const;

	void update(float dt) override;
	void visit() override;

private:
	ReplayLayer();
	bool setup(std::unique_ptr<ltl::replay::ReplayEngine> engine, cocos2d::CCSize viewport, ltl::view::ViewConfig const& config);
	void fail(char const* where, char const* what);

	// Declaration order is destruction order (reversed): the view goes first, then the port, then the frames, then the engine.
	std::unique_ptr<ltl::replay::ReplayEngine> m_engine;
	std::unique_ptr<ObjectBook> m_book;
	std::unique_ptr<ReplayPort> m_port;
	std::unique_ptr<ltl::view::ReplayView> m_view;

	cocos2d::CCLayerColor* m_background = nullptr;  // owned by this layer's children
	cocos2d::CCNode* m_content = nullptr;           // the level's coordinate system: scale = zoom, position = camera
	QuadNode* m_quads = nullptr;                    // everything that is drawn in it
	Options m_options;
	bool m_unclipped = false;

	ltl::view::FrameReport m_last;
	double m_lastFrameMs = 0.0;
	double m_lastVisitMs = 0.0;
	bool m_profileVisit = false;
	float m_scissorScaleX = 0.f, m_scissorScaleY = 0.f;
	bool m_active = true;
	IFrameHooks* m_hooks = nullptr;
	bool m_failed = false;
	bool m_reportedEngineFailure = false;
};

} // namespace ltl::gd

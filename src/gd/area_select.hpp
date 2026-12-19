// Picking part of the level for the video export: a full-screen layer over the running scene that takes one drag and tells where it was,
// in the level's own coordinates.
//
// This is the ONE place besides the recorder where the replay side looks at the editor, and it only reads the position and scale of the
// editor's object layer (to turn the screen point of the drag into a level point). It changes nothing of the editor and registers no hook.
#pragma once
#include <Geode/Geode.hpp>

#include <functional>
#include <optional>

#include "core/view/geometry.hpp"

namespace ltl::gd {

class AreaSelect final : public cocos2d::CCLayer {
public:
	using Done = std::function<void(std::optional<ltl::view::Rect>)>;  // empty: cancelled
	// False (and `done` is not called) when no editor is open. Otherwise `done` is called exactly once, later.
	static bool show(Done done);

	bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent*) override;
	void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent*) override;
	void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent*) override;
	void ccTouchCancelled(cocos2d::CCTouch*, cocos2d::CCEvent*) override;
	void keyBackClicked() override;

private:
	bool setup(Done done);
	bool toLevel(cocos2d::CCTouch* touch, cocos2d::CCPoint& out) const;
	void redraw();
	void finish(std::optional<ltl::view::Rect> result);

	Done m_done;
	cocos2d::CCDrawNode* m_box = nullptr;
	cocos2d::CCLabelBMFont* m_hint = nullptr;
	cocos2d::CCPoint m_startScreen, m_nowScreen;
	cocos2d::CCPoint m_startLevel, m_nowLevel;
	bool m_dragging = false, m_finished = false;
};

} // namespace ltl::gd

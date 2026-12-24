#include "gd/touch_input.hpp"

#include <Geode/Geode.hpp>

#include <new>

#include "gd/popup_probe.hpp"
#include "gd/viewer_controller.hpp"

using namespace geode::prelude;

namespace ltl::gd {
namespace {

// Ahead of the editor's own menus (-128), behind popups of the game (which register with a lower number still).
constexpr int kTouchPriority = -150;

class ViewerTouchLayer final : public cocos2d::CCLayer {
public:
	static ViewerTouchLayer* create() {
		auto* layer = new (std::nothrow) ViewerTouchLayer();
		if (layer && layer->init()) {
			layer->autorelease();
			return layer;
		}
		delete layer;
		return nullptr;
	}

	bool init() override {
		if (!CCLayer::init()) return false;
		this->setTouchEnabled(true);
		return true;
	}

	void registerWithTouchDispatcher() override {
		CCDirector::sharedDirector()->getTouchDispatcher()->addTargetedDelegate(this, kTouchPriority, true);
	}

	bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
		if (m_touching) return false;  // one finger drives the viewer
		ViewerController* const viewer = ViewerController::current();
		if (!viewer || gamePopupOpen()) return false;
		m_touching = viewer->touchBegan(touch->getLocation());
		return m_touching;  // true: the editor does not get this touch
	}

	void ccTouchMoved(CCTouch* touch, CCEvent*) override {
		if (ViewerController* const viewer = ViewerController::current()) viewer->touchMoved(touch->getLocation());
	}

	void ccTouchEnded(CCTouch* touch, CCEvent*) override { finish(touch); }
	void ccTouchCancelled(CCTouch* touch, CCEvent*) override { finish(touch); }

private:
	void finish(CCTouch* touch) {
		m_touching = false;
		if (ViewerController* const viewer = ViewerController::current()) viewer->touchEnded(touch->getLocation());
	}

	bool m_touching = false;
};

} // namespace

cocos2d::CCNode* createViewerTouchLayer() { return ViewerTouchLayer::create(); }

} // namespace ltl::gd

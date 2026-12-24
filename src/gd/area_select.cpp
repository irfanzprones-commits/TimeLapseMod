#include "gd/area_select.hpp"

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace ltl::gd {

namespace {

// The editor's object layer. Its heights are the editor's: 90 above the heights level data (and so a recording) keeps.
CCNode* editorObjectLayer() {
	GameManager* gm = GameManager::sharedState();
	LevelEditorLayer* editor = gm ? gm->m_levelEditorLayer : nullptr;
	return editor ? editor->m_objectLayer : nullptr;
}

} // namespace

bool AreaSelect::show(Done done) {
	if (!editorObjectLayer()) return false;
	CCScene* scene = CCDirector::sharedDirector()->getRunningScene();
	if (!scene) return false;
	auto* layer = new (std::nothrow) AreaSelect();
	if (!layer || !layer->setup(std::move(done))) {
		delete layer;
		return false;
	}
	layer->autorelease();
	scene->addChild(layer, 101);  // just above the viewer (z 100), still below popups
	return true;
}

bool AreaSelect::setup(Done done) {
	if (!CCLayer::init()) return false;
	m_done = std::move(done);
	CCSize const win = CCDirector::sharedDirector()->getWinSize();
	m_box = CCDrawNode::create();
	m_hint = CCLabelBMFont::create("Drag over the part of the level to export.   Esc cancels.", "bigFont.fnt");
	if (!m_box || !m_hint) return false;
	m_hint->setScale(0.45f);
	m_hint->setPosition(CCPoint(win.width * 0.5f, win.height - 18.f));
	this->addChild(m_box, 1);
	this->addChild(m_hint, 2);
	this->setTouchMode(kCCTouchesOneByOne);
	this->setTouchPriority(-600);  // above the editor's own touch handling: nothing is placed or selected while this is up
	this->setTouchEnabled(true);
	this->setKeypadEnabled(true);
	return true;
}

bool AreaSelect::toLevel(CCTouch* touch, CCPoint& out) const {
	CCNode* layer = editorObjectLayer();
	if (!layer || !touch) return false;
	out = layer->convertToNodeSpace(touch->getLocation());
	out.y = static_cast<float>(ltl::view::levelYFromEditorY(out.y));  // into the recording's heights (floor = 0)
	return true;
}

bool AreaSelect::ccTouchBegan(CCTouch* touch, CCEvent*) {
	if (m_finished) return true;
	if (!toLevel(touch, m_startLevel)) {
		finish(std::nullopt);
		return true;
	}
	m_startScreen = m_nowScreen = touch->getLocation();
	m_nowLevel = m_startLevel;
	m_dragging = true;
	redraw();
	return true;  // swallowed: the editor never sees it
}

void AreaSelect::ccTouchMoved(CCTouch* touch, CCEvent*) {
	if (!m_dragging || m_finished) return;
	m_nowScreen = touch->getLocation();
	toLevel(touch, m_nowLevel);
	redraw();
}

void AreaSelect::ccTouchEnded(CCTouch* touch, CCEvent*) {
	if (!m_dragging || m_finished) return;
	m_dragging = false;
	m_nowScreen = touch->getLocation();
	if (!toLevel(touch, m_nowLevel)) {
		finish(std::nullopt);
		return;
	}
	ltl::view::Rect r{std::min<double>(m_startLevel.x, m_nowLevel.x), std::min<double>(m_startLevel.y, m_nowLevel.y),
		std::max<double>(m_startLevel.x, m_nowLevel.x), std::max<double>(m_startLevel.y, m_nowLevel.y)};
	if (r.width() < 30.0 || r.height() < 30.0) {  // a click, or less than one block: ask again
		m_box->clear();
		return;
	}
	finish(r);
}

void AreaSelect::ccTouchCancelled(CCTouch*, CCEvent*) {
	m_dragging = false;
	m_box->clear();
}

void AreaSelect::keyBackClicked() { finish(std::nullopt); }

void AreaSelect::redraw() {
	m_box->clear();
	float const x0 = std::min(m_startScreen.x, m_nowScreen.x), x1 = std::max(m_startScreen.x, m_nowScreen.x);
	float const y0 = std::min(m_startScreen.y, m_nowScreen.y), y1 = std::max(m_startScreen.y, m_nowScreen.y);
	CCPoint corners[4] = {CCPoint(x0, y0), CCPoint(x1, y0), CCPoint(x1, y1), CCPoint(x0, y1)};
	m_box->drawPolygon(corners, 4, ccColor4F{1.f, 1.f, 1.f, 0.15f}, 1.5f, ccColor4F{1.f, 1.f, 1.f, 0.95f});
}

void AreaSelect::finish(std::optional<ltl::view::Rect> result) {
	if (m_finished) return;
	m_finished = true;
	this->setTouchEnabled(false);
	this->setKeypadEnabled(false);
	// removed on the next turn of the main loop: this may be running inside the dispatch of a touch
	Done done = std::move(m_done);
	queueInMainThread([self = Ref<AreaSelect>(this), done = std::move(done), result]() mutable {
		self->removeFromParentAndCleanup(true);
		if (done) done(result);
	});
}

} // namespace ltl::gd

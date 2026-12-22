// A guard around the game's "custom song" window (CustomSongLayer), the one hook of this mod that is not a recorder hook.
//
// Why it exists. The window is opened from a level's settings or from a song trigger's setup, and when it closes it tells the node that
// opened it ("customSongLayerClosed") through a raw pointer the game keeps in CustomSongLayer::m_delegate. If the node that opened it is
// gone by then (its popup was closed or rebuilt while the window was still up), that pointer dangles and the game crashes inside
// SongSelectNode::customSongLayerClosed - exactly the stack trace of the reported crash (Escape / Back in the custom song window).
// Nothing in this mod hooks, holds or calls any of those classes, but this mod keeps popups, keys and clicks flowing around the editor
// all the time and a crash there takes the whole editor and unsaved work with it, so this makes closing the window safe:
//   1. before the game calls its delegate, the pointer is checked against the nodes that are on screen (the pointer is only compared,
//      never used): a delegate that is no longer there is dropped, so the game has nobody to call;
//   2. the game's own closing code runs inside the hardware-fault guard (src/gd/seh.cpp); if it still faults, the window is closed here.
// A window whose delegate is alive closes exactly as before.
#include <Geode/Geode.hpp>
#include <Geode/modify/CustomSongLayer.hpp>

#include "gd/seh.hpp"

using namespace geode::prelude;

namespace {

constexpr unsigned kMaxNodes = 20000;  // looked at in one check: popups are small, this is far more than any of them holds
constexpr int kMaxDepth = 12;

// Is `node` one of the things the game hands to CustomSongLayer as its delegate, and is it this one?
bool isDelegate(CCNode* node, CustomSongLayerDelegate* wanted) {
	if (auto* select = typeinfo_cast<SongSelectNode*>(node)) return static_cast<CustomSongLayerDelegate*>(select) == wanted;
	if (auto* settings = typeinfo_cast<LevelSettingsLayer*>(node)) return static_cast<CustomSongLayerDelegate*>(settings) == wanted;
	return false;
}

bool findDelegate(CCNode* node, CustomSongLayerDelegate* wanted, unsigned& budget, int depth) {
	if (!node || budget == 0 || depth > kMaxDepth) return false;
	--budget;
	if (isDelegate(node, wanted)) return true;
	CCArray* kids = node->getChildren();
	if (!kids) return false;
	for (unsigned i = 0; i < kids->count(); ++i)
		if (findDelegate(static_cast<CCNode*>(kids->objectAtIndex(i)), wanted, budget, depth + 1)) return true;
	return false;
}

// Is `wanted` still part of a live node of the running scene? Never dereferences `wanted`: it only compares addresses.
bool delegateIsOnScreen(CustomSongLayerDelegate* wanted) {
	CCDirector* director = CCDirector::sharedDirector();
	CCScene* scene = director ? director->getRunningScene() : nullptr;
	CCArray* top = scene ? scene->getChildren() : nullptr;
	if (!top) return false;
	unsigned budget = kMaxNodes;
	for (unsigned i = 0; i < top->count(); ++i) {
		auto* child = static_cast<CCNode*>(top->objectAtIndex(i));
		if (!child || typeinfo_cast<GJBaseGameLayer*>(child)) continue;  // the editor layer holds the level's objects: no popup in there
		if (findDelegate(child, wanted, budget, 0)) return true;
	}
	return false;
}

} // namespace

class $modify(LTLSongLayerGuard, CustomSongLayer) {
	void onClose(CCObject* sender) {
		try {
			if (m_delegate && !delegateIsOnScreen(m_delegate)) {
				log::warn("[LTL] the custom song window closes and the node that opened it is gone: not calling it");
				m_delegate = nullptr;
			}
		} catch (...) {
		}
		struct Call {
			LTLSongLayerGuard* self;
			CCObject* sender;
		} call{this, sender};
		bool const returned = ltl::gd::callFaultGuarded(
			[](void* context) {
				auto* c = static_cast<Call*>(context);
				c->self->CustomSongLayer::onClose(c->sender);
			},
			&call);
		if (!returned) {
			// the game's closing code faulted half way: finish the job (the window is closed, nobody is told)
			log::warn("[LTL] the custom song window faulted while closing; closing it here");
			this->m_delegate = nullptr;
			this->setKeypadEnabled(false);
			this->removeFromParentAndCleanup(true);
		}
	}
};

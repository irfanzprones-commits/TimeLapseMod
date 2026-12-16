// Phase 6: the game's side of the viewer's drawing. ltl::ui::Chrome (src/core/ui) says WHAT to draw as a list of plain
// shapes and texts in screen points; this node draws that list with CCDrawNode (shapes) and CCLabelBMFont (texts).
//
// Two lists, because they change at different rates: the statics (frame, buttons, bars, marks) change when the user does
// something, the dynamics (playhead, REC dot, time, tooltip) every few frames. Each list is redrawn only when its revision
// moved; a frame in which nothing moved costs two integer compares.
//
// A list becomes a stack of nodes in the order of the ops: a run of consecutive shapes is one CCDrawNode, every text is one
// CCLabelBMFont, and a node's z order is its place in the stack, so a text drawn after a rectangle is above it and the other way
// round. The nodes are reused between redraws (hidden when not needed, never freed one by one).
//
// Names no game class. Runs on the main thread only.
#pragma once
#include <Geode/Geode.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include "core/ui/chrome.hpp"

namespace ltl::gd {

class ChromeNode : public cocos2d::CCNode {
public:
	static ChromeNode* create();

	// Redraws each list whose revision differs from the one drawn last. True if anything was redrawn.
	bool apply(ltl::ui::Chrome const& chrome);

	// Forgets what was drawn (the next apply() redraws both lists) and hides everything.
	void reset();

	// For the logs: how many nodes the two lists own now (shape runs + labels).
	std::size_t nodeCount() const { return m_statics.items.size() + m_dynamics.items.size(); }

private:
	struct Stack {
		struct Item {
			bool text = false;                 // a CCLabelBMFont; otherwise a CCDrawNode
			cocos2d::CCNode* node = nullptr;   // owned by `parent`
			std::string shown;                 // the string the label shows now (setString is not free)
		};
		cocos2d::CCNode* parent = nullptr;
		std::vector<Item> items;
		std::uint64_t revision = ~std::uint64_t{0};  // of the list drawn last; no real revision is this

		void draw(ltl::ui::DrawList const& ops);
		void hideFrom(std::size_t first);
		Item* slot(std::size_t index, bool text);
	};

	bool init() override;

	Stack m_statics;
	Stack m_dynamics;
};

} // namespace ltl::gd

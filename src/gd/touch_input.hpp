// Phones have no mouse events: a layer that takes a touch only when it lands on the viewer, and hands it on to the viewer's
// ordinary pointer input. Touches anywhere else go on to the editor as before; the game's popups come first.
#pragma once

namespace cocos2d {
class CCNode;
}

namespace ltl::gd {

// A node for the viewer controller to hold (added on Android and iOS only). nullptr when it could not be made.
cocos2d::CCNode* createViewerTouchLayer();

} // namespace ltl::gd

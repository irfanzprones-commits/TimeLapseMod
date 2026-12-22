#include "gd/popup_probe.hpp"

#include <Geode/Geode.hpp>

using namespace geode::prelude;

namespace ltl::gd {

bool gamePopupOpen() noexcept {
	try {
		CCDirector* director = CCDirector::sharedDirector();
		CCScene* scene = director ? director->getRunningScene() : nullptr;
		CCArray* children = scene ? scene->getChildren() : nullptr;
		if (!children) return false;
		for (unsigned i = 0; i < children->count(); ++i) {
			auto* node = static_cast<CCNode*>(children->objectAtIndex(i));
			if (node && node->isVisible() && typeinfo_cast<FLAlertLayer*>(node)) return true;
		}
	} catch (...) {
	}
	return false;
}

} // namespace ltl::gd

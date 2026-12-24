// The Level Time Lapse button in the editor's pause menu. On a phone this is how the viewer is opened (there are no hotkeys); on
// a PC it sits with the other mods' buttons. It is placed by node ID (geode.node-ids) and the menu's own layout arranges it.
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>

#include <initializer_list>

#include "core/ui/hotkeys.hpp"
#include "gd/guard.hpp"
#include "gd/viewer_controller.hpp"

using namespace geode::prelude;

namespace {

// The editor pause menu's own menus, best place first (IDs given by geode.node-ids).
constexpr std::initializer_list<char const*> kMenus = {"settings-menu", "guidelines-menu", "actions-menu"};

void openViewer(CCNode* anchor) {
	if (auto* viewer = ltl::gd::ViewerController::ensure(anchor)) viewer->action(ltl::ui::Action::TogglePanel);
	else Notification::create("The time lapse viewer is not ready yet", NotificationIcon::Warning)->show();
}

void addTimeLapseButton(EditorPauseLayer* layer) {
	// the mod's icon, 144 px at UHD = 36 points, the size of the menu's other round buttons
	auto* icon = CCSprite::create("timelapse-icon.png"_spr);
	if (!icon) {
		log::warn("[LTL] the pause menu button's picture is missing; no button");
		return;
	}
	auto* button = CCMenuItemExt::createSpriteExtra(icon, [layer](CCMenuItemSpriteExtra*) {
		ltl::gd::guarded("time lapse button", [layer] { openViewer(layer); });
	});
	button->setID("level-timelapse-btn"_spr);

	for (char const* id : kMenus) {
		if (auto* menu = typeinfo_cast<CCMenu*>(layer->getChildByID(id))) {
			menu->addChild(button);
			menu->updateLayout();
			log::info("[LTL] added the time lapse button to the pause menu ({})", id);
			return;
		}
	}
	// none of those menus (a changed game or node IDs): a menu of its own in the bottom left corner
	log::warn("[LTL] the pause menu has none of the expected menus; the time lapse button goes in a corner");
	auto* menu = CCMenu::create();
	menu->setID("level-timelapse-menu"_spr);
	menu->setPosition({28.f, 28.f});
	button->setPosition({0.f, 0.f});
	menu->addChild(button);
	layer->addChild(menu, 10);
}

} // namespace

// Verified: EditorPauseLayer::init(LevelEditorLayer*) -> bool (see docs/hook_table.md). It only adds a button: no recording hook.
class $modify(LTLButtonPauseLayer, EditorPauseLayer) {
	bool init(LevelEditorLayer* editor) {
		if (!EditorPauseLayer::init(editor)) return false;  // the original (and node IDs) first
		ltl::gd::guarded("EditorPauseLayer button", [this] { addTimeLapseButton(this); });
		return true;
	}
};

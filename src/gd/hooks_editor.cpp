// Phase 2: the editor hooks. Every body is thin: open the recorder scope for the function (RAII), say which
// objects the call produced or is about to delete, call the original, return what it returned. Nothing is
// read, hashed or written here - the Recorder does that at the end of the outermost scope (src/core/rec).
//
// Rules this file keeps:
//   * the original is ALWAYS called, with the arguments it was given, and its result is returned unchanged;
//   * no hook touches a low-level setter (GameObject::setPosition / setRotation / setScale ...);
//   * every function here is listed in src/core/rec/hook_spec.hpp (kHookSpecs) under the same Hook id, with
//     the class, name and parameter types of the 2.2091 bindings. tools/verify_hooks.py --glue checks that
//     (class, function, parameter types, Hook id) agree between this file, the table and the Broma file -
//     a `$modify` method whose parameter types differ from the bindings is silently NOT hooked by Geode.
#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>

#include "core/rec/hook_spec.hpp"
#include "gd/recorder_host.hpp"

using namespace geode::prelude;

// The scope lives until the end of the hook function, i.e. until after the original returned.
#define LTL_SCOPE(id) auto const ltlScope_ = ::ltl::gd::openScope(::ltl::rec::Hook::id)
// The selection is about to change: whatever is pending is written first.
#define LTL_BOUNDARY(id) ::ltl::gd::boundary(::ltl::rec::Hook::id)

// =====================================================================================================
// LevelEditorLayer
// =====================================================================================================
class $modify(LTLayerHooks, LevelEditorLayer) {
	// ---- creation ---------------------------------------------------------------------------------
	GameObject* createObject(int key, CCPoint position, bool noUndo) {
		LTL_SCOPE(LayerCreateObject);
		auto* created = LevelEditorLayer::createObject(key, position, noUndo);
		ltl::gd::touched(created);
		return created;
	}

	CCArray* createObjectsFromString(std::string const& str, bool noUndo, bool noLimit) {
		LTL_SCOPE(LayerCreateFromString);
		auto* created = LevelEditorLayer::createObjectsFromString(str, noUndo, noLimit);
		ltl::gd::touchedAll(created);
		return created;
	}

	// ---- deletion (the object is noted BEFORE the original runs: afterwards it may be gone) ----------------
	void removeObject(GameObject* object, bool noUndo) {
		LTL_SCOPE(LayerRemoveObject);
		ltl::gd::deleting(object);
		LevelEditorLayer::removeObject(object, noUndo);
	}

	void removeAllObjectsOfType(int objectID) {
		LTL_SCOPE(LayerRemoveAllOfType);
		LevelEditorLayer::removeAllObjectsOfType(objectID);
	}

	// ---- undo / redo ----------------------------------------------------------------------------------
	void undoLastAction() {
		LTL_SCOPE(LayerUndo);
		ltl::gd::undoCandidates(false);
		LevelEditorLayer::undoLastAction();
	}

	void redoLastAction() {
		LTL_SCOPE(LayerRedo);
		ltl::gd::undoCandidates(true);
		LevelEditorLayer::redoLastAction();
	}

	// ---- level header (colour channels, speed, background ... ) ---------------------------------------
	void levelSettingsUpdated() {
		LTL_SCOPE(LayerLevelSettingsUpdated);
		LevelEditorLayer::levelSettingsUpdated();
	}
};

// =====================================================================================================
// EditorUI
// =====================================================================================================
class $modify(LTEditorUI, EditorUI) {
	// ---- creation ---------------------------------------------------------------------------------
	GameObject* createObject(int objectID, CCPoint position) {
		LTL_SCOPE(UiCreateObject);
		auto* created = EditorUI::createObject(objectID, position);
		ltl::gd::touched(created);
		return created;
	}

	GameObject* onCreateObject(int id) {
		LTL_SCOPE(UiOnCreateObject);
		auto* created = EditorUI::onCreateObject(id);
		ltl::gd::touched(created);
		return created;
	}

	// ---- paste / duplicate ----------------------------------------------------------------------------
	CCArray* pasteObjects(std::string str, bool withColor, bool noUndo) {
		LTL_SCOPE(UiPasteObjects);
		auto* pasted = EditorUI::pasteObjects(std::move(str), withColor, noUndo);
		ltl::gd::touchedAll(pasted);
		return pasted;
	}

	void doPasteObjects(bool withColor) {
		LTL_SCOPE(UiDoPasteObjects);
		EditorUI::doPasteObjects(withColor);
	}

	void onPaste(CCObject* sender) {
		LTL_SCOPE(UiOnPaste);
		EditorUI::onPaste(sender);
	}

	void onDuplicate(CCObject* sender) {
		LTL_SCOPE(UiOnDuplicate);
		EditorUI::onDuplicate(sender);
	}

	// ---- deletion -------------------------------------------------------------------------------------
	void onDelete(CCObject* sender) {
		LTL_SCOPE(UiOnDelete);
		EditorUI::onDelete(sender);
	}

	void onDeleteSelected(CCObject* sender) {
		LTL_SCOPE(UiOnDeleteSelected);
		EditorUI::onDeleteSelected(sender);
	}

	void onDeleteSelectedType(CCObject* sender) {
		LTL_SCOPE(UiOnDeleteSelectedType);
		EditorUI::onDeleteSelectedType(sender);
	}

	void onDeleteAll(CCObject* sender) {
		LTL_SCOPE(UiOnDeleteAll);
		EditorUI::onDeleteAll(sender);
	}

	// ---- transform: continuous gestures (the recorder reads the selection once the gesture settles) ------
	void moveObject(GameObject* object, CCPoint offset) {
		LTL_SCOPE(UiMoveObject);
		EditorUI::moveObject(object, offset);
	}

	void moveObjectCall(EditCommand command) {
		LTL_SCOPE(UiMoveObjectCall);
		EditorUI::moveObjectCall(command);
	}

	void transformObject(GameObject* object, EditCommand command, bool noOffset) {
		LTL_SCOPE(UiTransformObject);
		EditorUI::transformObject(object, command, noOffset);
	}

	void transformObjectCall(EditCommand command) {
		LTL_SCOPE(UiTransformObjectCall);
		EditorUI::transformObjectCall(command);
	}

	void transformObjects(CCArray* objs, CCPoint anchor, float scaleX, float scaleY, float rotateX, float rotateY, float warpX, float warpY) {
		LTL_SCOPE(UiTransformObjects);
		EditorUI::transformObjects(objs, anchor, scaleX, scaleY, rotateX, rotateY, warpX, warpY);
	}

	void rotateObjects(CCArray* objects, float rotation, CCPoint center, bool lock) {
		LTL_SCOPE(UiRotateObjects);
		EditorUI::rotateObjects(objects, rotation, center, lock);
	}

	void scaleObjects(CCArray* objects, float scaleX, float scaleY, CCPoint pivotPoint, ObjectScaleType type, bool lockMove) {
		LTL_SCOPE(UiScaleObjects);
		EditorUI::scaleObjects(objects, scaleX, scaleY, pivotPoint, type, lockMove);
	}

	// ---- transform: one-shot buttons ------------------------------------------------------------------
	void flipObjectsX(CCArray* objects) {
		LTL_SCOPE(UiFlipObjectsX);
		EditorUI::flipObjectsX(objects);
	}

	void flipObjectsY(CCArray* objects) {
		LTL_SCOPE(UiFlipObjectsY);
		EditorUI::flipObjectsY(objects);
	}

	void alignObjects(CCArray* objects, bool yAxis) {
		LTL_SCOPE(UiAlignObjects);
		EditorUI::alignObjects(objects, yAxis);
	}

	// ---- properties -----------------------------------------------------------------------------------
	void onPasteState(CCObject* sender) {
		LTL_SCOPE(UiPasteState);
		EditorUI::onPasteState(sender);
	}

	void onPasteColor(CCObject* sender) {
		LTL_SCOPE(UiPasteColor);
		EditorUI::onPasteColor(sender);
	}

	void assignNewGroups(bool groupY) {
		LTL_SCOPE(UiAssignNewGroups);
		EditorUI::assignNewGroups(groupY);
	}

	void colorSelectClosed(CCNode* popup) {
		LTL_SCOPE(UiColorSelectClosed);
		EditorUI::colorSelectClosed(popup);
	}

	// ---- popups that edit the selected objects (no hookable function runs while they edit; the recorder
	// ---- re-reads the selection while they are open and when the selection changes) ----------------------
	void editObject(CCObject* sender) {
		LTL_SCOPE(UiEditObject);
		EditorUI::editObject(sender);
	}

	void editObject2(CCObject* sender) {
		LTL_SCOPE(UiEditObject2);
		EditorUI::editObject2(sender);
	}

	void editGroup(CCObject* sender) {
		LTL_SCOPE(UiEditGroup);
		EditorUI::editGroup(sender);
	}

	// The bindings give editColor and editHSV no iOS address, so Geode refuses to build a hook for them there.
#ifndef GEODE_IS_IOS
	void editColor() {
		LTL_SCOPE(UiEditColor);
		EditorUI::editColor();
	}

	void editHSV() {
		LTL_SCOPE(UiEditHSV);
		EditorUI::editHSV();
	}
#endif

	void editObjectSpecial(int type) {
		LTL_SCOPE(UiEditObjectSpecial);
		EditorUI::editObjectSpecial(type);
	}

	// ---- undo / redo ----------------------------------------------------------------------------------
	void undoLastAction(CCObject* object) {
		LTL_SCOPE(UiUndo);
		ltl::gd::undoCandidates(false);
		EditorUI::undoLastAction(object);
	}

	void redoLastAction(CCObject* sender) {
		LTL_SCOPE(UiRedo);
		ltl::gd::undoCandidates(true);
		EditorUI::redoLastAction(sender);
	}

	// ---- the selection is about to change: write what is pending first ---------------------------------
	void selectObject(GameObject* object, bool ignoreFilter) {
		LTL_BOUNDARY(UiSelectObject);
		EditorUI::selectObject(object, ignoreFilter);
	}

	void selectObjects(CCArray* objects, bool ignoreFilter) {
		LTL_BOUNDARY(UiSelectObjects);
		EditorUI::selectObjects(objects, ignoreFilter);
	}

	void deselectAll() {
		LTL_BOUNDARY(UiDeselectAll);
		EditorUI::deselectAll();
	}

	void deselectObject(GameObject* object) {
		LTL_BOUNDARY(UiDeselectObject);
		EditorUI::deselectObject(object);
	}
};

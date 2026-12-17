// Pure logic: the table that says what the recorder does for each game function the mod hooks.
// This is the single source of truth for "which hook does what": the GD glue (src/gd/hooks_editor.cpp)
// only opens a Scope with the Hook id, and tools/verify_hooks.py checks every row against the Broma
// bindings of the GD version the mod is built for (class, name, parameter types, hookable on Windows).
// No GD headers.
//
// Hook roles (design: "hook the user action, read the final state of the affected objects, write one
// event"; the hooks themselves do nothing but note what happened):
//   Flush    the OUTERMOST scope of this kind ends -> read what the action touched and write it now.
//   Defer    the action is part of a continuous gesture (a mouse drag calls it every frame): note that the
//            selection changed and let the settle timer read it once the gesture has stopped.
//   Watch    like Defer, and the selection is also re-read once a second for a while: the function opens a
//            popup that edits the selected objects without calling any hookable function while it does.
//   Boundary the selection is about to change: write what is still pending first. Not a scope.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ltl::rec {

enum class Hook : std::uint8_t {
	// creation
	LayerCreateObject, LayerCreateFromString, UiCreateObject, UiOnCreateObject,
	// paste / duplicate
	UiPasteObjects, UiDoPasteObjects, UiOnPaste, UiOnDuplicate,
	// deletion
	LayerRemoveObject, LayerRemoveAllOfType, UiOnDelete, UiOnDeleteSelected, UiOnDeleteSelectedType, UiOnDeleteAll,
	// transform: gestures (Defer) and buttons (Flush)
	UiMoveObject, UiMoveObjectCall, UiTransformObject, UiTransformObjectCall, UiTransformObjects, UiRotateObjects, UiScaleObjects,
	UiFlipObjectsX, UiFlipObjectsY, UiAlignObjects,
	// properties
	UiPasteState, UiPasteColor, UiAssignNewGroups, UiColorSelectClosed,
	UiEditObject, UiEditObject2, UiEditGroup, UiEditColor, UiEditHSV, UiEditObjectSpecial,
	// undo / redo
	UiUndo, UiRedo, LayerUndo, LayerRedo,
	// level header
	LayerLevelSettingsUpdated,
	// selection is about to change (Boundary: no scope)
	UiSelectObject, UiSelectObjects, UiDeselectAll, UiDeselectObject,
	Count
};

enum class Role : std::uint8_t { Flush, Defer, Watch, Boundary };

// Deferred scopes of the same gesture class merge into one write; a different class (or a Flush scope)
// writes what the earlier one left pending before it starts.
enum class Gesture : std::uint8_t { None, Transform, Popup };

// What the end of the outermost scope reads (bit set, `HookSpec::reads`).
namespace reads {
inline constexpr std::uint8_t kSelection = 1u << 0;   // the objects that are selected when the action ends
inline constexpr std::uint8_t kMembership = 1u << 1;  // compare the editor's whole object list with the registry (finds creations and deletions the hooks did not see)
inline constexpr std::uint8_t kSettings = 1u << 2;    // re-read the level header
inline constexpr std::uint8_t kUndo = 1u << 3;        // write an UndoApplied marker
inline constexpr std::uint8_t kRedo = 1u << 4;        // write a RedoApplied marker
} // namespace reads

inline constexpr std::int8_t kNoOrigin = -1;

struct HookSpec {
	Hook id;
	std::string_view cls;     // GD class
	std::string_view name;    // GD function, exactly as the bindings name it
	std::string_view params;  // parameter types, comma separated, as the bindings spell them
	Role role;
	std::uint8_t reads;
	Gesture gesture;
	std::int8_t origin;       // CreateOrigin of objects created inside the scope (0 placed, 1 pasted, 2 duplicated), or kNoOrigin
};

namespace detail {
using namespace reads;
inline constexpr std::uint8_t kUndoReads = kMembership | kSelection | kUndo;
inline constexpr std::uint8_t kRedoReads = kMembership | kSelection | kRedo;
} // namespace detail

inline constexpr std::array<HookSpec, static_cast<std::size_t>(Hook::Count)> kHookSpecs = {{
	// ---- creation ------------------------------------------------------------------------------
	{Hook::LayerCreateObject, "LevelEditorLayer", "createObject", "int, cocos2d::CCPoint, bool", Role::Flush, 0, Gesture::None, kNoOrigin},
	{Hook::LayerCreateFromString, "LevelEditorLayer", "createObjectsFromString", "std::string const&, bool, bool", Role::Flush, 0, Gesture::None, kNoOrigin},
	{Hook::UiCreateObject, "EditorUI", "createObject", "int, cocos2d::CCPoint", Role::Flush, 0, Gesture::None, kNoOrigin},
	{Hook::UiOnCreateObject, "EditorUI", "onCreateObject", "int", Role::Flush, 0, Gesture::None, kNoOrigin},
	// ---- paste / duplicate ---------------------------------------------------------------------
	{Hook::UiPasteObjects, "EditorUI", "pasteObjects", "std::string, bool, bool", Role::Flush, 0, Gesture::None, 1},
	{Hook::UiDoPasteObjects, "EditorUI", "doPasteObjects", "bool", Role::Flush, reads::kMembership, Gesture::None, 1},
	{Hook::UiOnPaste, "EditorUI", "onPaste", "cocos2d::CCObject*", Role::Flush, reads::kMembership, Gesture::None, 1},
	{Hook::UiOnDuplicate, "EditorUI", "onDuplicate", "cocos2d::CCObject*", Role::Flush, reads::kMembership | reads::kSelection, Gesture::None, 2},
	// ---- deletion ------------------------------------------------------------------------------
	{Hook::LayerRemoveObject, "LevelEditorLayer", "removeObject", "GameObject*, bool", Role::Flush, 0, Gesture::None, kNoOrigin},
	{Hook::LayerRemoveAllOfType, "LevelEditorLayer", "removeAllObjectsOfType", "int", Role::Flush, reads::kMembership, Gesture::None, kNoOrigin},
	{Hook::UiOnDelete, "EditorUI", "onDelete", "cocos2d::CCObject*", Role::Flush, reads::kMembership, Gesture::None, kNoOrigin},
	{Hook::UiOnDeleteSelected, "EditorUI", "onDeleteSelected", "cocos2d::CCObject*", Role::Flush, reads::kMembership, Gesture::None, kNoOrigin},
	{Hook::UiOnDeleteSelectedType, "EditorUI", "onDeleteSelectedType", "cocos2d::CCObject*", Role::Flush, reads::kMembership, Gesture::None, kNoOrigin},
	{Hook::UiOnDeleteAll, "EditorUI", "onDeleteAll", "cocos2d::CCObject*", Role::Flush, reads::kMembership, Gesture::None, kNoOrigin},
	// ---- transform ------------------------------------------------------------------------------
	{Hook::UiMoveObject, "EditorUI", "moveObject", "GameObject*, cocos2d::CCPoint", Role::Defer, reads::kSelection, Gesture::Transform, kNoOrigin},
	{Hook::UiMoveObjectCall, "EditorUI", "moveObjectCall", "EditCommand", Role::Defer, reads::kSelection, Gesture::Transform, kNoOrigin},
	{Hook::UiTransformObject, "EditorUI", "transformObject", "GameObject*, EditCommand, bool", Role::Defer, reads::kSelection, Gesture::Transform, kNoOrigin},
	{Hook::UiTransformObjectCall, "EditorUI", "transformObjectCall", "EditCommand", Role::Defer, reads::kSelection, Gesture::Transform, kNoOrigin},
	{Hook::UiTransformObjects, "EditorUI", "transformObjects", "cocos2d::CCArray*, cocos2d::CCPoint, float, float, float, float, float, float", Role::Defer, reads::kSelection, Gesture::Transform, kNoOrigin},
	{Hook::UiRotateObjects, "EditorUI", "rotateObjects", "cocos2d::CCArray*, float, cocos2d::CCPoint, bool", Role::Defer, reads::kSelection, Gesture::Transform, kNoOrigin},
	{Hook::UiScaleObjects, "EditorUI", "scaleObjects", "cocos2d::CCArray*, float, float, cocos2d::CCPoint, ObjectScaleType, bool", Role::Defer, reads::kSelection, Gesture::Transform, kNoOrigin},
	{Hook::UiFlipObjectsX, "EditorUI", "flipObjectsX", "cocos2d::CCArray*", Role::Flush, reads::kSelection, Gesture::None, kNoOrigin},
	{Hook::UiFlipObjectsY, "EditorUI", "flipObjectsY", "cocos2d::CCArray*", Role::Flush, reads::kSelection, Gesture::None, kNoOrigin},
	{Hook::UiAlignObjects, "EditorUI", "alignObjects", "cocos2d::CCArray*, bool", Role::Flush, reads::kSelection, Gesture::None, kNoOrigin},
	// ---- properties -----------------------------------------------------------------------------
	{Hook::UiPasteState, "EditorUI", "onPasteState", "cocos2d::CCObject*", Role::Flush, reads::kSelection, Gesture::None, kNoOrigin},
	{Hook::UiPasteColor, "EditorUI", "onPasteColor", "cocos2d::CCObject*", Role::Flush, reads::kSelection, Gesture::None, kNoOrigin},
	{Hook::UiAssignNewGroups, "EditorUI", "assignNewGroups", "bool", Role::Flush, reads::kSelection, Gesture::None, kNoOrigin},
	{Hook::UiColorSelectClosed, "EditorUI", "colorSelectClosed", "cocos2d::CCNode*", Role::Flush, reads::kSelection | reads::kSettings, Gesture::None, kNoOrigin},
	{Hook::UiEditObject, "EditorUI", "editObject", "cocos2d::CCObject*", Role::Watch, reads::kSelection, Gesture::Popup, kNoOrigin},
	{Hook::UiEditObject2, "EditorUI", "editObject2", "cocos2d::CCObject*", Role::Watch, reads::kSelection, Gesture::Popup, kNoOrigin},
	{Hook::UiEditGroup, "EditorUI", "editGroup", "cocos2d::CCObject*", Role::Watch, reads::kSelection, Gesture::Popup, kNoOrigin},
	{Hook::UiEditColor, "EditorUI", "editColor", "", Role::Watch, reads::kSelection | reads::kSettings, Gesture::Popup, kNoOrigin},
	{Hook::UiEditHSV, "EditorUI", "editHSV", "", Role::Watch, reads::kSelection, Gesture::Popup, kNoOrigin},
	{Hook::UiEditObjectSpecial, "EditorUI", "editObjectSpecial", "int", Role::Watch, reads::kSelection, Gesture::Popup, kNoOrigin},
	// ---- undo / redo ----------------------------------------------------------------------------
	{Hook::UiUndo, "EditorUI", "undoLastAction", "cocos2d::CCObject*", Role::Flush, detail::kUndoReads, Gesture::None, kNoOrigin},
	{Hook::UiRedo, "EditorUI", "redoLastAction", "cocos2d::CCObject*", Role::Flush, detail::kRedoReads, Gesture::None, kNoOrigin},
	{Hook::LayerUndo, "LevelEditorLayer", "undoLastAction", "", Role::Flush, detail::kUndoReads, Gesture::None, kNoOrigin},
	{Hook::LayerRedo, "LevelEditorLayer", "redoLastAction", "", Role::Flush, detail::kRedoReads, Gesture::None, kNoOrigin},
	// ---- level header ---------------------------------------------------------------------------
	{Hook::LayerLevelSettingsUpdated, "LevelEditorLayer", "levelSettingsUpdated", "", Role::Flush, reads::kSettings, Gesture::None, kNoOrigin},
	// ---- selection is about to change -----------------------------------------------------------
	{Hook::UiSelectObject, "EditorUI", "selectObject", "GameObject*, bool", Role::Boundary, 0, Gesture::None, kNoOrigin},
	{Hook::UiSelectObjects, "EditorUI", "selectObjects", "cocos2d::CCArray*, bool", Role::Boundary, 0, Gesture::None, kNoOrigin},
	{Hook::UiDeselectAll, "EditorUI", "deselectAll", "", Role::Boundary, 0, Gesture::None, kNoOrigin},
	{Hook::UiDeselectObject, "EditorUI", "deselectObject", "GameObject*", Role::Boundary, 0, Gesture::None, kNoOrigin},
}};

constexpr const HookSpec& specOf(Hook h) { return kHookSpecs[static_cast<std::size_t>(h)]; }

namespace detail {
constexpr bool tableInEnumOrder() {
	for (std::size_t i = 0; i < kHookSpecs.size(); ++i)
		if (static_cast<std::size_t>(kHookSpecs[i].id) != i) return false;
	return true;
}
} // namespace detail
static_assert(detail::tableInEnumOrder(), "kHookSpecs must list the hooks in the order of enum Hook");

// Other game functions the mod hooks that are NOT scopes (they start or end a session, or mark the
// editor's own save / playtest). They are listed here so the verifier checks them too.
struct LifecycleHook {
	std::string_view cls, name, params, use;
};
inline constexpr std::array<LifecycleHook, 7> kLifecycleHooks = {{
	{"LevelEditorLayer", "init", "GJGameLevel*, bool", "the editor opens: a lifetime marker is added; its onEnter starts the session"},
	{"EditorPauseLayer", "onSaveAndExit", "cocos2d::CCObject*", "session ends (before the original replaces the scene): saved and exited"},
	{"EditorPauseLayer", "onExitNoSave", "cocos2d::CCObject*", "session ends (before the original replaces the scene): exited without saving"},
	{"EditorPauseLayer", "onExitEditor", "cocos2d::CCObject*", "logged only: the button may just open a confirmation; the marker's onExit ends the session"},
	{"LevelEditorLayer", "saveLevel", "", "thorough pass before the save, keyframe after it"},
	{"LevelEditorLayer", "onPlaytest", "", "recording pauses (the game moves objects while a level is played)"},
	{"LevelEditorLayer", "onStopPlaytest", "", "recording resumes"},
}};

} // namespace ltl::rec

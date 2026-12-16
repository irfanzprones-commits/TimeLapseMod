// The recorder's view of the real editor (rec::IEditorModel on top of LevelEditorLayer / EditorUI /
// GameObject). Read-only: nothing here changes the level. Main thread only.
//
// Everything that touches game memory goes through callFaultGuarded(): a hardware fault is turned into a
// C++ exception, which the Recorder catches (it then switches itself off and the editor carries on).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "core/level_info.hpp"
#include "core/rec/editor_model.hpp"

class LevelEditorLayer;
class EditorUI;

namespace ltl::gd {

class GdEditorModel final : public ltl::rec::IEditorModel {
public:
	// The editor the model reads. Set when the editor UI exists, cleared when the editor closes.
	void attach(LevelEditorLayer* layer, EditorUI* ui) noexcept {
		layer_ = layer;
		ui_ = ui;
	}
	void detach() noexcept {
		layer_ = nullptr;
		ui_ = nullptr;
	}
	bool attached() const noexcept { return layer_ != nullptr && ui_ != nullptr; }
	LevelEditorLayer* layer() const noexcept { return layer_; }
	EditorUI* ui() const noexcept { return ui_; }
	// How many levels lost their id because another level of the list had the same one (as of the last levelInfo() /
	// otherLevels() call). Only for the log: it shows in the game whether the id works as a signal.
	std::size_t sharedIdsCleared() const noexcept { return sharedIdsCleared_; }

	// ---- rec::IEditorModel -------------------------------------------------------------------------
	// LevelEditorLayer::m_objects (what the game's own getAllObjects() returns).
	void forEachObject(ltl::FunctionRef<void(ltl::rec::Handle, std::uint64_t)> f) override;
	// CCArray::count() of the same array (O(1)).
	std::size_t objectCount() override;
	// EditorUI::getSelectedObjects().
	void forEachSelected(ltl::FunctionRef<void(ltl::rec::Handle, std::uint64_t)> f) override;
	std::size_t selectedCount() override;
	// GameObject::m_uniqueID.
	std::uint64_t identityOf(ltl::rec::Handle h) override;
	// GameObject::getSaveString(layer): what the game writes into the level data for the object.
	bool readObject(ltl::rec::Handle h, std::string& saveString) override;
	// LevelSettingsObject::getSaveString() of LevelEditorLayer::m_levelSettings.
	bool readSettings(std::string& settingsString) override;
	// GJGameLevel::m_levelName / m_autoBackupID of LevelEditorLayer::m_level, minus any id that another level shares.
	ltl::LevelInfo levelInfo() override;
	// The other entries of LocalLevelManager::m_localLevels (same rules). Empty if the list cannot be read.
	std::vector<ltl::LevelInfo> otherLevels() override;

	// ---- glue only (not part of IEditorModel) ------------------------------------------------------
	// The objects the next undo (redo = false) or redo (redo = true) may touch: what the newest entry of
	// LevelEditorLayer::m_undoObjects / m_redoObjects refers to. These are only CANDIDATES - bare numbers
	// that the recorder reads afterwards if, and only if, the same object is still in the editor's own list -
	// so a wrong guess about the entry's layout costs a missed hint (the membership scan and the thorough
	// pass repair it), never a crash.
	void forEachUndoCandidate(bool redo, ltl::FunctionRef<void(ltl::rec::Handle)> f);

private:
	LevelEditorLayer* layer_ = nullptr;
	EditorUI* ui_ = nullptr;
	std::size_t sharedIdsCleared_ = 0;
};

} // namespace ltl::gd

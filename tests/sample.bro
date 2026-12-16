// synthetic sample, structure imitates Broma; addresses are made up
[[link(android)]]
class LevelEditorLayer : GJBaseGameLayer {
	/// doc comment
	bool init(GJGameLevel* level, bool noUI) = win 0x3ed8e0, m1 0x98be0;
	GameObject* createObject(int key, cocos2d::CCPoint position, bool noUndo) = win 0x3f0820;
	void addToUndoList(UndoObject* object, bool keepRedo) = win inline, m1 0x9d6ec {
		this->m_undoObjects->addObject(object);
	}
	void removeAllObjects() = m1 0x9ffec;
	virtual void levelSettingsUpdated() = win 0x3ef860;
	cocos2d::CCArray* createObjectsFromString(gd::string const& str, bool noUndo, bool noLimit) = win 0x3f0150;
	int m_someField;
	PAD = win 0x20, android32 0x4;
}

class EditorUI : cocos2d::CCLayer {
	void moveObjectCall(EditCommand command) = win 0x1feb10;
	void moveObjectCall(cocos2d::CCObject* sender) = win 0x1feae0;
	static EditorUI* get() {
		return GameManager::get()->m_editorUI;
	}
	void transformChangeEnded() = win inline;
}

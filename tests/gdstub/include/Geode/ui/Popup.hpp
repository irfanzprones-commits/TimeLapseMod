// Stand-in for Geode 6.0.0's loader/include/Geode/ui/Popup.hpp: only what the glue uses, with the signatures of the real header.
#pragma once
#include "Geode/Geode.hpp"

namespace geode {
class Label;
class Button;
class NineSlice;

// ui/Popup.hpp:14-59
class Popup : public FLAlertLayer {
public:
	virtual void onClose(cocos2d::CCObject*);

protected:
	cocos2d::CCSize m_size;
	NineSlice* m_bgSprite = nullptr;
	Label* m_title = nullptr;
	Button* m_closeBtn = nullptr;

	~Popup();
	void registerWithTouchDispatcher() override;
	bool init(float width, float height, char const* bg = "GJ_square01.png", cocos2d::CCRect bgRect = {});
	bool init(cocos2d::CCSize size, char const* bg = "GJ_square01.png", cocos2d::CCRect bgRect = {});
	void keyBackClicked() override;
	void setTitle(std::string title, char const* font = "goldFont.fnt", float scale = .7f, float offset = 20.f);
	void setCloseButtonSpr(cocos2d::CCNode* spr, float scale = 1.f);
};

// ui/Popup.hpp:67-75
FLAlertLayer* createQuickPopup(char const* title, std::string content, char const* btn1, char const* btn2 = nullptr,
                               std::function<void(FLAlertLayer*, bool)> selected = nullptr, bool doShow = true, bool cancelledByEscape = false);
}

// Stand-in for Geode 6.0.0's loader/include/Geode/ui/TextInput.hpp (:52 class, :79 create, :128 setFilter, :141 setMaxCharCount, :182 setCallback,
// :214 setString, :217 getString).
#pragma once
#include "Geode/Geode.hpp"

namespace geode {
class TextInput : public cocos2d::CCNode {
public:
	static TextInput* create(float width, std::string placeholder, char const* font = "bigFont.fnt");
	void setFilter(std::string filter);
	void setMaxCharCount(size_t length);
	void setCallback(std::function<void(std::string const& value)> onInput);
	void setString(std::string_view str, bool triggerCallback = false);
	std::string const& getString() const;
};
}

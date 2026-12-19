// The game's own picture of every object type, taken once and kept.
//
// To draw an object exactly as the editor does, the replay needs the sprites the game builds for it: the base frame, the detail
// sprite, the glow, and the extra pieces some objects have (the eyes and teeth of a monster, the layers of a portal, the letters
// of a text). This asks the game to build ONE throw-away object per type (GameObject::createWithKey - an object that belongs to
// no level and no layer and is released at the end of the frame), reads its sprite tree into an ltl::view::ObjectProto and lets
// the object go. Which sprite follows which colour is not guessed: the game's own colour functions are called with marker
// colours and each sprite is classified by what it turned into.
//
// Nothing here is added to a layer, a level or the editor, and nothing of the editor is read. Main thread only.
#pragma once
#include <Geode/Geode.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/settings/settings.hpp"
#include "core/view/colors.hpp"
#include "core/view/metrics.hpp"
#include "core/view/quads.hpp"

namespace ltl::gd {

// The colours of the player who is watching and the game's own HSV code, for ltl::view::ColorTable.
ltl::view::ColorEnvironment gameColorEnvironment();
// The view configuration the settings ask for, with the game's colours in it (what every replay view of the mod is made with).
ltl::view::ViewConfig gameViewConfig(ltl::settings::Settings const& settings);

class ObjectBook final : public ltl::view::IObjectMetrics {
public:
	ObjectBook();
	ObjectBook(ObjectBook const&) = delete;
	ObjectBook& operator=(ObjectBook const&) = delete;
	~ObjectBook() override;

	// False when the game's sprites cannot be found at all (nothing could be drawn).
	bool init();

	// The prototype of a type; for a text object (key 914) the prototype of that text in that level font. Never null after init():
	// a type the game cannot build is a plain block.
	ltl::view::ObjectProto const* proto(std::uint32_t key, std::string const* text, int font);

	// A texture the protos refer to, by the number they carry.
	cocos2d::CCTexture2D* texture(std::uint16_t index) const { return index < m_textures.size() ? m_textures[index].data() : nullptr; }
	// A white 2x2 texture for plain rectangles (cells, highlights, grid, ground).
	std::uint16_t whiteTexture() const { return m_white; }
	// A texture by index of a file the layer loaded itself (background, ground); the book keeps it alive.
	std::uint16_t adopt(cocos2d::CCTexture2D* texture);

	ltl::view::Size naturalSize(std::uint32_t key) const override;
	ltl::view::ObjectTraits traits(std::uint32_t key) const override;

private:
	struct Entry {
		bool tried = false;
		ltl::view::ObjectProto proto;
	};
	Entry& entry(std::uint32_t key) const;
	bool build(std::uint32_t key, std::string const* text, int font, ltl::view::ObjectProto& out);
	std::uint8_t sheetRank(cocos2d::CCTexture2D* texture) const;

	mutable std::vector<Entry> m_byKey;
	std::unordered_map<std::string, std::unique_ptr<ltl::view::ObjectProto>> m_texts;
	std::vector<geode::Ref<cocos2d::CCTexture2D>> m_textures;
	std::unordered_map<cocos2d::CCTexture2D*, std::uint16_t> m_textureIndex;
	std::vector<std::pair<cocos2d::CCTexture2D*, std::uint8_t>> m_sheets;
	std::uint16_t m_white = 0;
	ltl::view::ObjectProto m_fallback;
	bool m_ready = false;
	unsigned m_failures = 0;
};

} // namespace ltl::gd

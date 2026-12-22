#include "gd/ground_probe.hpp"

#include <cmath>

#include <Geode/Geode.hpp>

using namespace geode::prelude;

namespace ltl::gd {

EditorGround measureEditorGround() noexcept {
	EditorGround out;
	try {
		GameManager* manager = GameManager::sharedState();
		LevelEditorLayer* editor = manager ? manager->m_levelEditorLayer : nullptr;
		if (!editor || !editor->getParent() || !editor->m_objectLayer || !editor->m_groundLayer) return out;
		CCNode* objects = editor->m_objectLayer;  // the level's own coordinates: where objects sit
		CCSprite* row = editor->m_groundLayer->m_ground1Sprite;
		if (!row) return out;
		// one tile of the ground: the first sprite the row holds (or the row itself if it is the picture)
		CCSprite* tile = nullptr;
		if (CCArray* kids = row->getChildren()) {
			for (unsigned i = 0; i < kids->count() && !tile; ++i) {
				auto* s = typeinfo_cast<CCSprite*>(static_cast<CCNode*>(kids->objectAtIndex(i)));
				if (s && s->getTexture()) tile = s;
			}
		}
		if (!tile && row->getTexture()) tile = row;
		if (!tile) return out;
		CCSize const size = tile->getContentSize();
		if (!(size.width > 1.f) || !(size.height > 1.f)) return out;
		// both corners of the tile, through every transform between the tile and the level (the editor's zoom and scroll included)
		CCPoint const a = objects->convertToNodeSpace(tile->convertToWorldSpace(CCPoint(0.f, 0.f)));
		CCPoint const b = objects->convertToNodeSpace(tile->convertToWorldSpace(CCPoint(size.width, size.height)));
		float const width = std::fabs(b.x - a.x), height = std::fabs(b.y - a.y);
		float const top = std::max(a.y, b.y);
		if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(top)) return out;
		float const sx = width / size.width, sy = height / size.height;
		// sanity: a floor between the bottom of the level and the top of the first screenful, a tile scale of the right order
		if (top < 0.f || top > 400.f || sx < 0.2f || sx > 5.f || sy < 0.2f || sy > 5.f) return out;
		out.valid = true;
		out.floorY = top;
		out.scaleX = sx;
		out.scaleY = sy;
	} catch (...) {
		out = EditorGround{};
	}
	return out;
}

} // namespace ltl::gd

#include "gd/object_book.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <type_traits>
#include <unordered_set>

#include "gd/default_channels.hpp"
#include "gd/seh.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

constexpr std::uint32_t kMaxKey = 8192;  // object ids above this are drawn as a block (GD's ids stay far below it)
constexpr int kMaxDepth = 8;
constexpr std::size_t kMaxParts = 64;
constexpr std::size_t kMaxTexts = 2048;

// The colours the probe pushes through the game's own colour functions. A sprite that comes out one of them follows that channel.
constexpr ccColor3B kBaseMarker{250, 3, 7}, kDetailMarker{5, 251, 9}, kGlowMarker{11, 13, 252};
constexpr std::uint32_t kBlackChannel = 1010;

bool same(ccColor3B const& a, ccColor3B const& b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

struct Raw {
	CCSprite* sprite = nullptr;
	CCAffineTransform toObject;  // the sprite's own coordinates (origin: bottom left of its rectangle) -> around the object's centre
	ccColor3B color{255, 255, 255};  // what the game created it with
	GLubyte alpha = 255;
	bool glow = false, detail = false, root = false;
	ltl::view::Role role = ltl::view::Role::Base;
};

// Runs `f` inside the fault guard: false when it raised a hardware fault instead of returning. (A probe that goes wrong costs that probe,
// not the whole type: the sprites already read stay valid.)
template <class F>
bool guarded(F&& f) {
	return callFaultGuarded([](void* c) { (*static_cast<std::remove_reference_t<F>*>(c))(); }, &f);
}

// What collect() carries down the sprite tree.
struct Walk {
	std::vector<Raw>& out;
	std::unordered_set<CCNode*>& seen;
	// The object and the sprites it holds as its own pieces (detail, animated picture): taken even when the game keeps them hidden. The
	// game hides an object and its pieces until the object is on screen in a layer; the editor shows them, so the viewer must too.
	std::unordered_set<CCNode*> const& own;
	int hidden = 0;  // other sprites left out because the game keeps them hidden (for the log)
	// Take pieces the game keeps hidden. A big saw is mirrored quarters, the others children of the object and of its detail sprite.
	bool takeHidden = false;
	int unhidden = 0;
	std::string* notes = nullptr;  // one entry per sprite seen (for the log)
};

// The sprites under `node` in the order the engine draws them: children behind the node, the node, the children in front.
void collect(Walk& walk, CCNode* node, CCAffineTransform const& toObject, int depth, bool detail) {
	std::vector<Raw>& out = walk.out;
	if (!node || depth > kMaxDepth || out.size() >= kMaxParts || !walk.seen.insert(node).second) return;
	if (auto* s = typeinfo_cast<CCSprite*>(node); s && walk.notes) {
		ccColor3B const c = s->getDisplayedColor();
		*walk.notes += " [d" + std::to_string(depth) + " z" + std::to_string(s->getZOrder()) + (s->isVisible() ? " shown" : " hidden") +
			" a" + std::to_string(s->getDisplayedOpacity()) + " rgb " + std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b) + "]";
	}
	if (!node->isVisible() && !walk.own.count(node)) {
		bool const sprite = typeinfo_cast<CCSprite*>(node) != nullptr;
		if (!walk.takeHidden) {
			if (sprite) ++walk.hidden;
			return;
		}
		if (sprite) ++walk.unhidden;
	}
	std::vector<CCNode*> kids;
	if (CCArray* children = node->getChildren()) {
		for (unsigned i = 0; i < children->count(); ++i)
			if (auto* kid = static_cast<CCNode*>(children->objectAtIndex(i))) kids.push_back(kid);
	}
	std::stable_sort(kids.begin(), kids.end(), [](CCNode* a, CCNode* b) { return a->getZOrder() < b->getZOrder(); });
	auto visitKid = [&](CCNode* kid) {
		collect(walk, kid, CCAffineTransformConcat(kid->nodeToParentTransform(), toObject), depth + 1, detail);
	};
	std::size_t i = 0;
	for (; i < kids.size() && kids[i]->getZOrder() < 0; ++i) visitKid(kids[i]);
	if (auto* sprite = typeinfo_cast<CCSprite*>(node)) {
		// (a big saw's main sprite is marked "don't draw" when its children make up the whole picture: drawing it doubles one quarter)
		if (sprite->getTexture() && sprite->getDisplayedOpacity() > 0 && !(sprite->getDontDraw() && !kids.empty())) {
			Raw r;
			r.sprite = sprite;
			r.toObject = toObject;
			r.color = sprite->getDisplayedColor();
			r.alpha = sprite->getDisplayedOpacity();
			r.detail = detail;
			out.push_back(r);
		}
	}
	for (; i < kids.size(); ++i) visitKid(kids[i]);
}

struct BuildJob {
	std::uint32_t key = 0;
	std::string const* text = nullptr;
	bool defaultFont = true;
	std::vector<Raw> parts;
	ltl::view::ObjectTraits traits;
	float width = 30.f, height = 30.f;
	bool probed = false, ok = false;
	bool woke = false, animated = false, objectBlack = false, colorBlack = false;
	int unhiddenParts = 0;
	bool setupTried = false, setupOk = false;
	int childrenAfterSetup = 0;
	bool fromEditor = false, fromTable = false, addedColorSprite = false;
	std::string notes;
	int rootParts = 0, baseParts = 0, detailParts = 0, glowParts = 0, fixedParts = 0, hiddenParts = 0, forcedParts = 0;
};

// The channel an object follows when its record says "default": the game's own rule (GJSpriteColor::getColorMode): a channel the object
// was given, else the type's default. 0: the game does not recolour that part at all - it keeps the colour it was created with.
int effectiveChannel(GJSpriteColor const* c) {
	if (!c) return 0;
	return (c->m_defaultColorID == c->m_colorID || c->m_colorID != 0) ? c->m_colorID : c->m_defaultColorID;
}

// What happened to each part when `apply` handed the game the marker colour.
struct Response {
	std::vector<bool> follows;              // it shows the marker: it follows that colour channel
	std::vector<bool> forced;               // it changed to something else: the game insists on a colour of its own (black hazards)
	std::vector<ccColor3B> forcedColor;
};

// Every part starts from the colour it was created with. Leaves every part as it was created.
template <class F>
Response respondsTo(std::vector<Raw> const& parts, ccColor3B const& marker, F&& apply) {
	Response hit;
	hit.follows.assign(parts.size(), false);
	hit.forced.assign(parts.size(), false);
	hit.forcedColor.assign(parts.size(), ccColor3B{0, 0, 0});
	for (Raw const& r : parts) r.sprite->setColor(r.color);
	guarded(apply);
	for (std::size_t i = 0; i < parts.size(); ++i) {
		ccColor3B const now = parts[i].sprite->getDisplayedColor(), was = parts[i].color;
		if (same(now, was)) continue;
		// (a coloured piece under a recoloured parent shows its own colour times the marker)
		auto const times = [](GLubyte a, GLubyte b) { return static_cast<GLubyte>(a * b / 255); };
		if (same(now, marker) || same(now, ccColor3B{times(was.r, marker.r), times(was.g, marker.g), times(was.b, marker.b)})) {
			hit.follows[i] = true;
		} else {
			hit.forced[i] = true;
			hit.forcedColor[i] = now;
		}
	}
	for (Raw const& r : parts) r.sprite->setColor(r.color);
	return hit;
}

// The editor's own object of this type, when one is placed (only read, never changed). The game has set that one up in full; the bare
// copy made here comes without its default channels, which is why black saws and monsters came out white.
GameObject* placedObject(int key) {
	auto* editor = LevelEditorLayer::get();
	if (!editor || !editor->m_objects) return nullptr;
	for (unsigned i = 0; i < editor->m_objects->count(); ++i) {
		auto* o = static_cast<GameObject*>(editor->m_objects->objectAtIndex(i));
		if (o && o->m_objectID == key) return o;
	}
	return nullptr;
}

// Runs inside the fault guard: asks the game for the object and reads its sprites.
void buildObject(void* context) {
	auto& job = *static_cast<BuildJob*>(context);
	GameObject* obj = GameObject::createWithKey(static_cast<int>(job.key));
	if (!obj) return;
	if (job.text) {
		if (auto* words = typeinfo_cast<TextGameObject*>(obj)) words->updateTextObject(*job.text, job.defaultFont);
	}

	GameObject* const placed = placedObject(static_cast<int>(job.key));
	job.fromEditor = placed != nullptr;

	// createWithKey alone can leave a type with only its main sprite: a saw then is one quarter, without the other quarters and the black
	// body. The game adds those in setupCustomSprites. Only a bare object is set up, so nothing gets added twice.
	if (!job.text && (!obj->getChildren() || obj->getChildren()->count() == 0) && !obj->m_colorSprite) {
		if (auto* box = ObjectToolbox::sharedState()) {
			if (char const* frame = box->intKeyToFrame(static_cast<int>(job.key))) {
				job.setupTried = true;
				// the detail sprite (a cogwheel's black body) comes first, so that the setup can hang the other quarters on it
				std::string color = frame;
				auto const end = color.rfind("_001.png");
				auto* cache = CCSpriteFrameCache::sharedSpriteFrameCache();
				if (end != std::string::npos && cache && (!placed || placed->m_colorSprite)) {
					color.insert(end, "_color");
					if (cache->spriteFrameByName(color.c_str()))
						job.addedColorSprite = guarded([obj, &color] { obj->addColorSprite(color); });
				}
				job.setupOk = guarded([obj, frame] { obj->setupCustomSprites(frame); });
				job.childrenAfterSetup = (obj->getChildren() ? static_cast<int>(obj->getChildren()->count()) : 0) + (obj->m_colorSprite ? 1 : 0);
			}
		}
	}

	// Objects the game keeps asleep until they come into view (saws, monsters, orbs: the "enhanced" and animated ones) are created hidden,
	// with the pieces they draw switched off. The editor draws every object that is on screen, so wake this one the way the game does.
	job.woke = guarded([obj] { obj->activateObject(); });

	// The detail sprite is kept apart from the object so that the editor can batch it. For a copy that stands on its own the game
	// attaches it to the object itself, in its real place and drawing order (behind or in front).
	CCSprite* colorSprite = obj->m_colorSprite;
	if (colorSprite && !colorSprite->getParent()) guarded([obj] { obj->addColorSpriteToSelf(); });

	std::unordered_set<CCNode*> own{obj};
	if (colorSprite) own.insert(colorSprite);
	auto* moving = typeinfo_cast<AnimatedGameObject*>(obj);
	if (moving && moving->m_animatedSprite) own.insert(moving->m_animatedSprite);
	if (moving && moving->m_childSprite) own.insert(moving->m_childSprite);

	CCPoint const anchor = obj->getAnchorPointInPoints();
	std::unordered_set<CCNode*> seen;
	Walk walk{job.parts, seen, own};
	// (animated objects hide animation pieces on purpose, so they keep the old rule)
	walk.takeHidden = !moving;
	walk.notes = &job.notes;
	collect(walk, obj, CCAffineTransformMake(1.f, 0.f, 0.f, 1.f, -anchor.x, -anchor.y), 0, false);
	for (Raw& r : job.parts)
		if (r.sprite == obj) r.root = true;
	job.rootParts = static_cast<int>(job.parts.size());

	// pieces the game keeps next to the object instead of under it (the detail sprite, the glow, the picture of an animated object)
	CCPoint const here = obj->getPosition();
	CCAffineTransform const toCentre = CCAffineTransformMake(1.f, 0.f, 0.f, 1.f, -here.x, -here.y);
	auto sibling = [&](CCSprite* s, bool glow, bool detail) {
		if (!s || seen.count(s)) return;
		std::size_t const before = job.parts.size();
		std::unordered_set<CCNode*> local;
		Walk side{job.parts, local, own};
		side.takeHidden = walk.takeHidden;
		side.notes = walk.notes;
		collect(side, s, CCAffineTransformConcat(s->nodeToParentTransform(), toCentre), 0, detail);
		walk.hidden += side.hidden;
		walk.unhidden += side.unhidden;
		for (std::size_t i = before; i < job.parts.size(); ++i) job.parts[i].glow = glow;
		seen.insert(local.begin(), local.end());
	};
	CCSprite* glowSprite = obj->m_hasNoGlow ? nullptr : obj->m_glowSprite;
	// (a sprite the object holds both ways - as child and as member - was already collected: keep what it is)
	if (colorSprite && seen.count(colorSprite)) {
		for (Raw& r : job.parts) {
			for (CCNode* n = r.sprite; n; n = n->getParent()) {
				if (n == colorSprite) {
					r.detail = true;
					break;
				}
				if (n == obj) break;
			}
		}
	}
	sibling(colorSprite, false, true);
	sibling(glowSprite, true, false);
	if (glowSprite && seen.count(glowSprite)) {
		for (Raw& r : job.parts)
			for (CCNode* n = r.sprite; n; n = n->getParent()) {
				if (n == glowSprite) {
					r.glow = true;
					break;
				}
				if (n == obj) break;
			}
	}
	// an animated object (a monster, a bat, a spider ...) draws its picture with an animated sprite and a child sprite of its own
	if (moving) {
		job.animated = true;
		sibling(moving->m_animatedSprite, false, false);
		sibling(moving->m_childSprite, false, false);
	}

	// what the game says about the type
	job.traits.defaultBase = static_cast<std::uint32_t>(std::max(0, effectiveChannel(obj->m_baseColor)));
	job.traits.defaultDetail = static_cast<std::uint32_t>(std::max(0, effectiveChannel(obj->m_detailColor)));
	job.traits.defaultZLayer = static_cast<std::int32_t>(obj->m_defaultZLayer);
	job.traits.defaultZOrder = obj->m_defaultZOrder;
	job.traits.glowIsLbg = obj->m_glowColorIsLBG;
	job.traits.glowKeepsColor = obj->m_cantColorGlow || obj->m_customGlowColor;
	CCSize const size = obj->getContentSize();
	if (size.width > 0.f && size.height > 0.f) {
		job.width = size.width;
		job.height = size.height;
	}
	job.hiddenParts = walk.hidden;
	job.unhiddenParts = walk.unhidden;
	job.colorBlack = obj->m_isColorSpriteBlack;
	job.objectBlack = obj->m_isObjectBlack;
	// the built-in table first: it also knows the types that no longer have an object in the level
	if (auto const* known = defaultChannelsFor(job.key)) {
		job.fromTable = true;
		if (known->base) job.traits.defaultBase = known->base;
		if (known->detail) job.traits.defaultDetail = known->detail;
	}
	// the game's own object wins over the table
	if (placed) {
		// the type's default channels (not m_colorID: that is what the user chose for that one object, and the recording has it)
		if (placed->m_baseColor && placed->m_baseColor->m_defaultColorID > 0)
			job.traits.defaultBase = static_cast<std::uint32_t>(placed->m_baseColor->m_defaultColorID);
		if (placed->m_detailColor && placed->m_detailColor->m_defaultColorID > 0)
			job.traits.defaultDetail = static_cast<std::uint32_t>(placed->m_detailColor->m_defaultColorID);
		job.colorBlack = placed->m_isColorSpriteBlack;
		job.objectBlack = placed->m_isObjectBlack;
	}
	if (job.colorBlack && job.traits.defaultDetail == 0) job.traits.defaultDetail = kBlackChannel;
	// "Black" objects (saws, spikes and other hazards) are black unless the level gives them a channel
	if (job.objectBlack && job.traits.defaultBase == 0) job.traits.defaultBase = kBlackChannel;

	// which sprite follows which colour: ask the game's own colour code. The game recolours an object through updateMainColor(colour) and
	// updateSecondaryColor(colour) (and the setters behind them); a sprite that ends up another colour than it was created in follows.
	Response const base = respondsTo(job.parts, kBaseMarker, [obj] {
		obj->setObjectColor(kBaseMarker);
		obj->updateMainColor(kBaseMarker);
	});
	Response const detail = respondsTo(job.parts, kDetailMarker, [obj] {
		obj->setChildColor(kDetailMarker);
		obj->updateSecondaryColor(kDetailMarker);
	});
	std::vector<bool> glowHit(job.parts.size(), false);
	if (glowSprite) glowHit = respondsTo(job.parts, kGlowMarker, [obj] { obj->setGlowColor(kGlowMarker); }).follows;
	for (std::size_t i = 0; i < job.parts.size(); ++i) {
		Raw& r = job.parts[i];
		bool const followsBase = base.follows[i], followsDetail = detail.follows[i];
		if (r.glow || glowHit[i]) r.role = ltl::view::Role::Glow;
		else if (followsDetail && !followsBase) r.role = ltl::view::Role::Detail;
		else if (followsBase && !followsDetail) r.role = ltl::view::Role::Base;
		else if (followsBase && followsDetail) r.role = r.detail ? ltl::view::Role::Detail : ltl::view::Role::Base;  // both reach it: where it hangs decides
		else if (base.forced[i] || detail.forced[i]) {  // the game painted it its own colour: that is what the editor shows
			r.role = ltl::view::Role::Fixed;
			r.color = base.forced[i] ? base.forcedColor[i] : detail.forcedColor[i];
			++job.forcedParts;
		} else if (r.detail && job.colorBlack) {
			r.role = ltl::view::Role::Fixed;
			r.color = ccColor3B{0, 0, 0};
		} else if (r.root) {
			r.role = ltl::view::Role::Base;
			if (job.objectBlack) r.color = ccColor3B{0, 0, 0};
		} else r.role = r.detail ? ltl::view::Role::Detail : ltl::view::Role::Fixed;
		if (r.role == ltl::view::Role::Glow) r.glow = true;
		switch (r.role) {
			case ltl::view::Role::Base: ++job.baseParts; break;
			case ltl::view::Role::Detail: ++job.detailParts; break;
			case ltl::view::Role::Glow: ++job.glowParts; break;
			case ltl::view::Role::Fixed: ++job.fixedParts; break;
		}
	}
	job.probed = true;
	job.ok = !job.parts.empty();
}

} // namespace

ltl::view::ColorEnvironment gameColorEnvironment() {
	ltl::view::ColorEnvironment env;
	if (auto* gm = GameManager::sharedState()) {
		ccColor3B const p1 = gm->colorForIdx(gm->getPlayerColor());
		ccColor3B const p2 = gm->colorForIdx(gm->getPlayerColor2());
		env.player1 = {p1.r, p1.g, p1.b};
		env.player2 = {p2.r, p2.g, p2.b};
	}
	env.hsv = [](ltl::view::Rgb c, ltl::view::Hsv const& s) {
		ccColor3B const out = GameToolbox::transformColor(ccColor3B{c.r, c.g, c.b}, ccHSVValue{s.h, s.s, s.v, s.addS, s.addV});
		return ltl::view::Rgb{out.r, out.g, out.b};
	};
	return env;
}

ltl::view::ViewConfig gameViewConfig(ltl::settings::Settings const& settings) {
	ltl::view::ViewConfig cfg = ltl::settings::viewConfig(settings);
	cfg.colorEnv = gameColorEnvironment();
	return cfg;
}

ObjectBook::ObjectBook() : m_byKey(kMaxKey) {}
ObjectBook::~ObjectBook() = default;

std::uint16_t ObjectBook::adopt(CCTexture2D* texture) {
	if (!texture) return m_white;
	auto const it = m_textureIndex.find(texture);
	if (it != m_textureIndex.end()) return it->second;
	if (m_textures.size() >= 60000) return m_white;
	auto const index = static_cast<std::uint16_t>(m_textures.size());
	m_textures.emplace_back(texture);
	m_textureIndex.emplace(texture, index);
	return index;
}

std::uint8_t ObjectBook::sheetRank(CCTexture2D* texture) const {
	for (auto const& [tex, rank] : m_sheets)
		if (tex == texture) return rank;
	return 4;
}

bool ObjectBook::init() {
	m_textures.clear();
	m_textureIndex.clear();
	// index 0 is never a real texture: it keeps "no texture" apart from the first one
	m_textures.emplace_back();

	// the plain white rectangle texture
	GLubyte pixels[2 * 2 * 4];
	std::fill(std::begin(pixels), std::end(pixels), GLubyte{255});
	auto* white = new (std::nothrow) CCTexture2D();
	if (!white) return false;
	if (!white->initWithData(pixels, kCCTexture2DPixelFormat_RGBA8888, 2, 2, CCSize(2.f, 2.f))) {
		white->release();
		return false;
	}
	white->autorelease();
	m_white = adopt(white);

	// the order the game draws its sprite sheets in, inside one layer
	if (auto* cache = CCTextureCache::sharedTextureCache()) {
		std::uint8_t rank = 0;
		for (char const* name : {"GJ_GameSheet.png", "GJ_GameSheet02.png", "GJ_GameSheet03.png", "GJ_GameSheet04.png"}) {
			if (CCTexture2D* t = cache->addImage(name, false)) m_sheets.emplace_back(t, rank);
			++rank;
		}
	}

	// a plain block is the stand-in for everything the game cannot build
	for (std::uint32_t key : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 39u, 40u, 103u}) {
		ltl::view::ObjectProto p;
		if (build(key, nullptr, 0, p)) {
			m_fallback = std::move(p);
			m_ready = true;
			break;
		}
	}
	return m_ready;
}

ObjectBook::Entry& ObjectBook::entry(std::uint32_t key) const {
	Entry& e = m_byKey[key];
	if (!e.tried) {
		e.tried = true;
		// (const_cast: the book is logically a cache)
		auto& self = const_cast<ObjectBook&>(*this);
		if (!self.build(key, nullptr, 0, e.proto)) e.proto = m_fallback;
	}
	return e;
}

ltl::view::ObjectProto const* ObjectBook::proto(std::uint32_t key, std::string const* text, int font) {
	if (!m_ready) return nullptr;
	if (key == ltl::view::kTextObjectKey && text && !text->empty()) {
		std::string const id = std::to_string(font) + ':' + *text;
		auto const it = m_texts.find(id);
		if (it != m_texts.end()) return it->second.get();
		if (m_texts.size() >= kMaxTexts) m_texts.clear();  // no text is dear to make again, and a recording can hold any number of them
		auto made = std::make_unique<ltl::view::ObjectProto>();
		if (!build(key, text, font, *made)) *made = entry(key).proto;
		return m_texts.emplace(id, std::move(made)).first->second.get();
	}
	if (key >= kMaxKey) return &m_fallback;
	return &entry(key).proto;
}

ltl::view::Size ObjectBook::naturalSize(std::uint32_t key) const {
	if (!m_ready) return {30.0, 30.0};
	ltl::view::ObjectProto const& p = key >= kMaxKey ? m_fallback : entry(key).proto;
	return p.size;
}

ltl::view::ObjectTraits ObjectBook::traits(std::uint32_t key) const {
	if (!m_ready) return {};
	return (key >= kMaxKey ? m_fallback : entry(key).proto).traits;
}

bool ObjectBook::build(std::uint32_t key, std::string const* text, int font, ltl::view::ObjectProto& out) {
	if (m_failures > 20) return false;  // the game kept failing: stop asking
	BuildJob job;
	job.key = key;
	job.text = text;
	job.defaultFont = font == 0;
	bool ran = false;
	try {
		ran = callFaultGuarded([](void* c) { buildObject(c); }, &job);
	} catch (std::exception const& e) {
		log::warn("[LTL] could not build object {}: {}", key, e.what());
	} catch (...) {
		log::warn("[LTL] could not build object {}", key);
	}
	if (!ran || !job.ok) {
		++m_failures;
		return false;
	}

	out = ltl::view::ObjectProto{};
	out.traits = job.traits;
	float maxX = 0.f, maxY = 0.f;
	for (Raw const& r : job.parts) {
		CCTexture2D* texture = r.sprite->getTexture();
		if (!texture) continue;
		ccV3F_C4B_T2F_Quad const q = r.sprite->getQuad();
		ltl::view::ProtoPart part;
		ccV3F_C4B_T2F const* corner[4] = {&q.tl, &q.bl, &q.tr, &q.br};
		for (int i = 0; i < 4; ++i) {
			CCPoint const p = CCPointApplyAffineTransform(CCPoint(corner[i]->vertices.x, corner[i]->vertices.y), r.toObject);
			part.pos[static_cast<std::size_t>(i)] = {p.x, p.y};
			part.uv[static_cast<std::size_t>(i)] = {corner[i]->texCoords.u, corner[i]->texCoords.v};
			if (r.role != ltl::view::Role::Glow) {
				maxX = std::max(maxX, std::fabs(p.x));
				maxY = std::max(maxY, std::fabs(p.y));
			}
		}
		part.texture = adopt(texture);
		part.sheet = r.role == ltl::view::Role::Glow ? 0 : sheetRank(texture);
		part.premultiplied = texture->hasPremultipliedAlpha();
		part.role = r.role;
		// The colour the game created the part in. A part that follows a channel is recoloured by the game only when the object HAS a
		// channel for it (the view then replaces this colour); an object whose channel is 0 is never recoloured, so a black saw or a
		// light blue decoration keeps exactly the colour it was created in. (Forcing white here is what made them come out white.)
		part.own = {r.color.r, r.color.g, r.color.b};
		part.ownAlpha = r.alpha;
		out.parts.push_back(part);
	}
	if (out.parts.empty()) return false;
	{
		// one line per type, for the log: what was built and how it was read (what to send when something still looks wrong)
		int const body = job.baseParts + job.detailParts + job.fixedParts;
		std::string line = "[LTL] object " + std::to_string(key) + ": " + std::to_string(job.parts.size()) + " parts (base " + std::to_string(job.baseParts) +
			", detail " + std::to_string(job.detailParts) + ", glow " + std::to_string(job.glowParts) + ", fixed " + std::to_string(job.fixedParts) +
			"; own sprites " + std::to_string(job.rootParts) + "), default channels " + std::to_string(job.traits.defaultBase) + "/" +
			std::to_string(job.traits.defaultDetail);
		if (job.objectBlack) line += ", black object";
		if (job.colorBlack) line += ", black detail";
		if (job.forcedParts > 0) line += ", " + std::to_string(job.forcedParts) + " painted by the game";
		if (job.hiddenParts > 0) line += ", " + std::to_string(job.hiddenParts) + " hidden sprites left out";
		if (job.unhiddenParts > 0) line += ", " + std::to_string(job.unhiddenParts) + " hidden sprites taken";
		if (job.setupTried) line += job.setupOk ? ", setup added " + std::to_string(job.childrenAfterSetup) : std::string(", setup faulted");
		if (job.addedColorSprite) line += ", detail sprite added";
		line += job.fromEditor ? ", defaults read from the editor" : job.fromTable ? ", defaults from the built-in table" : ", defaults of the bare copy";
		if (job.animated) line += ", animated";
		if (!job.woke) line += ", could not wake it";
		if (body == 0) line += ", NO BODY PART (only a glow)";
		if (body == 0 || !job.woke) log::warn("{}", line);
		else log::info("{}", line);
		if (job.childrenAfterSetup > 0 || job.hiddenParts > 0 || job.unhiddenParts > 0 || job.traits.defaultDetail == kBlackChannel) log::info("[LTL] object {} sprites:{}", key, job.notes);
	}
	out.size = {maxX > 0.f ? maxX * 2.0 : job.width, maxY > 0.f ? maxY * 2.0 : job.height};
	return true;
}

} // namespace ltl::gd

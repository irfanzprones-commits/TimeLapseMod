// Phase 5: the replay layer (see replay_layer.hpp). Option A of the design, simplified:
//   * object sprites come from the game's own sprite frames: ObjectToolbox::intKeyToFrame(key) names the frame,
//     CCSpriteFrameCache holds it. Only the base frame is drawn.
//   * one CCSpriteBatchNode per (texture, z layer); sprites are pooled: a sprite that is not needed is hidden and kept for
//     the next object, never removed from the batch (CCSpriteBatchNode::removeChild moves every quad behind it).
//   * the level's coordinates live in one content node: scale = the camera's zoom, position = where the camera looks.
//   * the layer clips itself with the GL scissor box in visit().
// What this does NOT reproduce: per-object z order inside a z layer, detail sprites, glow, blending, HSV and opacity of colour
// channels, animations, particles. Colours are approximate (see core/view/colors.hpp).
#include "gd/replay_layer.hpp"

#include <Geode/Geode.hpp>

#include "gd/steady_clock.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <new>
#include <unordered_map>
#include <vector>

using namespace geode::prelude;

namespace ltl::gd {

namespace {

using Clock = std::chrono::steady_clock;

double nowMs() { return steadyNowMs(); }  // the clock of the viewer's input and frame hooks (gd/steady_clock.hpp)
double msSince(Clock::time_point t0) {
	return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

constexpr std::uint32_t kMaxKey = 8192;  // object ids above this are drawn with the box frame (GD's ids stay far below it)
constexpr int kCellZ = -1000000;         // the aggregate layer is below every object batch,
constexpr int kHighlightZ = 1000000;     // the change highlights above all of them
constexpr int kMaxZ = 64;                // GD's z layers run from -3 (B4) to 11 (T4); a recording with another value is drawn in the nearest
                                         // of -kMaxZ..kMaxZ, so that a damaged file cannot make one batch node per value

int clampZ(std::int32_t z) { return z < -kMaxZ ? -kMaxZ : (z > kMaxZ ? kMaxZ : static_cast<int>(z)); }

ccColor3B tint(ltl::view::Rgb c) { return ccColor3B{c.r, c.g, c.b}; }

GLubyte toByte(float alpha) {
	if (!(alpha > 0.f)) return 0;  // also NaN
	if (alpha >= 1.f) return 255;
	return static_cast<GLubyte>(alpha * 255.f + 0.5f);
}

// While it lives, drawing is clipped to the node's rectangle (in the screen's points). Restores the state it found.
// `scaleX/Y` > 0: the drawing goes into an off-screen target that is `scale` pixels per point from its own origin; the box is made
// in that target's pixels (the game's view knows only the game's window). Otherwise the game's view makes the box.
class ScissorScope {
public:
	ScissorScope(CCNode& node, float scaleX, float scaleY) {
		m_wasOn = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
		if (m_wasOn) glGetIntegerv(GL_SCISSOR_BOX, m_box);
		CCSize const& size = node.getContentSize();
		CCPoint const a = node.convertToWorldSpace(CCPoint(0.f, 0.f));
		CCPoint const b = node.convertToWorldSpace(CCPoint(size.width, size.height));
		float const x = std::min(a.x, b.x), y = std::min(a.y, b.y), w = std::fabs(b.x - a.x), h = std::fabs(b.y - a.y);
		glEnable(GL_SCISSOR_TEST);
		if (scaleX > 0.f && scaleY > 0.f) {
			glScissor(static_cast<GLint>(std::floor(x * scaleX)), static_cast<GLint>(std::floor(y * scaleY)),
			          static_cast<GLsizei>(std::ceil(w * scaleX)), static_cast<GLsizei>(std::ceil(h * scaleY)));
		} else {
			CCDirector::sharedDirector()->getOpenGLView()->setScissorInPoints(x, y, w, h);
		}
	}
	~ScissorScope() {
		if (m_wasOn) glScissor(m_box[0], m_box[1], m_box[2], m_box[3]);
		else glDisable(GL_SCISSOR_TEST);
	}
	ScissorScope(ScissorScope const&) = delete;
	ScissorScope& operator=(ScissorScope const&) = delete;

private:
	bool m_wasOn = false;
	GLint m_box[4] = {0, 0, 0, 0};
};

} // namespace

// ------------------------------------------------------------------------------------------------ the frames

struct FrameInfo {
	CCSpriteFrame* frame = nullptr;  // retained by the FrameBook
	CCTexture2D* texture = nullptr;
	float w = 30.f, h = 30.f;        // natural size in level units
	bool tried = false;
};

// Object type -> sprite frame, found lazily and kept. Also answers the view's "how big is this object" (the frame's size in
// points, which is level units: GD's blocks are 30 points wide).
class FrameBook final : public ltl::view::IObjectMetrics {
public:
	FrameBook() : m_byKey(kMaxKey) {}
	FrameBook(FrameBook const&) = delete;
	FrameBook& operator=(FrameBook const&) = delete;
	~FrameBook() override {
		for (auto& fi : m_byKey)
			if (fi.frame) fi.frame->release();
		if (m_box.frame) m_box.frame->release();
	}

	// The plain block's frame: used for boxes, cells and highlights, and for every object whose own frame cannot be found.
	bool initBox() {
		for (int key : {1, 2, 3, 4, 5, 6, 7, 8, 9, 39, 40, 103}) {
			m_box = lookup(key);
			if (m_box.frame) return true;
		}
		return false;
	}
	FrameInfo const& box() const { return m_box; }

	// Never has a null frame once initBox() succeeded.
	FrameInfo const& get(std::uint32_t key) const {
		if (key >= kMaxKey) return m_box;
		FrameInfo& fi = m_byKey[key];
		if (!fi.tried) fi = lookup(static_cast<int>(key));
		return fi.frame ? fi : m_box;
	}

	ltl::view::Size naturalSize(std::uint32_t key) const override {
		FrameInfo const& fi = get(key);
		return {static_cast<double>(fi.w), static_cast<double>(fi.h)};
	}

private:
	static FrameInfo lookup(int key) {
		FrameInfo fi;
		fi.tried = true;
		auto* toolbox = ObjectToolbox::sharedState();
		auto* cache = CCSpriteFrameCache::sharedSpriteFrameCache();
		if (!toolbox || !cache) return fi;
		char const* name = toolbox->intKeyToFrame(key);
		if (!name || !*name) return fi;
		CCSpriteFrame* frame = cache->spriteFrameByName(name);
		if (!frame) return fi;
		CCTexture2D* texture = frame->getTexture();
		if (!texture) return fi;  // a batch node cannot be made without one
		frame->retain();
		fi.frame = frame;
		fi.texture = texture;
		CCSize const& size = frame->getOriginalSize();
		if (size.width > 0.f && size.height > 0.f) {
			fi.w = size.width;
			fi.h = size.height;
		}
		return fi;
	}

	mutable std::vector<FrameInfo> m_byKey;
	FrameInfo m_box;
};

// ------------------------------------------------------------------------------------------------ the port

namespace {

struct SpriteRef {
	CCSprite* sprite = nullptr;
	CCSpriteFrame* frame = nullptr;  // the frame the sprite shows now (the FrameBook keeps it alive)
};

struct Batch {
	CCSpriteBatchNode* node = nullptr;  // a child of the content node
	std::vector<SpriteRef> idle;        // hidden sprites, ready for the next object
	std::size_t total = 0;              // sprites created for this batch
};

struct BatchKey {
	CCTexture2D* texture = nullptr;
	int z = 0;
	bool operator==(BatchKey const& o) const { return texture == o.texture && z == o.z; }
};
struct BatchKeyHash {
	std::size_t operator()(BatchKey const& k) const noexcept {
		return std::hash<void*>{}(static_cast<void*>(k.texture)) * 31u + std::hash<int>{}(k.z);
	}
};

// A set of sprites that follow a list that changes every frame (the cell quads, the highlights).
struct Overlay {
	Batch* batch = nullptr;
	std::vector<SpriteRef> sprites;
	std::size_t shown = 0;
};

} // namespace

class ReplayPort final : public ltl::view::IScenePort {
public:
	ReplayPort(CCNode* content, CCLayerColor* background, FrameBook& book) : m_content(content), m_background(background), m_book(book) { m_slots.emplace_back(); }

	ltl::view::NodeId createObject(ltl::view::ObjectVisual const& v) override {
		Slot s;
		if (!bind(s, v)) return ltl::view::kNoNode;
		ltl::view::NodeId id;
		if (!m_freeSlots.empty()) {
			id = m_freeSlots.back();
			m_freeSlots.pop_back();
			m_slots[id] = s;
		} else {
			id = static_cast<ltl::view::NodeId>(m_slots.size());
			m_slots.push_back(s);
		}
		++m_inUse;
		return id;
	}

	void updateObject(ltl::view::NodeId id, ltl::view::ObjectVisual const& v) override {
		if (!valid(id)) return;
		// A failure here leaves the sprite as it was (stale, not broken): there is nothing better to do with one object.
		if (!bind(m_slots[id], v)) ++m_updateFailures;
	}

	void destroyObject(ltl::view::NodeId id) override {
		if (!valid(id)) return;
		Slot& s = m_slots[id];
		hide(s);
		s = Slot{};
		m_freeSlots.push_back(id);
		--m_inUse;
	}

	void setCells(ltl::view::CellQuad const* quads, std::size_t count) override {
		FrameInfo const& box = m_book.box();
		count = prepare(m_cells, kCellZ, count);
		for (std::size_t i = 0; i < count; ++i) {
			ltl::view::CellQuad const& q = quads[i];
			CCSprite* sp = m_cells.sprites[i].sprite;
			sp->setPosition(CCPoint(q.x, q.y));
			sp->setScaleX(q.size / box.w);
			sp->setScaleY(q.size / box.h);
			sp->setColor(tint(q.color));
			sp->setOpacity(toByte(q.alpha));
			if (i >= m_cells.shown) sp->setVisible(true);
		}
		for (std::size_t i = count; i < m_cells.shown; ++i) m_cells.sprites[i].sprite->setVisible(false);
		m_cells.shown = count;
	}

	void setHighlights(ltl::view::HighlightQuad const* quads, std::size_t count) override {
		FrameInfo const& box = m_book.box();
		count = prepare(m_highlights, kHighlightZ, count);
		for (std::size_t i = 0; i < count; ++i) {
			ltl::view::HighlightQuad const& q = quads[i];
			CCSprite* sp = m_highlights.sprites[i].sprite;
			sp->setPosition(CCPoint(q.x, q.y));
			sp->setScaleX(q.w / box.w);
			sp->setScaleY(q.h / box.h);
			sp->setRotation(q.rotation);
			sp->setColor(tint(q.color));
			sp->setOpacity(toByte(q.alpha));
			if (i >= m_highlights.shown) sp->setVisible(true);
		}
		for (std::size_t i = count; i < m_highlights.shown; ++i) m_highlights.sprites[i].sprite->setVisible(false);
		m_highlights.shown = count;
	}

	void setView(ltl::view::Camera const& camera, ltl::view::Size viewport) override {
		m_background->setContentSize(CCSize(static_cast<float>(viewport.w), static_cast<float>(viewport.h)));
		double const zoom = camera.zoom;
		m_content->setScale(static_cast<float>(zoom));
		m_content->setPosition(CCPoint(static_cast<float>(viewport.w * 0.5 - camera.center.x * zoom), static_cast<float>(viewport.h * 0.5 - camera.center.y * zoom)));
	}

	void setBackground(ltl::view::Rgb color) override { m_background->setColor(tint(color)); }

	std::size_t spritesOwned() const {
		std::size_t n = m_cells.sprites.size() + m_highlights.sprites.size();
		for (auto const& [key, batch] : m_batches) n += batch->total;
		return n;
	}
	std::size_t spritesInUse() const { return m_inUse; }
	std::size_t updateFailures() const { return m_updateFailures; }

private:
	struct Slot {
		SpriteRef ref;
		Batch* batch = nullptr;
	};

	bool valid(ltl::view::NodeId id) const { return id != ltl::view::kNoNode && id < m_slots.size() && m_slots[id].ref.sprite != nullptr; }

	Batch* batchFor(CCTexture2D* texture, int z) {
		BatchKey const key{texture, z};
		auto it = m_batches.find(key);
		if (it != m_batches.end()) return it->second.get();
		CCSpriteBatchNode* node = CCSpriteBatchNode::createWithTexture(texture, 256);
		if (!node) return nullptr;
		m_content->addChild(node, z);
		auto batch = std::make_unique<Batch>();
		batch->node = node;
		Batch* raw = batch.get();
		m_batches.emplace(key, std::move(batch));
		return raw;
	}

	SpriteRef newSprite(Batch& batch, CCSpriteFrame* frame) {
		SpriteRef r;
		CCSprite* sp = CCSprite::createWithSpriteFrame(frame);
		if (!sp) return r;
		batch.node->addChild(sp);
		++batch.total;
		r.sprite = sp;
		r.frame = frame;
		return r;
	}

	// An idle sprite of the batch, or a new one. It is visible, in whatever state it was left.
	SpriteRef take(Batch& batch, CCSpriteFrame* frame) {
		if (!batch.idle.empty()) {
			SpriteRef r = batch.idle.back();
			batch.idle.pop_back();
			r.sprite->setVisible(true);
			return r;
		}
		return newSprite(batch, frame);
	}

	void hide(Slot& s) {
		if (!s.ref.sprite) return;
		s.ref.sprite->setVisible(false);
		if (s.batch) s.batch->idle.push_back(s.ref);
	}

	// Gives the slot the sprite that shows `v`: its frame (or the box when v is a Box), in the batch of its texture and z layer.
	bool bind(Slot& s, ltl::view::ObjectVisual const& v) {
		bool const box = v.lod != ltl::view::Lod::Full;
		FrameInfo const& fi = box ? m_book.box() : m_book.get(v.key);
		if (!fi.frame) return false;
		Batch* batch = batchFor(fi.texture, clampZ(v.zLayer));
		if (!batch) return false;
		if (s.batch != batch) {
			SpriteRef r = take(*batch, fi.frame);
			if (!r.sprite) return false;
			hide(s);  // the old sprite goes back to its own batch
			s.ref = r;
			s.batch = batch;
		}
		CCSprite* sp = s.ref.sprite;
		if (s.ref.frame != fi.frame) {
			sp->setDisplayFrame(fi.frame);
			s.ref.frame = fi.frame;
		}
		sp->setPosition(CCPoint(v.x, v.y));
		sp->setRotation(v.rotation);
		if (box) {
			sp->setScaleX(v.width * v.scaleX / fi.w);
			sp->setScaleY(v.height * v.scaleY / fi.h);
			sp->setFlipX(false);
			sp->setFlipY(false);
		} else {
			sp->setScaleX(v.scaleX);
			sp->setScaleY(v.scaleY);
			sp->setFlipX(v.flipX);
			sp->setFlipY(v.flipY);
		}
		sp->setColor(tint(v.color));
		return true;
	}

	// Makes sure `o` has `count` sprites (as many as can be made); returns how many it has.
	std::size_t prepare(Overlay& o, int z, std::size_t count) {
		FrameInfo const& box = m_book.box();
		if (!o.batch) {
			o.batch = batchFor(box.texture, z);
			if (!o.batch) return 0;
		}
		while (o.sprites.size() < count) {
			SpriteRef r = newSprite(*o.batch, box.frame);
			if (!r.sprite) break;
			o.sprites.push_back(r);
		}
		return std::min(count, o.sprites.size());
	}

	CCNode* m_content;
	CCLayerColor* m_background;
	FrameBook& m_book;
	std::vector<Slot> m_slots;  // index = NodeId; slot 0 is "no node"
	std::vector<ltl::view::NodeId> m_freeSlots;
	std::unordered_map<BatchKey, std::unique_ptr<Batch>, BatchKeyHash> m_batches;
	Overlay m_cells, m_highlights;
	std::size_t m_inUse = 0;
	std::size_t m_updateFailures = 0;
};

// ------------------------------------------------------------------------------------------------ the layer

ReplayLayer::ReplayLayer() = default;
ReplayLayer::~ReplayLayer() = default;

ReplayLayer* ReplayLayer::create(std::unique_ptr<ltl::replay::ReplayEngine> engine, CCSize viewport, ltl::view::ViewConfig const& config) {
	if (!engine) return nullptr;
	auto* ret = new (std::nothrow) ReplayLayer();
	if (ret && ret->setup(std::move(engine), viewport, config)) {
		ret->autorelease();
		return ret;
	}
	delete ret;
	return nullptr;
}

bool ReplayLayer::setup(std::unique_ptr<ltl::replay::ReplayEngine> engine, CCSize viewport, ltl::view::ViewConfig const& config) {
	if (!CCLayer::init()) return false;
	m_engine = std::move(engine);
	m_book = std::make_unique<FrameBook>();
	if (!m_book->initBox()) {
		log::error("[LTL] replay layer: none of the game's block sprite frames could be found; nothing can be drawn");
		return false;
	}
	this->ignoreAnchorPointForPosition(true);  // the position is the lower-left corner of the picture
	this->setContentSize(viewport);

	m_background = CCLayerColor::create(ccColor4B{0, 0, 0, 255}, viewport.width, viewport.height);
	m_content = CCNode::create();
	if (!m_background || !m_content) return false;
	this->addChild(m_background, 0);
	this->addChild(m_content, 1);

	m_port = std::make_unique<ReplayPort>(m_content, m_background, *m_book);
	m_view = std::make_unique<ltl::view::ReplayView>(*m_engine, *m_port, *m_book, config, [] { return nowMs(); });
	this->scheduleUpdate();
	return true;
}

void ReplayLayer::setViewportSize(CCSize size) {
	this->setContentSize(size);
}

void ReplayLayer::setActive(bool on) {
	if (on == m_active) return;
	m_active = on;
	if (m_failed) return;  // a failed layer stays hidden and unscheduled
	this->setVisible(on);
	if (on) this->scheduleUpdate();
	else this->unscheduleUpdate();
}

std::size_t ReplayLayer::spritesOwned() const { return m_port ? m_port->spritesOwned() : 0; }
std::size_t ReplayLayer::spritesInUse() const { return m_port ? m_port->spritesInUse() : 0; }

void ReplayLayer::fail(char const* where, char const* what) {
	m_failed = true;
	this->setVisible(false);
	this->unscheduleUpdate();
	log::error("[LTL] replay layer stopped: exception in {}: {}", where, what);
}

void ReplayLayer::update(float dt) {
	if (m_failed || !m_active) return;
	try {
		CCSize const& size = this->getContentSize();
		auto const t0 = Clock::now();
		double const now = nowMs();
		if (m_hooks) m_hooks->beforeFrame(now);
		m_last = m_view->frame({static_cast<double>(dt) * 1000.0, now, ltl::view::Size{size.width, size.height}});
		if (m_hooks) m_hooks->afterFrame(m_last);
		m_lastFrameMs = msSince(t0);
		if (m_last.engineFailed && !m_reportedEngineFailure) {
			m_reportedEngineFailure = true;
			log::error("[LTL] replay stopped: {}", m_last.error);
		}
	} catch (std::exception const& e) {
		this->fail("ReplayLayer::update", e.what());
	} catch (...) {
		this->fail("ReplayLayer::update", "unknown exception");
	}
}

void ReplayLayer::visit() {
	if (m_failed || !this->isVisible()) return;
	try {
		ScissorScope scope(*this, m_scissorScaleX, m_scissorScaleY);
		auto const t0 = Clock::now();
		CCLayer::visit();
		if (m_profileVisit) {
			glFinish();  // the GPU's share of this layer's frame
			m_lastVisitMs = msSince(t0);
		}
	} catch (std::exception const& e) {
		this->fail("ReplayLayer::visit", e.what());
	} catch (...) {
		this->fail("ReplayLayer::visit", "unknown exception");
	}
}

} // namespace ltl::gd

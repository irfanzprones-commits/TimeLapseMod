// The replay layer (see replay_layer.hpp).
//   * objects are drawn from prototypes the game builds (gd/object_book.cpp): a list of textured rectangles per object type. The pure
//     QuadStore (core/view/quads.cpp) turns the prototype of every drawn object into coloured quads in the game's draw order; the
//     QuadNode below uploads them to one vertex buffer and draws them with one call per run of the same texture and blend mode.
//   * the level's coordinates live in one content node: scale = the camera's zoom, position = where the camera looks.
//   * behind the objects: the level's background art (a sprite), the ground and the grid (quads in the same node).
//   * the layer clips itself with the GL scissor box in visit().
#include "gd/replay_layer.hpp"

#include <cstdio>

#include "core/view/quads.hpp"
#include "gd/ground_probe.hpp"
#include "gd/object_book.hpp"

#include <Geode/Geode.hpp>

#include "gd/steady_clock.hpp"

#include <algorithm>
#include <array>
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


// ------------------------------------------------------------------------------------------------ the quad node

namespace {

// A run of plain quads of one texture, drawn before or after the objects.
struct Strip {
	std::uint16_t texture = 0;
	bool premultiplied = true;
	bool additive = false;
	std::vector<ltl::view::RenderQuad> quads;
};

class SharedIndices {
public:
	~SharedIndices() {
		if (m_ibo) glDeleteBuffers(1, &m_ibo);
	}
	GLuint get(std::size_t quads) {
		if (!m_ibo) glGenBuffers(1, &m_ibo);
		if (quads > m_capacity) {
			std::size_t const capacity = std::max(quads, m_capacity + m_capacity / 2 + 1024);
			std::vector<std::uint32_t> indices(capacity * 6);
			for (std::size_t i = 0; i < capacity; ++i) {
				auto const v = static_cast<std::uint32_t>(i * 4);
				indices[i * 6 + 0] = v + 0;
				indices[i * 6 + 1] = v + 1;
				indices[i * 6 + 2] = v + 2;
				indices[i * 6 + 3] = v + 2;
				indices[i * 6 + 4] = v + 1;
				indices[i * 6 + 5] = v + 3;
			}
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(std::uint32_t)), indices.data(), GL_STATIC_DRAW);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
			m_capacity = capacity;
		}
		return m_ibo;
	}

private:
	GLuint m_ibo = 0;
	std::size_t m_capacity = 0;
};

} // namespace

// Draws a QuadStore (the objects) between two lists of plain strips (what is behind them and what is over them).
class QuadNode final : public CCNode {
public:
	static QuadNode* create(ObjectBook& book) {
		auto* ret = new (std::nothrow) QuadNode(book);
		if (ret && ret->init()) {
			ret->setShaderProgram(CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTextureColor));
			ret->autorelease();
			return ret;
		}
		delete ret;
		return nullptr;
	}
	~QuadNode() override {
		if (m_vbo) glDeleteBuffers(1, &m_vbo);
	}

	ltl::view::QuadStore& store() {
		m_dirty = true;
		return m_store;
	}
	std::vector<Strip>& under() {
		m_dirty = true;
		return m_under;
	}
	std::vector<Strip>& over() {
		m_dirty = true;
		return m_over;
	}
	std::size_t quadCount() const { return m_all.size(); }

	void draw() override {
		if (!m_pShaderProgram) return;
		assemble();
		if (m_all.empty()) return;

		ccGLEnable(m_eGLServerState);
		m_pShaderProgram->use();
		m_pShaderProgram->setUniformsForBuiltins();
		ccGLEnableVertexAttribs(kCCVertexAttribFlag_PosColorTex);

		glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_indices.get(m_all.size()));
		using V = ltl::view::QuadVertex;
		glVertexAttribPointer(kCCVertexAttrib_Position, 3, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void*>(offsetof(V, x)));
		glVertexAttribPointer(kCCVertexAttrib_Color, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(V), reinterpret_cast<void*>(offsetof(V, r)));
		glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void*>(offsetof(V, u)));
		for (ltl::view::DrawRun const& run : m_runs) {
			CCTexture2D* texture = m_book.texture(run.texture);
			if (!texture || run.count == 0) continue;
			ccGLBindTexture2D(texture->getName());
			if (run.additive) ccGLBlendFunc(GL_SRC_ALPHA, GL_ONE);
			else if (run.premultiplied) ccGLBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			else ccGLBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(run.count * 6), GL_UNSIGNED_INT,
			               reinterpret_cast<void*>(static_cast<std::uintptr_t>(run.first * 6 * sizeof(std::uint32_t))));
		}
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
		ccGLBlendFunc(CC_BLEND_SRC, CC_BLEND_DST);
	}

private:
	explicit QuadNode(ObjectBook& book) : m_book(book) {}

	// Puts strips, objects and strips into one buffer, in drawing order, when anything changed.
	void assemble() {
		m_store.rebuild();
		if (!m_dirty) return;
		m_dirty = false;
		m_all.clear();
		m_runs.clear();
		auto addStrip = [&](Strip const& s) {
			if (s.quads.empty()) return;
			m_runs.push_back(ltl::view::DrawRun{s.texture, s.additive, s.premultiplied, m_all.size(), s.quads.size()});
			m_all.insert(m_all.end(), s.quads.begin(), s.quads.end());
		};
		for (Strip const& s : m_under) addStrip(s);
		std::size_t const first = m_all.size();
		m_all.insert(m_all.end(), m_store.quads().begin(), m_store.quads().end());
		for (ltl::view::DrawRun run : m_store.runs()) {
			run.first += first;
			m_runs.push_back(run);
		}
		for (Strip const& s : m_over) addStrip(s);

		if (m_all.empty()) return;
		if (!m_vbo) glGenBuffers(1, &m_vbo);
		glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
		if (m_all.size() > m_capacity) m_capacity = m_all.size() + m_all.size() / 2 + 256;
		glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_capacity * sizeof(ltl::view::RenderQuad)), nullptr, GL_STREAM_DRAW);
		glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(m_all.size() * sizeof(ltl::view::RenderQuad)), m_all.data());
		glBindBuffer(GL_ARRAY_BUFFER, 0);
	}

	ObjectBook& m_book;
	ltl::view::QuadStore m_store;
	std::vector<Strip> m_under, m_over;
	std::vector<ltl::view::RenderQuad> m_all;
	std::vector<ltl::view::DrawRun> m_runs;
	SharedIndices m_indices;
	GLuint m_vbo = 0;
	std::size_t m_capacity = 0;
	bool m_dirty = true;
};

// ------------------------------------------------------------------------------------------------ the port

class ReplayPort final : public ltl::view::IScenePort {
public:
	ReplayPort(CCNode& host, CCNode& content, CCLayerColor& background, QuadNode& quads, ObjectBook& book)
		: m_host(host), m_content(content), m_background(background), m_quads(quads), m_book(book) {
		m_slots.push_back(false);
		m_quads.under().resize(kStrips);
		m_quads.over().resize(1);
		for (Strip& s : m_quads.under()) s.texture = book.whiteTexture();
		m_quads.over()[0].texture = book.whiteTexture();
	}

	ltl::view::NodeId createObject(ltl::view::ObjectVisual const& v) override {
		if (!draw(0, v)) return ltl::view::kNoNode;
		ltl::view::NodeId id;
		if (!m_free.empty()) {
			id = m_free.back();
			m_free.pop_back();
		} else {
			id = static_cast<ltl::view::NodeId>(m_slots.size());
			m_slots.push_back(false);
		}
		m_slots[id] = true;
		draw(id, v);
		++m_inUse;
		return id;
	}

	void updateObject(ltl::view::NodeId id, ltl::view::ObjectVisual const& v) override {
		if (!valid(id)) return;
		if (!draw(id, v)) ++m_updateFailures;
	}

	void destroyObject(ltl::view::NodeId id) override {
		if (!valid(id)) return;
		m_quads.store().erase(id);
		m_slots[id] = false;
		m_free.push_back(id);
		--m_inUse;
	}

	void setCells(ltl::view::CellQuad const* quads, std::size_t count) override {
		Strip& strip = m_quads.under()[kCells];
		strip.quads.clear();
		strip.quads.reserve(count);
		for (std::size_t i = 0; i < count; ++i) strip.quads.push_back(ltl::view::solidQuad(quads[i].x, quads[i].y, quads[i].size, quads[i].size, 0.f, quads[i].color, quads[i].alpha));
	}

	void setHighlights(ltl::view::HighlightQuad const* quads, std::size_t count) override {
		Strip& strip = m_quads.over()[0];
		strip.quads.clear();
		strip.quads.reserve(count);
		for (std::size_t i = 0; i < count; ++i) strip.quads.push_back(ltl::view::solidQuad(quads[i].x, quads[i].y, quads[i].w, quads[i].h, quads[i].rotation, quads[i].color, quads[i].alpha));
	}

	void setView(ltl::view::Camera const& camera, ltl::view::Size viewport) override {
		m_camera = camera;
		m_viewport = viewport;
		m_viewKnown = true;
		m_background.setContentSize(CCSize(static_cast<float>(viewport.w), static_cast<float>(viewport.h)));
		double const zoom = camera.zoom;
		m_content.setScale(static_cast<float>(zoom));
		m_content.setPosition(CCPoint(static_cast<float>(viewport.w * 0.5 - camera.center.x * zoom), static_cast<float>(viewport.h * 0.5 - camera.center.y * zoom)));
		rebuildBackdrop();
	}

	void setBackground(ltl::view::Rgb color) override {
		m_background.setColor(ccColor3B{color.r, color.g, color.b});
		m_style.background = color;
		applyArt();
	}

	void setLevelStyle(ltl::view::LevelStyle const& style) override {
		m_style = style;
		m_styleKnown = true;
		applyArt();
		rebuildBackdrop();
	}

	void setOptions(ReplayLayer::Options const& options) {
		m_options = options;
		applyArt();
		rebuildBackdrop();
	}

	std::size_t quads() const { return m_quads.quadCount(); }
	std::size_t inUse() const { return m_inUse; }

private:
	static constexpr std::size_t kGround = 0, kLine = 1, kGrid = 2, kCells = 3, kStrips = 4;

	bool valid(ltl::view::NodeId id) const { return id != ltl::view::kNoNode && id < m_slots.size() && m_slots[id]; }

	// Makes the quads of `v` under the handle `id` (id 0: only checks that the object can be drawn).
	bool draw(ltl::view::NodeId id, ltl::view::ObjectVisual const& v) {
		ltl::view::ObjectProto box;
		ltl::view::ObjectProto const* proto = nullptr;
		if (v.lod != ltl::view::Lod::Full) {  // only when the view is configured to use boxes
			ltl::view::ProtoPart part;
			float const hw = v.width * 0.5f, hh = v.height * 0.5f;
			part.pos = {{{-hw, hh}, {-hw, -hh}, {hw, hh}, {hw, -hh}}};
			part.uv = {{{0.f, 0.f}, {0.f, 1.f}, {1.f, 0.f}, {1.f, 1.f}}};
			part.texture = m_book.whiteTexture();
			box.parts.push_back(part);
			proto = &box;
		} else {
			proto = m_book.proto(v.key, v.look.text.get(), m_style.art.font);
		}
		if (!proto) return false;
		if (id != 0) m_quads.store().set(id, v, *proto);
		return true;
	}

	void applyArt() {
		bool const wanted = m_options.background && m_styleKnown;
		if (!wanted) {
			if (m_art) m_art->setVisible(false);
			return;
		}
		if (m_artId != m_style.art.background || !m_art) {
			if (m_art) {
				m_art->removeFromParent();
				m_art = nullptr;
			}
			m_artId = m_style.art.background;
			char name[48];
			std::snprintf(name, sizeof name, "game_bg_%02d_001.png", m_artId);
			m_art = CCSprite::create(name);
			if (m_art) {
				m_art->setAnchorPoint(CCPoint(0.f, 0.f));
				m_host.addChild(m_art, 1);
			}
		}
		if (!m_art) return;
		m_art->setVisible(true);
		m_art->setColor(ccColor3B{m_style.background.r, m_style.background.g, m_style.background.b});
		CCSize const art = m_art->getContentSize();
		if (art.width > 0.f && art.height > 0.f && m_viewKnown) {
			float const scale = std::max(static_cast<float>(m_viewport.w) / art.width, static_cast<float>(m_viewport.h) / art.height);
			m_art->setScale(scale);
		}
	}

	// The ground and the grid for what the camera sees: made again whenever the camera, the viewport or the style changes.
	void rebuildBackdrop() {
		if (!m_viewKnown) return;
		auto& strips = m_quads.under();
		strips[kGround].quads.clear();
		strips[kLine].quads.clear();
		strips[kGrid].quads.clear();
		if (m_art && m_options.background) {
			CCSize const art = m_art->getContentSize();
			if (art.width > 0.f && art.height > 0.f) m_art->setScale(std::max(static_cast<float>(m_viewport.w) / art.width, static_cast<float>(m_viewport.h) / art.height));
		}
		if (!m_options.grid || !m_styleKnown) return;
		ltl::view::Rect const seen = ltl::view::visibleRect(m_camera, m_viewport);
		if (m_groundId != m_style.art.ground) {
			m_groundId = m_style.art.ground;
			char name[48];
			std::snprintf(name, sizeof name, "groundSquare_%02d_001.png", m_groundId);
			CCTexture2D* t = CCTextureCache::sharedTextureCache()->addImage(name, false);
			m_groundTexture = t ? m_book.adopt(t) : m_book.whiteTexture();
			CCSize const size = t ? t->getContentSize() : CCSize(128.f, 128.f);  // in points: the level's units
			m_groundTileW = size.width;
			m_groundTileH = size.height;
			m_groundPremultiplied = t ? t->hasPremultipliedAlpha() : true;
		}
		if (m_lineId != m_style.art.line) loadFloorLine(m_style.art.line);
		// How big the real editor draws its ground tiles: asked until the editor has told (it is not always set up yet when the viewer is).
		// Until then tiles are as large as their picture.
		if (!m_editorGround.valid) {
			m_editorGround = ltl::gd::measureEditorGround();
			if (m_editorGround.valid)
				log::info("[LTL] the editor's ground tiles: {:.3f} x {:.3f} times their picture", m_editorGround.scaleX, m_editorGround.scaleY);
		}
		// The floor line is level height 0 in the heights a recording keeps. (Reading it off the editor's object layer gave 90, which is
		// the same line in the EDITOR's heights: that drew the ground three blocks too high.)
		double const floorY = ltl::view::kGroundY;
		float const scaleX = m_editorGround.valid ? m_editorGround.scaleX : 1.f, scaleY = m_editorGround.valid ? m_editorGround.scaleY : 1.f;
		// the ground: ONE row of the texture hanging from the floor line, as in the game (not a pile of rows)
		float const tileW = (m_groundTileW > 8.f ? m_groundTileW : 128.f) * scaleX;
		float const tileH = (m_groundTileH > 8.f ? m_groundTileH : 128.f) * scaleY;
		strips[kGround].texture = m_groundTexture;
		strips[kGround].premultiplied = m_groundPremultiplied;
		ltl::view::appendGround(seen, floorY, tileW, tileH, m_style.ground, strips[kGround].quads);
		if (seen.y0 < floorY && seen.y1 > floorY) {
			float const zoom = static_cast<float>(m_camera.zoom > 0.0 ? m_camera.zoom : 1.0);
			float const x0 = static_cast<float>(seen.x0), x1 = static_cast<float>(seen.x1), y = static_cast<float>(floorY);
			if (m_lineReady) {
				// the game's own floor line: its picture, centred on the floor, as thick as the picture is (never thinner than a pixel and a half)
				strips[kLine].texture = m_lineTexture;
				strips[kLine].premultiplied = m_linePremultiplied;
				strips[kLine].additive = m_style.lineBlend;
				float const height = std::max(m_lineHeight, 1.5f / zoom);
				strips[kLine].quads.push_back(ltl::view::bandQuad(x0, x1, y, height, m_style.line, 1.f, m_linePremultiplied, m_lineUv));
			} else {
				strips[kLine].texture = m_book.whiteTexture();
				strips[kLine].premultiplied = true;
				strips[kLine].additive = false;
				strips[kLine].quads.push_back(ltl::view::solidQuad(static_cast<float>(seen.center().x), y, static_cast<float>(seen.width()), 2.f / zoom, 0.f, m_style.line, 1.f));
			}
		}
		ltl::view::Rect above = seen;
		above.y0 = std::max(above.y0, floorY);
		if (above.y1 > above.y0) ltl::view::appendGrid(above, m_camera.zoom, strips[kGrid].quads);
	}

	// The picture of the floor line (frame floorLine_NN_001.png): its texture, its corners and its height in the level's units.
	void loadFloorLine(int id) {
		m_lineId = id;
		m_lineReady = false;
		char name[48];
		std::snprintf(name, sizeof name, "floorLine_%02d_001.png", id);
		auto* frames = CCSpriteFrameCache::sharedSpriteFrameCache();
		CCSpriteFrame* frame = frames ? frames->spriteFrameByName(name) : nullptr;
		CCSprite* sprite = frame ? CCSprite::createWithSpriteFrame(frame) : nullptr;
		CCTexture2D* texture = sprite ? sprite->getTexture() : nullptr;
		if (!texture) return;
		ccV3F_C4B_T2F_Quad const q = sprite->getQuad();
		ccV3F_C4B_T2F const* corner[4] = {&q.tl, &q.bl, &q.tr, &q.br};
		for (int i = 0; i < 4; ++i) m_lineUv[static_cast<std::size_t>(i)] = {corner[i]->texCoords.u, corner[i]->texCoords.v};
		m_lineHeight = sprite->getContentSize().height;
		if (!(m_lineHeight > 0.5f)) m_lineHeight = 4.f;
		m_lineTexture = m_book.adopt(texture);
		m_linePremultiplied = texture->hasPremultipliedAlpha();
		m_lineReady = true;
	}

	CCNode& m_host;  // the layer: the background art is its child
	CCNode& m_content;
	CCLayerColor& m_background;
	QuadNode& m_quads;
	ObjectBook& m_book;
	std::vector<bool> m_slots;  // index = NodeId; slot 0 is "no node"
	std::vector<ltl::view::NodeId> m_free;
	std::size_t m_inUse = 0;
	std::size_t m_updateFailures = 0;

	ltl::view::Camera m_camera;
	ltl::view::Size m_viewport;
	bool m_viewKnown = false;
	ltl::view::LevelStyle m_style;
	bool m_styleKnown = false;
	ReplayLayer::Options m_options;
	CCSprite* m_art = nullptr;  // a child of the layer
	int m_artId = 0, m_groundId = 0, m_lineId = 0;
	std::uint16_t m_groundTexture = 0;
	float m_groundTileW = 128.f, m_groundTileH = 128.f;  // one tile of the ground texture, in the level's units
	bool m_groundPremultiplied = true;
	std::uint16_t m_lineTexture = 0;
	std::array<ltl::view::Point2, 4> m_lineUv{};
	float m_lineHeight = 4.f;
	bool m_linePremultiplied = true, m_lineReady = false;
	ltl::gd::EditorGround m_editorGround;  // the real editor's ground, once measured (valid)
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
	m_book = std::make_unique<ObjectBook>();
	if (!m_book->init()) {
		log::error("[LTL] replay layer: the game's object sprites could not be read; nothing can be drawn");
		return false;
	}
	this->ignoreAnchorPointForPosition(true);  // the position is the lower-left corner of the picture
	this->setContentSize(viewport);

	m_background = CCLayerColor::create(ccColor4B{0, 0, 0, 255}, viewport.width, viewport.height);
	m_content = CCNode::create();
	m_quads = QuadNode::create(*m_book);
	if (!m_background || !m_content || !m_quads) return false;
	this->addChild(m_background, 0);
	this->addChild(m_content, 2);  // (the background art, when there is one, is z 1)
	m_content->addChild(m_quads, 0);

	m_port = std::make_unique<ReplayPort>(*this, *m_content, *m_background, *m_quads, *m_book);
	m_view = std::make_unique<ltl::view::ReplayView>(*m_engine, *m_port, *m_book, config, [] { return nowMs(); });
	this->scheduleUpdate();
	return true;
}

void ReplayLayer::setOptions(Options const& options) {
	m_options = options;
	if (m_port) m_port->setOptions(options);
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

std::size_t ReplayLayer::spritesOwned() const { return m_port ? m_port->quads() : 0; }
std::size_t ReplayLayer::spritesInUse() const { return m_port ? m_port->inUse() : 0; }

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

bool ReplayLayer::stepExact(double dtMs, double nowMsValue) {
	if (m_failed) return false;
	try {
		CCSize const& size = this->getContentSize();
		ltl::view::Size const viewport{size.width, size.height};
		m_last = m_view->frame({dtMs, nowMsValue, viewport});
		// the scene works in slices: more frames with no time passing until it has nothing left to do
		for (int i = 0; i < 256 && m_last.backlog > 0; ++i) m_last = m_view->frame({0.0, nowMsValue, viewport});
		if (m_last.engineFailed && !m_reportedEngineFailure) {
			m_reportedEngineFailure = true;
			log::error("[LTL] export: the recording could not be read any further: {}", m_last.error);
		}
		return m_last.backlog == 0;
	} catch (std::exception const& e) {
		this->fail("ReplayLayer::stepExact", e.what());
	} catch (...) {
		this->fail("ReplayLayer::stepExact", "unknown exception");
	}
	return false;
}

void ReplayLayer::drawUnclipped() {
	if (m_failed) return;
	m_unclipped = true;
	this->visit();
	m_unclipped = false;
}

void ReplayLayer::visit() {
	if (m_failed || !this->isVisible()) return;
	try {
		auto const t0 = Clock::now();
		if (m_unclipped) {
			CCLayer::visit();
			return;
		}
		ScissorScope scope(*this, m_scissorScaleX, m_scissorScaleY);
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

// Phase 6: draws the viewer's chrome (see chrome_node.hpp).
//
// Shapes: CCDrawNode::drawPolygon for fills (no border: an outline is drawn as segments, so it is centred on the edge whatever
// the game's border alignment means), drawSegment for lines and outlines, drawDot for dots. Texts: CCLabelBMFont, scaled so a
// line is `size` points high and, if it is wider than its box, scaled down to fit.
//
// The draw nodes get an explicit blend function (straight alpha). What CCDrawNode starts with is not something this code depends on.
// Nothing here can throw into the game on its own account: a node that cannot be created is skipped, geometry with a NaN or a
// degenerate edge is not handed to CCDrawNode (its extrusion divides by the edge length).
#include "gd/chrome_node.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cmath>
#include <new>

using namespace geode::prelude;

namespace ltl::gd {

namespace {

using ltl::ui::DrawList;
using ltl::ui::DrawOp;
using ltl::ui::Rgba;
using ltl::ui::TextAlign;

// The font of every text of the viewer. chatFont.fnt is the game's small readable font (comments); bigFont is too heavy at 6 pt.
constexpr char const* kFont = "chatFont.fnt";

constexpr double kMinEdge = 1e-3;  // shorter edges are degenerate for CCDrawNode (it normalises them)

ccColor4F toF(Rgba c) { return ccColor4F{c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f}; }
ccColor4F const kNoColour{0.f, 0.f, 0.f, 0.f};

bool finite(double v) { return std::isfinite(v); }
bool finite(ltl::view::Vec2 v) { return finite(v.x) && finite(v.y); }

// The polygon of a Rect or Poly op in `v`; false when there is nothing to draw (too few vertices, a NaN, an edge too short).
bool polygonOf(DrawOp const& op, CCPoint (&v)[8], unsigned& n) {
	if (op.kind == DrawOp::Kind::Rect) {
		auto const& b = op.box;
		if (!finite(b.x0) || !finite(b.y0) || !finite(b.x1) || !finite(b.y1)) return false;
		if (!(b.width() > kMinEdge && b.height() > kMinEdge)) return false;
		v[0] = ccp(static_cast<float>(b.x0), static_cast<float>(b.y0));
		v[1] = ccp(static_cast<float>(b.x1), static_cast<float>(b.y0));
		v[2] = ccp(static_cast<float>(b.x1), static_cast<float>(b.y1));
		v[3] = ccp(static_cast<float>(b.x0), static_cast<float>(b.y1));
		n = 4;
		return true;
	}
	n = op.n;
	if (n < 3 || n > 8) return false;
	for (unsigned i = 0; i < n; ++i) {
		if (!finite(op.p[i])) return false;
		v[i] = ccp(static_cast<float>(op.p[i].x), static_cast<float>(op.p[i].y));
	}
	for (unsigned i = 0; i < n; ++i) {
		double const dx = static_cast<double>(v[(i + 1) % n].x) - v[i].x, dy = static_cast<double>(v[(i + 1) % n].y) - v[i].y;
		if (!(std::hypot(dx, dy) > kMinEdge)) return false;
	}
	return true;
}

// Does the op draw anything at all? (Decided before a shape run is started, so an invisible op never opens a node.)
bool drawsAnything(DrawOp const& op) {
	switch (op.kind) {
	case DrawOp::Kind::Rect:
	case DrawOp::Kind::Poly: {
		CCPoint v[8];
		unsigned n = 0;
		if (op.fill.a == 0 && !(op.stroke.a != 0 && op.width > 0.0)) return false;
		return polygonOf(op, v, n);
	}
	case DrawOp::Kind::Line:
		return op.fill.a != 0 && op.width > 0.0 && finite(op.width) && finite(op.p[0]) && finite(op.p[1]);
	case DrawOp::Kind::Dot:
		return op.fill.a != 0 && op.radius > 0.0 && finite(op.radius) && finite(op.p[0]);
	case DrawOp::Kind::Text:
		return false;
	}
	return false;
}

bool drawsText(DrawOp const& op) {
	auto const& b = op.box;
	return !op.text.empty() && op.fill.a != 0 && op.size > 0.0 && finite(op.size) && finite(b.x0) && finite(b.y0) && finite(b.x1) && finite(b.y1) &&
		b.width() > 0.0 && b.height() > 0.0;
}

void outline(CCDrawNode& d, CCPoint const (&v)[8], unsigned n, double width, Rgba colour) {
	float const r = static_cast<float>(width * 0.5);
	ccColor4F const c = toF(colour);
	for (unsigned i = 0; i < n; ++i) d.drawSegment(v[i], v[(i + 1) % n], r, c);
}

void drawShape(CCDrawNode& d, DrawOp const& op) {
	switch (op.kind) {
	case DrawOp::Kind::Rect:
	case DrawOp::Kind::Poly: {
		CCPoint v[8];
		unsigned n = 0;
		if (!polygonOf(op, v, n)) return;
		if (op.fill.a != 0) d.drawPolygon(v, n, toF(op.fill), 0.f, kNoColour);
		if (op.stroke.a != 0 && op.width > 0.0 && finite(op.width)) outline(d, v, n, op.width, op.stroke);
		return;
	}
	case DrawOp::Kind::Line: {
		CCPoint const a = ccp(static_cast<float>(op.p[0].x), static_cast<float>(op.p[0].y));
		CCPoint const b = ccp(static_cast<float>(op.p[1].x), static_cast<float>(op.p[1].y));
		float const r = static_cast<float>(op.width * 0.5);
		if (std::hypot(static_cast<double>(b.x) - a.x, static_cast<double>(b.y) - a.y) < kMinEdge) d.drawDot(a, r, toF(op.fill));
		else d.drawSegment(a, b, r, toF(op.fill));
		return;
	}
	case DrawOp::Kind::Dot:
		d.drawDot(ccp(static_cast<float>(op.p[0].x), static_cast<float>(op.p[0].y)), static_cast<float>(op.radius), toF(op.fill));
		return;
	case DrawOp::Kind::Text:
		return;
	}
}

// Puts the label where the op says: `size` points per line, aligned in the box, scaled down when it is too wide.
void placeText(CCLabelBMFont& label, std::string& shown, DrawOp const& op) {
	if (shown != op.text) {
		label.setString(op.text.c_str());
		shown = op.text;
	}
	CCSize const natural = label.getContentSize();  // at scale 1; the height is the font's line height
	float scale = natural.height > 0.f ? static_cast<float>(op.size) / natural.height : 1.f;
	float const boxW = static_cast<float>(op.box.width());
	float const w = natural.width * scale;
	if (w > boxW && w > 0.f) scale *= boxW / w;
	float ax = 0.f, x = static_cast<float>(op.box.x0);
	if (op.align == TextAlign::Center) {
		ax = 0.5f;
		x = static_cast<float>(op.box.center().x);
	} else if (op.align == TextAlign::Right) {
		ax = 1.f;
		x = static_cast<float>(op.box.x1);
	}
	label.setAnchorPoint(ccp(ax, 0.5f));
	label.setScale(scale);
	label.setPosition(ccp(x, static_cast<float>(op.box.center().y)));
	label.setColor(ccColor3B{op.fill.r, op.fill.g, op.fill.b});
	label.setOpacity(op.fill.a);
}

} // namespace

ChromeNode* ChromeNode::create() {
	auto ret = new (std::nothrow) ChromeNode();
	if (ret && ret->init()) {
		ret->autorelease();
		return ret;
	}
	delete ret;
	return nullptr;
}

bool ChromeNode::init() {
	if (!CCNode::init()) return false;
	m_statics.parent = CCNode::create();
	m_dynamics.parent = CCNode::create();
	if (!m_statics.parent || !m_dynamics.parent) return false;
	this->addChild(m_statics.parent, 0);
	this->addChild(m_dynamics.parent, 1);
	return true;
}

bool ChromeNode::apply(ltl::ui::Chrome const& chrome) {
	bool changed = false;
	if (chrome.staticRevision() != m_statics.revision) {
		m_statics.draw(chrome.statics());
		m_statics.revision = chrome.staticRevision();
		changed = true;
	}
	if (chrome.dynamicRevision() != m_dynamics.revision) {
		m_dynamics.draw(chrome.dynamics());
		m_dynamics.revision = chrome.dynamicRevision();
		changed = true;
	}
	return changed;
}

void ChromeNode::reset() {
	m_statics.hideFrom(0);
	m_dynamics.hideFrom(0);
	m_statics.revision = ~std::uint64_t{0};
	m_dynamics.revision = ~std::uint64_t{0};
}

ChromeNode::Stack::Item* ChromeNode::Stack::slot(std::size_t index, bool text) {
	if (index < items.size()) {
		Item& old = items[index];
		if (old.text == text && old.node) {
			old.node->setVisible(true);
			return &old;
		}
		if (old.node) old.node->removeFromParentAndCleanup(true);
		old = Item{};
	} else {
		items.emplace_back();  // slots are taken in order, so index == items.size() is the only other case
	}
	Item& it = items[index];
	it.text = text;
	CCNode* node = nullptr;
	if (text) {
		node = CCLabelBMFont::create("", kFont);
	} else if (auto d = CCDrawNode::create()) {
		d->setBlendFunc(ccBlendFunc{GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
		node = d;
	}
	if (!node) return nullptr;
	parent->addChild(node, static_cast<int>(index));
	it.node = node;
	return &it;
}

void ChromeNode::Stack::hideFrom(std::size_t first) {
	for (std::size_t i = first; i < items.size(); ++i)
		if (items[i].node) items[i].node->setVisible(false);
}

void ChromeNode::Stack::draw(DrawList const& ops) {
	std::size_t used = 0;
	CCDrawNode* run = nullptr;  // the shape run being filled
	for (DrawOp const& op : ops) {
		if (op.kind == DrawOp::Kind::Text) {
			run = nullptr;
			if (!drawsText(op)) continue;
			Item* it = slot(used, true);
			if (!it) continue;
			++used;
			placeText(*static_cast<CCLabelBMFont*>(it->node), it->shown, op);
		} else {
			if (!drawsAnything(op)) continue;
			if (!run) {
				Item* it = slot(used, false);
				if (!it) continue;
				++used;
				run = static_cast<CCDrawNode*>(it->node);
				run->clear();
			}
			drawShape(*run, op);
		}
	}
	hideFrom(used);
}

} // namespace ltl::gd

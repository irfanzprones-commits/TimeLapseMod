#include "core/rec/save_string.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <version>
#include <cstdlib>
#include <cstdio>
#include <cctype>
#include <map>

namespace ltl::rec {

using namespace gdtl;

namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string_view trim(std::string_view s) {
	while (!s.empty() && (isSpace(s.back()) || s.back() == ';')) s.remove_suffix(1);
	while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
	return s;
}

template <class T>
bool parseIntegral(std::string_view v, T& out) {
	if (v.empty()) return false;
	T tmp{};
	const auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), tmp);
	if (ec != std::errc{} || p != v.data() + v.size()) return false;
	out = tmp;
	return true;
}

bool parseFloat32(std::string_view v, float& out) {
	if (v.empty()) return false;
#if defined(__cpp_lib_to_chars)
	float tmp = 0;
	const auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), tmp);
	if (ec != std::errc{} || p != v.data() + v.size()) return false;
	out = tmp;
	return true;
#else
	// The Android and Apple standard libraries have no floating-point from_chars. strtof, held to the same strictness: the
	// whole text, no leading blank or '+', no hexadecimal.
	if (v.size() > 63 || v.front() == '+' || std::isspace(static_cast<unsigned char>(v.front())) || v.find_first_of("xX") != std::string_view::npos)
		return false;
	char buf[64];
	v.copy(buf, v.size());
	buf[v.size()] = '\0';
	char* end = nullptr;
	const float tmp = std::strtof(buf, &end);
	if (end != buf + v.size()) return false;
	out = tmp;
	return true;
#endif
}

// "0", "-12", "345" but not "007", "-0", "+5", "1.0", " 5".
bool canonicalInt(std::string_view v, std::int64_t& out) {
	if (v.empty() || v.size() > 20) return false;
	std::size_t i = 0;
	if (v[0] == '-') {
		if (v.size() == 1) return false;
		i = 1;
	}
	if (v[i] == '0' && (v.size() > i + 1 || i == 1)) return false;  // leading zero, or "-0"
	for (std::size_t j = i; j < v.size(); ++j)
		if (v[j] < '0' || v[j] > '9') return false;
	return parseIntegral(v, out);
}

bool canonicalIntList(std::string_view v, std::vector<std::int64_t>& out) {
	out.clear();
	if (v.empty()) return false;
	std::size_t start = 0;
	for (;;) {
		const std::size_t dot = v.find('.', start);
		const std::string_view tok = dot == std::string_view::npos ? v.substr(start) : v.substr(start, dot - start);
		std::int64_t x = 0;
		if (!canonicalInt(tok, x)) return false;
		out.push_back(x);
		if (dot == std::string_view::npos) return true;
		start = dot + 1;
	}
}

PropValue typeProp(std::uint32_t key, std::string_view v) {
	std::int64_t i = 0;
	if (key == gd_key::kGroups) {
		std::vector<std::int64_t> list;
		if (canonicalIntList(v, list)) return list;
		return std::string(v);
	}
	if (canonicalInt(v, i)) return i;
	return std::string(v);
}

void setProp(std::vector<Prop>& props, std::uint32_t key, PropValue value) {
	for (Prop& p : props) {
		if (p.key == key) {
			p.value = std::move(value);
			return;
		}
	}
	props.push_back(Prop{key, std::move(value)});
}

std::string fmtFloat(float v) {
	char buf[48];
#if defined(__cpp_lib_to_chars)
	const auto [p, ec] = std::to_chars(buf, buf + sizeof(buf), v);
	if (ec != std::errc{}) return "0";
	return std::string(buf, p);
#else
	// (no floating-point to_chars on older Apple systems): the shortest digits that read back as the same float
	for (int digits = 1; digits <= 9; ++digits) {
		std::snprintf(buf, sizeof(buf), "%.*g", digits, static_cast<double>(v));
		if (std::strtof(buf, nullptr) == v) break;
	}
	return buf;
#endif
}

std::string fmtProp(const PropValue& v) {
	switch (v.index()) {
		case 1: return std::to_string(std::get<1>(v));
		case 2: return fmtFloat(std::get<2>(v));
		case 3: return std::get<3>(v);
		case 4: {
			std::string s;
			const auto& list = std::get<4>(v);
			for (std::size_t i = 0; i < list.size(); ++i) {
				if (i != 0) s += '.';
				s += std::to_string(list[i]);
			}
			return s;
		}
		default: return {};
	}
}

bool bitsEqual(float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }

} // namespace

bool isColumnKey(std::uint32_t key) {
	switch (key) {
		case gd_key::kObjectId: case gd_key::kX: case gd_key::kY: case gd_key::kFlipX: case gd_key::kFlipY:
		case gd_key::kRotation: case gd_key::kColorBase: case gd_key::kColorDetail: case gd_key::kZLayer:
		case gd_key::kZOrder: case gd_key::kScale: case gd_key::kScaleX: case gd_key::kScaleY:
			return true;
		default:
			return false;
	}
}

Result<ObjectRecord> parseObjectString(std::string_view text, ParseStats* stats) {
	const std::string_view s = trim(text);
	if (s.empty()) return fail(ErrorCode::InvalidArgument, "empty object string");

	ObjectRecord r;
	bool haveId = false, have32 = false, have128 = false, have129 = false;
	float v32 = 1, v128 = 1, v129 = 1;
	std::uint32_t dropped = 0;

	std::size_t pos = 0;
	const auto next = [&](std::string_view& tok) {
		if (pos > s.size()) return false;
		const std::size_t comma = s.find(',', pos);
		if (comma == std::string_view::npos) {
			tok = s.substr(pos);
			pos = s.size() + 1;
		} else {
			tok = s.substr(pos, comma - pos);
			pos = comma + 1;
		}
		return true;
	};

	for (;;) {
		std::string_view k, v;
		if (!next(k)) break;
		if (!next(v)) {
			if (!k.empty()) ++dropped;  // a dangling key (a trailing comma leaves an empty one: not an error)
			break;
		}
		std::uint32_t key = 0;
		if (!parseIntegral(k, key)) { ++dropped; continue; }

		switch (key) {
			case gd_key::kObjectId:
				if (!parseIntegral(v, r.key)) return fail(ErrorCode::Corrupt, "object id (key 1) is not a number");
				haveId = true;
				break;
			case gd_key::kX: if (!parseFloat32(v, r.x)) ++dropped; break;
			case gd_key::kY: if (!parseFloat32(v, r.y)) ++dropped; break;
			case gd_key::kRotation: if (!parseFloat32(v, r.rotation)) ++dropped; break;
			case gd_key::kFlipX:
			case gd_key::kFlipY: {
				std::int64_t on = 0;
				if (!parseIntegral(v, on)) { ++dropped; break; }
				const std::uint32_t bit = key == gd_key::kFlipX ? obj_flag::kFlipX : obj_flag::kFlipY;
				r.flags = on != 0 ? (r.flags | bit) : (r.flags & ~bit);
				break;
			}
			case gd_key::kZLayer: if (!parseIntegral(v, r.zLayer)) ++dropped; break;
			case gd_key::kZOrder: if (!parseIntegral(v, r.zOrder)) ++dropped; break;
			case gd_key::kColorBase: if (!parseIntegral(v, r.colorBase)) ++dropped; break;
			case gd_key::kColorDetail: if (!parseIntegral(v, r.colorDetail)) ++dropped; break;
			case gd_key::kScale: if (parseFloat32(v, v32)) have32 = true; else ++dropped; break;
			case gd_key::kScaleX: if (parseFloat32(v, v128)) have128 = true; else ++dropped; break;
			case gd_key::kScaleY: if (parseFloat32(v, v129)) have129 = true; else ++dropped; break;
			default:
				setProp(r.props, key, typeProp(key, v));
				break;
		}
	}

	if (!haveId) return fail(ErrorCode::Corrupt, "object string has no object id (key 1)");
	r.scaleX = have128 ? v128 : (have32 ? v32 : 1.0f);
	r.scaleY = have129 ? v129 : (have32 ? v32 : 1.0f);
	std::sort(r.props.begin(), r.props.end(), [](const Prop& a, const Prop& b) { return a.key < b.key; });
	if (stats) stats->droppedPairs += dropped;
	return r;
}

std::string formatObjectString(const ObjectRecord& r) {
	struct KV { std::uint32_t key; std::string text; };
	std::vector<KV> kv;
	kv.reserve(10 + r.props.size());
	kv.push_back({gd_key::kObjectId, std::to_string(r.key)});
	kv.push_back({gd_key::kX, fmtFloat(r.x)});
	kv.push_back({gd_key::kY, fmtFloat(r.y)});
	if (r.flags & obj_flag::kFlipX) kv.push_back({gd_key::kFlipX, "1"});
	if (r.flags & obj_flag::kFlipY) kv.push_back({gd_key::kFlipY, "1"});
	if (!bitsEqual(r.rotation, 0.0f)) kv.push_back({gd_key::kRotation, fmtFloat(r.rotation)});
	if (r.colorBase != 0) kv.push_back({gd_key::kColorBase, std::to_string(r.colorBase)});
	if (r.colorDetail != 0) kv.push_back({gd_key::kColorDetail, std::to_string(r.colorDetail)});
	if (r.zLayer != 0) kv.push_back({gd_key::kZLayer, std::to_string(r.zLayer)});
	if (r.zOrder != 0) kv.push_back({gd_key::kZOrder, std::to_string(r.zOrder)});
	if (!bitsEqual(r.scaleX, 1.0f)) kv.push_back({gd_key::kScaleX, fmtFloat(r.scaleX)});
	if (!bitsEqual(r.scaleY, 1.0f)) kv.push_back({gd_key::kScaleY, fmtFloat(r.scaleY)});
	for (const Prop& p : r.props) {
		if (p.value.index() == 0 || isColumnKey(p.key)) continue;
		kv.push_back({p.key, fmtProp(p.value)});
	}
	std::stable_sort(kv.begin(), kv.end(), [](const KV& a, const KV& b) { return a.key < b.key; });

	std::string out;
	out.reserve(96);
	for (std::size_t i = 0; i < kv.size(); ++i) {
		if (i != 0) out += ',';
		out += std::to_string(kv[i].key);
		out += ',';
		out += kv[i].text;
	}
	return out;
}

std::vector<SettingEntry> parseSettingsString(std::string_view text) {
	const std::string_view s = trim(text);
	std::map<std::string, std::string> kv;
	std::size_t pos = 0;
	while (pos <= s.size() && !s.empty()) {
		std::size_t comma = s.find(',', pos);
		const std::string_view k = comma == std::string_view::npos ? s.substr(pos) : s.substr(pos, comma - pos);
		std::string_view v;
		if (comma == std::string_view::npos) {
			pos = s.size() + 1;
		} else {
			pos = comma + 1;
			comma = s.find(',', pos);
			v = comma == std::string_view::npos ? s.substr(pos) : s.substr(pos, comma - pos);
			pos = comma == std::string_view::npos ? s.size() + 1 : comma + 1;
		}
		if (!k.empty()) kv[std::string(k)] = std::string(v);
	}
	std::vector<SettingEntry> out;
	out.reserve(kv.size());
	for (auto& [k, v] : kv) out.push_back(SettingEntry{k, std::move(v), false});
	return out;
}

std::string formatSettingsString(const std::vector<SettingEntry>& entries) {
	std::string out;
	for (const SettingEntry& e : entries) {
		if (e.removed) continue;
		if (!out.empty()) out += ',';
		out += e.key;
		out += ',';
		out += e.value;
	}
	return out;
}

} // namespace ltl::rec

// Pure logic: conversion between GD's object / level-header "save strings" and the recording model.
// No GD headers: the glue gets the text from GameObject::getSaveString() and LevelSettingsObject::
// getSaveString() and hands it to these functions.
//
// GD writes an object as comma separated  key,value,key,value,...  (a trailing ';' may follow). The
// keys the recorder turns into first-class ObjectRecord columns are in gd_key:: below; EVERY other
// key is kept as a property (Prop) so nothing GD saves is lost:
//   * the value is an int64 when its text is a canonical integer ("-12", never "007" or "+5"),
//   * an int list when the key is 57 (group ids, written "1.2.3") and the text is canonical,
//   * otherwise the verbatim text (floats, base64, colour strings, ...): lossless by construction.
// Properties are sorted by key with unique keys (later duplicates win), which the shadow state and the
// diff code rely on. Scale is normalised: scaleX/scaleY hold the effective scale (key 128/129, else
// key 32, else 1); formatObjectString() writes 128/129 back.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "core/gdtl/model.hpp"
#include "core/result.hpp"

namespace ltl::rec {

namespace gd_key {
inline constexpr std::uint32_t kObjectId = 1;
inline constexpr std::uint32_t kX = 2;
inline constexpr std::uint32_t kY = 3;
inline constexpr std::uint32_t kFlipX = 4;
inline constexpr std::uint32_t kFlipY = 5;
inline constexpr std::uint32_t kRotation = 6;
inline constexpr std::uint32_t kColorBase = 21;
inline constexpr std::uint32_t kColorDetail = 22;
inline constexpr std::uint32_t kZLayer = 24;
inline constexpr std::uint32_t kZOrder = 25;
inline constexpr std::uint32_t kScale = 32;
inline constexpr std::uint32_t kGroups = 57;
inline constexpr std::uint32_t kScaleX = 128;
inline constexpr std::uint32_t kScaleY = 129;
} // namespace gd_key

// True for the keys that live in ObjectRecord columns rather than in props.
bool isColumnKey(std::uint32_t key);

struct ParseStats {
	std::uint32_t droppedPairs = 0;  // pairs that were malformed (bad key, dangling key, unparsable column value)
};

// Parses one object. Fails only when there is no usable object id (key 1). The record's rid is 0.
Result<gdtl::ObjectRecord> parseObjectString(std::string_view s, ParseStats* stats = nullptr);

// Inverse of parseObjectString for records it produced: parseObjectString(formatObjectString(r)) == r
// (compared bit-exactly). Keys are written in ascending order; default columns are omitted except x, y.
std::string formatObjectString(const gdtl::ObjectRecord& r);

// Level header "kA13,0,kA15,0,..." (values may be empty, keys are arbitrary text). Sorted by key,
// later duplicates win, empty keys are ignored.
std::vector<gdtl::SettingEntry> parseSettingsString(std::string_view s);
std::string formatSettingsString(const std::vector<gdtl::SettingEntry>& entries);

} // namespace ltl::rec

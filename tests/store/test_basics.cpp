// Phase 3 tests, part 1: the small pieces of the storage layer - SHA-256, UUIDs, the level sketch / similarity /
// fingerprint, the identity tags, the shared-id rule, the storage policy and the retention planner.
#include <algorithm>
#include <cstring>
#include <set>
#include "core/level_info.hpp"
#include "core/store/identity.hpp"
#include "core/store/policy.hpp"
#include "core/store/retention.hpp"
#include "core/store/sha256.hpp"
#include "core/store/uuid.hpp"
#include "harness.hpp"
#include "rng.hpp"

using namespace ltl;
using namespace ltl::store;

namespace {

Bytes pattern(std::size_t n) {
	Bytes b(n);
	for (std::size_t i = 0; i < n; ++i) b[i] = static_cast<Byte>((i * 7 + 3) & 0xFF);
	return b;
}

std::string hex(const Sha256Digest& d) { return toHex(ByteSpan(d.data(), d.size())); }

// ---- SHA-256 ------------------------------------------------------------------------------------------
TEST(sha256_matches_the_published_vectors) {
	CHECK_EQ(hex(sha256(std::string_view(""))), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	CHECK_EQ(hex(sha256(std::string_view("abc"))), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	CHECK_EQ(hex(sha256(std::string_view("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"))),
		"248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
	Sha256 big;
	const std::string chunk(1000, 'a');
	for (int i = 0; i < 1000; ++i) big.update(std::string_view(chunk));
	CHECK_EQ(hex(big.finish()), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(sha256_matches_python_hashlib_at_every_padding_boundary) {
	// digests computed with Python's hashlib for the bytes (i * 7 + 3) & 0xFF
	struct V { std::size_t n; const char* digest; };
	const V vectors[] = {
		{0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
		{1, "084fed08b978af4d7d196a7446a86b58009e636b611db16211b65a9aadff29c5"},
		{3, "6ab0dba1f4f1dfbb37b4f9eeb092c09fca4900ad32bdcd147d8dde35d6c87c35"},
		{55, "e7313d333c272e639f790978283f9eb392e843d0f29b7016828bb1daa4aac70b"},
		{56, "4324d65f3c103567f5589c710bc08f8523f929a9272e3af36fc968e52abc6c27"},
		{57, "35df609437dcfea3279283ab79fd554e2bf78f8f7ae2de532d8ee300b09e8f73"},
		{63, "81c80242132f230c3bd41b3e63bbcff16107339549214a99614ff26664625055"},
		{64, "39e3d7b6b5d075d37d053ad89b24b41bef4f3c29760c84447cab3f3be1882241"},
		{65, "aacca6ff74fdbb296d165a45cecfa04e5127bc008770fbbdd48006f2d2fae95e"},
		{119, "9ce7368e4daf32341631b492e80359dc9f594b48453cd0dd5bf0b19279cc177e"},
		{120, "7836b787757e95e58b3ca5aec90b1b004e8deba1e50e9675af9cabf1a13a04b5"},
		{121, "1189a98a00c71bc1848ea8bdc9700b442bee0be7c3f45172303f1ab0b6f1617e"},
		{127, "a8d23e75d936f303d248888d9b165ee543f4cbafcad3c9dd2a79bd84faa11d07"},
		{128, "d2742f1f4ac6bb7ca2b239ee18402ba8b3f9f8e652d2a72973c2b9ba11c08cf6"},
		{129, "307f8fc2c1622b92762e818d39a185d4d667ad49a4b07ceae1f4afa008a93ec4"},
		{1000, "1e9bc38cbf860b9ec31918b065f9b52476c549a782e0e7990bed8ce3868d2371"},
		{4101, "005c4b7258b59b4b89547cb518b0e274265f38d896057f93e0471ebbca274de2"},
	};
	for (const V& v : vectors) {
		const Bytes data = pattern(v.n);
		CHECK_EQ(hex(sha256(ByteSpan(data))), std::string(v.digest));
	}
}

TEST(sha256_is_the_same_however_the_input_is_split) {
	Rng rng(11);
	for (int round = 0; round < 60; ++round) {
		const Bytes data = pattern(static_cast<std::size_t>(rng.below(700)));
		const auto expected = sha256(ByteSpan(data));
		Sha256 s;
		std::size_t at = 0;
		while (at < data.size()) {
			const std::size_t n = (std::min)(data.size() - at, static_cast<std::size_t>(rng.below(130)));
			s.update(ByteSpan(data.data() + at, n));
			at += n;
		}
		CHECK(s.finish() == expected);
	}
}

TEST(sha256_can_be_reused_after_reset) {
	Sha256 s;
	s.update(std::string_view("abc"));
	(void)s.finish();
	s.reset();
	s.update(std::string_view("abc"));
	CHECK_EQ(hex(s.finish()), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

// ---- UUIDs ----------------------------------------------------------------------------------------------
class ScriptedEntropy final : public IEntropy {
public:
	explicit ScriptedEntropy(Bytes b) : bytes_(std::move(b)) {}
	void fill(std::span<Byte> out) override {
		for (Byte& o : out) {
			o = bytes_.empty() ? Byte{0} : bytes_[at_ % bytes_.size()];
			++at_;
		}
	}
private:
	Bytes bytes_;
	std::size_t at_ = 0;
};

TEST(uuid_v4_sets_the_version_and_variant_bits) {
	ScriptedEntropy all_ff(Bytes(16, Byte{0xFF}));
	const Uuid a = makeUuidV4(all_ff);
	CHECK_EQ(toString(a), "ffffffff-ffff-4fff-bfff-ffffffffffff");
	ScriptedEntropy zeros(Bytes(16, Byte{0}));
	const Uuid b = makeUuidV4(zeros);
	CHECK_EQ(toString(b), "00000000-0000-4000-8000-000000000000");
	CHECK(!isNil(b));  // the version bits make even all-zero entropy a non-nil id
}

TEST(uuid_text_round_trips_and_rejects_garbage) {
	SystemEntropy e;
	for (int i = 0; i < 200; ++i) {
		const Uuid u = makeUuidV4(e);
		const std::string text = toString(u);
		REQUIRE_EQ(text.size(), 36u);
		const auto back = parseUuid(text);
		REQUIRE(back.has_value());
		CHECK(*back == u);
		std::string upper = text;
		std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
		const auto backUpper = parseUuid(upper);
		REQUIRE(backUpper.has_value());
		CHECK(*backUpper == u);
		CHECK_EQ(shortId(u), text.substr(0, 8));
		CHECK_EQ(text[14], '4');
		CHECK(std::string("89ab").find(text[19]) != std::string::npos);
	}
	CHECK(!parseUuid("").has_value());
	CHECK(!parseUuid("00000000-0000-4000-8000-00000000000").has_value());     // one digit short
	CHECK(!parseUuid("00000000-0000-4000-8000-0000000000000").has_value());   // one too many
	CHECK(!parseUuid("00000000_0000-4000-8000-000000000000").has_value());    // wrong separator
	CHECK(!parseUuid("0000000g-0000-4000-8000-000000000000").has_value());    // not hex
	CHECK(!parseUuid("00000000-0000-4000-8000-00000000000 ").has_value());
	Uuid nil{};
	CHECK(isNil(nil));
	CHECK_EQ(toString(nil), "00000000-0000-0000-0000-000000000000");
}

TEST(uuid_system_entropy_does_not_repeat) {
	SystemEntropy e;
	std::set<std::string> seen;
	for (int i = 0; i < 20000; ++i) seen.insert(toString(makeUuidV4(e)));
	CHECK_EQ(seen.size(), 20000u);
}

// ---- the sketch, the similarity and the fingerprint --------------------------------------------------------
gdtl::ObjectRecord obj(std::uint32_t key, float x, float y) {
	gdtl::ObjectRecord r;
	r.key = key;
	r.x = x;
	r.y = y;
	return r;
}

std::vector<gdtl::ObjectRecord> level(int n, std::uint64_t seed, int keyBase = 1) {
	Rng r(seed);
	std::vector<gdtl::ObjectRecord> v;
	for (int i = 0; i < n; ++i)
		v.push_back(obj(static_cast<std::uint32_t>(static_cast<std::uint64_t>(keyBase) + r.below(30)), 15.0f + 30.0f * static_cast<float>(r.below(2000)), 15.0f + 30.0f * static_cast<float>(r.below(80))));
	return v;
}

TEST(object_hash_depends_on_geometry_only) {
	gdtl::ObjectRecord a = obj(1, 15, 15);
	const std::uint64_t base = objectSampleHash(a);
	gdtl::ObjectRecord b = a;
	b.rid = 99;  // the recording id is per session and never part of a level's identity
	CHECK_EQ(objectSampleHash(b), base);
	b = a;
	b.zOrder = 3;
	b.colorBase = 5;
	b.props.push_back(gdtl::Prop{57, std::vector<std::int64_t>{1, 2}});
	CHECK_EQ(objectSampleHash(b), base);  // properties and colours are edited all the time: not identity
	for (int field = 0; field < 7; ++field) {
		b = a;
		switch (field) {
			case 0: b.key = 2; break;
			case 1: b.x += 30; break;
			case 2: b.y += 30; break;
			case 3: b.rotation = 90; break;
			case 4: b.scaleX = 2; break;
			case 5: b.scaleY = 2; break;
			case 6: b.flags = gdtl::obj_flag::kFlipX; break;
		}
		CHECK(objectSampleHash(b) != base);
	}
}

TEST(sketch_is_the_k_smallest_distinct_hashes_in_order) {
	SketchBuilder b;
	Rng r(3);
	std::vector<std::uint64_t> all;
	for (int i = 0; i < 1000; ++i) {
		const std::uint64_t h = r.next();
		all.push_back(h);
		all.push_back(h);  // duplicates must not take two places
		b.add(h);
		b.add(h);
	}
	const Sketch s = b.build();
	std::sort(all.begin(), all.end());
	all.erase(std::unique(all.begin(), all.end()), all.end());
	all.resize(kSketchSize);
	CHECK(s.hashes == all);
}

TEST(sketch_does_not_depend_on_object_order_or_ids) {
	auto objects = level(500, 5);
	const Sketch a = sketchOf(std::span<const gdtl::ObjectRecord>(objects));
	Rng r(9);
	for (std::size_t i = objects.size() - 1; i > 0; --i) std::swap(objects[i], objects[r.below(i + 1)]);
	for (std::size_t i = 0; i < objects.size(); ++i) objects[i].rid = i + 1000;
	CHECK(sketchOf(std::span<const gdtl::ObjectRecord>(objects)) == a);
	std::map<gdtl::ObjectId, gdtl::ObjectRecord> asMap;
	for (const auto& o : objects) asMap[o.rid] = o;
	CHECK(sketchOf(asMap) == a);
}

TEST(similarity_of_identical_unrelated_and_empty_levels) {
	const auto one = level(400, 1);
	const Sketch a = sketchOf(std::span<const gdtl::ObjectRecord>(one));
	REQUIRE(similarity(a, a).has_value());
	CHECK_EQ(*similarity(a, a), 1.0);
	const auto other = level(400, 2, 1000);  // different object types: nothing in common
	const Sketch c = sketchOf(std::span<const gdtl::ObjectRecord>(other));
	CHECK_EQ(*similarity(a, c), 0.0);
	CHECK(!similarity(a, Sketch{}).has_value());
	CHECK(!similarity(Sketch{}, a).has_value());
	CHECK(!similarity(Sketch{}, Sketch{}).has_value());
}

TEST(similarity_is_exact_for_small_levels) {
	// fewer than kSketchSize objects: the sketch holds all of them, the estimate is the true share
	auto a = level(30, 4);
	auto b = a;
	b.resize(20);  // b is a subset: 20 of 30 in common
	const auto s = similarity(sketchOf(std::span<const gdtl::ObjectRecord>(a)), sketchOf(std::span<const gdtl::ObjectRecord>(b)));
	REQUIRE(s.has_value());
	CHECK(*s > 0.6 && *s < 0.72);  // 20 / 30 = 0.667 (a few random duplicates of the generator may shift it a little)
}

TEST(similarity_estimates_the_true_share_within_a_tolerance) {
	// A: 3000 objects. B keeps `shared` of them and adds new ones; the true Jaccard share is shared / (6000 - shared).
	const auto base = level(3000, 21);
	const Sketch sa = sketchOf(std::span<const gdtl::ObjectRecord>(base));
	for (int shared : {3000, 2400, 1500, 600, 0}) {
		auto b = std::vector<gdtl::ObjectRecord>(base.begin(), base.begin() + shared);
		auto extra = level(3000 - shared, 22 + static_cast<std::uint64_t>(shared), 500);  // keys 500+: never equal to the base's
		b.insert(b.end(), extra.begin(), extra.end());
		const double truth = static_cast<double>(shared) / static_cast<double>(6000 - shared);
		const auto est = similarity(sa, sketchOf(std::span<const gdtl::ObjectRecord>(b)));
		REQUIRE(est.has_value());
		// k = 64: the standard error is about sqrt(p (1 - p) / 64) <= 0.063; five sigmas
		CHECK(std::abs(*est - truth) < 0.32);
	}
}

TEST(the_decision_threshold_separates_edits_from_unrelated_levels) {
	// A level with 800 objects after a heavy editing session (20 percent replaced) must still look like itself,
	// and a different level must not: this is what the matching threshold (0.5) relies on. 100 random seeds.
	int editedBelow = 0, unrelatedAbove = 0;
	for (std::uint64_t seed = 1; seed <= 100; ++seed) {
		const auto base = level(800, seed * 13);
		auto edited = base;
		Rng r(seed);
		for (std::size_t i = 0; i < edited.size(); ++i)
			if (r.chance(0.2)) edited[i] = obj(static_cast<std::uint32_t>(600 + r.below(50)), 15.0f + 30.0f * static_cast<float>(r.below(4000)), 15.0f + 30.0f * static_cast<float>(r.below(90)));
		const auto sa = sketchOf(std::span<const gdtl::ObjectRecord>(base));
		if (*similarity(sa, sketchOf(std::span<const gdtl::ObjectRecord>(edited))) < 0.5) ++editedBelow;
		const auto unrelated = level(800, seed * 13 + 7, 2000);
		if (*similarity(sa, sketchOf(std::span<const gdtl::ObjectRecord>(unrelated))) >= 0.5) ++unrelatedAbove;
	}
	CHECK_EQ(unrelatedAbove, 0);
	// 20 percent replaced = a true share of 0.8 / 1.2 = 0.667; a bottom-64 estimate falls under 0.5 about 1 time in 100
	CHECK(editedBelow <= 5);
}

TEST(sketch_encoding_round_trips_and_rejects_damage) {
	const auto objects = level(300, 8);
	const Sketch s = sketchOf(std::span<const gdtl::ObjectRecord>(objects));
	CHECK(decodeSketch(ByteSpan(encodeSketch(s))) == s);
	CHECK(decodeSketch(ByteSpan(encodeSketch(Sketch{}))) == Sketch{});
	Bytes raw = encodeSketch(s);
	Bytes cut(raw.begin(), raw.end() - 3);
	CHECK(decodeSketch(ByteSpan(cut)).empty());            // truncated
	Bytes unsorted = raw;
	std::swap_ranges(unsorted.begin() + 1, unsorted.begin() + 9, unsorted.begin() + 9);  // first two hashes swapped
	CHECK(decodeSketch(ByteSpan(unsorted)).empty());       // not ascending
	Bytes huge{0xFF, 0xFF, 0x7F};                          // claims 2 million hashes
	CHECK(decodeSketch(ByteSpan(huge)).empty());
	CHECK(decodeSketch(ByteSpan()).empty());
}

TEST(fingerprint_follows_name_stamp_and_objects_but_not_the_object_count) {
	const auto objects = level(300, 8);
	const Sketch s = sketchOf(std::span<const gdtl::ObjectRecord>(objects));
	LevelInfo a{"My Level", "id-1", "stamp"};
	const auto fp = computeFingerprint(a, s);
	CHECK(computeFingerprint(a, s) == fp);                   // deterministic
	LevelInfo renamed = a;
	renamed.name = "My Level 2";
	CHECK(computeFingerprint(renamed, s) != fp);
	LevelInfo restamped = a;
	restamped.created = "other";
	CHECK(computeFingerprint(restamped, s) != fp);
	CHECK(computeFingerprint(a, Sketch{}) != fp);
	LevelInfo otherId = a;
	otherId.localId = "id-2";
	CHECK(computeFingerprint(otherId, s) == fp);             // the game's id is a separate signal, not part of the hash
	// Objects whose hash lies above the sample's largest never enter the sample, so adding them changes nothing:
	// the fingerprint does not look at how many objects the level has.
	auto more = objects;
	std::size_t added = 0;
	for (std::uint64_t seed = 100; added < 1000; ++seed)
		for (const auto& o : level(100, seed, 100))
			if (objectSampleHash(o) > s.hashes.back()) { more.push_back(o); ++added; }
	CHECK(more.size() >= objects.size() + 1000);
	CHECK(computeFingerprint(a, sketchOf(std::span<const gdtl::ObjectRecord>(more))) == fp);
}

TEST(identity_tags_round_trip_and_report_only_changes) {
	const auto objects = level(100, 3);
	const Sketch s = sketchOf(std::span<const gdtl::ObjectRecord>(objects));
	const LevelInfo l{"Name", "k126-value", "2026-01-01"};
	const auto fp = computeFingerprint(l, s);
	gdtl::MetaTags t;
	writeIdentity(t, l, s, fp);
	const RecordedIdentity id = readIdentity(t);
	CHECK(id.level == l);
	CHECK(id.sketch == s);
	REQUIRE(id.fingerprint.has_value());
	CHECK(*id.fingerprint == fp);

	CHECK(changedTags(t, t).empty());
	gdtl::MetaTags wanted;
	writeIdentity(wanted, LevelInfo{"Renamed", "k126-value", "2026-01-01"}, s, computeFingerprint(LevelInfo{"Renamed", "k126-value", "2026-01-01"}, s));
	const gdtl::MetaTags changed = changedTags(t, wanted);
	CHECK(changed.getString(gdtl::meta_tag::kLevelName).value_or("") == "Renamed");
	CHECK(changed.getBytes(gdtl::meta_tag::kFingerprint) != nullptr);
	CHECK(changed.getBytes(gdtl::meta_tag::kSketch) == nullptr);       // the sample did not change
	CHECK(changed.getBytes(gdtl::meta_tag::kGdLocalId) == nullptr);

	gdtl::MetaTags idless;
	writeIdentity(idless, LevelInfo{"X", "", ""}, Sketch{}, fp);
	CHECK(idless.getBytes(gdtl::meta_tag::kGdLocalId) == nullptr);      // an unknown id is not stored
	CHECK(idless.getBytes(gdtl::meta_tag::kLevelCreated) == nullptr);
	CHECK(readIdentity(gdtl::MetaTags{}).sketch.empty());
	CHECK(!readIdentity(gdtl::MetaTags{}).fingerprint.has_value());
}

// ---- the shared-id rule -----------------------------------------------------------------------------------
TEST(an_id_that_two_levels_share_is_used_for_neither) {
	LevelInfo open{"A", "X", ""};
	std::vector<LevelInfo> others{{"B", "Y", ""}, {"A Copy", "X", ""}, {"C", "", ""}, {"D", "Y", ""}};
	CHECK_EQ(clearSharedIds(open, others), 4u);  // X: open + "A Copy"; Y: "B" + "D"
	CHECK_EQ(open.localId, "");
	CHECK_EQ(others[0].localId, "");
	CHECK_EQ(others[1].localId, "");
	CHECK_EQ(others[3].localId, "");
	CHECK_EQ(open.name, "A");  // names are never touched
}

TEST(unique_ids_and_stamps_are_kept) {
	LevelInfo open{"A", "X", "s1"};
	std::vector<LevelInfo> others{{"B", "Y", "s2"}, {"C", "", ""}};
	CHECK_EQ(clearSharedIds(open, others), 0u);
	CHECK_EQ(open.localId, "X");
	CHECK_EQ(open.created, "s1");
	CHECK_EQ(others[0].localId, "Y");
	// stamps are judged on their own
	std::vector<LevelInfo> others2{{"B", "Y", "s1"}};
	CHECK_EQ(clearSharedIds(open, others2), 2u);
	CHECK_EQ(open.created, "");
	CHECK_EQ(open.localId, "X");
	CHECK_EQ(others2[0].created, "");
	CHECK_EQ(others2[0].localId, "Y");
}

TEST(empty_ids_never_count_as_shared) {
	LevelInfo open{"A", "", ""};
	std::vector<LevelInfo> others(50, LevelInfo{"B", "", ""});
	CHECK_EQ(clearSharedIds(open, others), 0u);
}

// ---- the storage policy -----------------------------------------------------------------------------------
TEST(policy_values_are_clamped_and_defaults_are_the_documented_ones) {
	const StoragePolicy d;
	CHECK_EQ(d.autosaveIntervalMs, 5000u);
	CHECK(d.durableAutosave);
	CHECK(d.retention.enabled);
	CHECK_EQ(d.retention.maxTotalBytes, 4ull << 30);
	CHECK_EQ(d.retention.maxAgeDays, 0u);
	CHECK_EQ(d.retention.minKeep, 5u);
	StoragePolicy p;
	p.autosaveIntervalMs = 1;
	CHECK_EQ(sanitized(p).autosaveIntervalMs, kMinAutosaveMs);
	p.autosaveIntervalMs = 99'999'999;
	CHECK_EQ(sanitized(p).autosaveIntervalMs, kMaxAutosaveMs);
	p.retention.minKeep = 4'000'000'000u;
	p.retention.maxAgeDays = 4'000'000'000u;
	CHECK(sanitized(p).retention.minKeep <= 100000u);
	CHECK(sanitized(p).retention.maxAgeDays <= 36500u);
}

// ---- the retention planner --------------------------------------------------------------------------------
constexpr std::int64_t kDay = 86'400'000;
constexpr std::int64_t kNow = 1'800'000'000'000;

RetentionItem item(const char* file, std::uint64_t bytes, std::int64_t ageDays, bool orphan = false, bool prot = false) {
	RetentionItem it;
	it.file = file;
	it.bytes = bytes;
	it.lastActivityUnixMs = kNow - ageDays * kDay;
	it.orphan = orphan;
	it.protectedNow = prot;
	return it;
}

std::vector<std::string> names(const std::vector<RetentionAction>& v) {
	std::vector<std::string> n;
	for (const auto& a : v) n.push_back(a.file);
	return n;
}

TEST(retention_does_nothing_when_disabled_or_within_limits) {
	std::vector<RetentionItem> items{item("a", 100, 400), item("b", 100, 10)};
	RetentionPolicy p;
	p.minKeep = 0;
	p.maxTotalBytes = 1000;
	p.maxAgeDays = 0;
	CHECK(planRetention(items, p, kNow).empty());
	p.maxTotalBytes = 10;
	p.enabled = false;
	CHECK(planRetention(items, p, kNow).empty());
	p.enabled = true;
	p.maxTotalBytes = 0;  // 0 = no size limit
	CHECK(planRetention(items, p, kNow).empty());
}

TEST(retention_age_rule_deletes_the_old_ones_and_keeps_minKeep) {
	std::vector<RetentionItem> items{item("old1", 10, 500), item("old2", 10, 400), item("mid", 10, 100), item("new", 10, 1)};
	RetentionPolicy p;
	p.maxTotalBytes = 0;
	p.maxAgeDays = 365;
	p.minKeep = 0;
	CHECK((names(planRetention(items, p, kNow)) == std::vector<std::string>{"old1", "old2"}));  // oldest first
	p.minKeep = 3;  // at least 3 stay: only one of the two old ones may go
	CHECK((names(planRetention(items, p, kNow)) == std::vector<std::string>{"old1"}));
	p.minKeep = 4;
	CHECK(planRetention(items, p, kNow).empty());
}

TEST(retention_size_rule_removes_vanished_levels_first_then_the_oldest) {
	std::vector<RetentionItem> items{
		item("gone-new", 100, 5, /*orphan*/ true), item("alive-old", 100, 300), item("alive-new", 100, 2), item("gone-old", 100, 50, true)};
	RetentionPolicy p;
	p.maxTotalBytes = 250;
	p.maxAgeDays = 0;
	p.minKeep = 0;
	// 400 bytes, limit 250: two must go. Orphans first (oldest first), so gone-old and gone-new.
	CHECK((names(planRetention(items, p, kNow)) == std::vector<std::string>{"gone-old", "gone-new"}));
	p.maxTotalBytes = 150;  // three must go: both orphans, then the older living one
	CHECK((names(planRetention(items, p, kNow)) == std::vector<std::string>{"gone-old", "gone-new", "alive-old"}));
}

TEST(retention_never_deletes_the_protected_recording_or_goes_below_minKeep) {
	std::vector<RetentionItem> items{item("active", 1000, 900, true, /*protected*/ true), item("b", 10, 800), item("c", 10, 700)};
	RetentionPolicy p;
	p.maxTotalBytes = 1;
	p.maxAgeDays = 30;
	p.minKeep = 0;
	CHECK((names(planRetention(items, p, kNow)) == std::vector<std::string>{"b", "c"}));  // the active one stays whatever its age and size
	p.minKeep = 2;  // the count includes the protected one: only one of the others may go
	CHECK(names(planRetention(items, p, kNow)).size() == 1u);
	p.minKeep = 3;
	CHECK(planRetention(items, p, kNow).empty());
}

TEST(retention_age_deletions_count_towards_the_size_limit) {
	std::vector<RetentionItem> items{item("ancient", 600, 1000), item("a", 300, 20), item("b", 300, 10)};
	RetentionPolicy p;
	p.maxTotalBytes = 700;
	p.maxAgeDays = 365;
	p.minKeep = 0;
	// 1200 bytes. The age rule removes "ancient" (-> 600), which is under 700: the size rule has nothing left to do.
	CHECK((names(planRetention(items, p, kNow)) == std::vector<std::string>{"ancient"}));
}

TEST(retention_is_deterministic_for_ties_and_reports_a_reason) {
	std::vector<RetentionItem> items{item("b", 100, 10), item("a", 100, 10), item("c", 100, 10)};
	RetentionPolicy p;
	p.maxTotalBytes = 100;
	p.minKeep = 0;
	const auto plan = planRetention(items, p, kNow);
	CHECK((names(plan) == std::vector<std::string>{"a", "b"}));  // equal age: by name
	for (const auto& a : plan) CHECK(!a.reason.empty());
	CHECK_EQ(plan[0].bytes, 100u);
}

} // namespace

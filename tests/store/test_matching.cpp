// Phase 3 tests, part 3: which recording belongs to the level that was just opened - the rename / copy / import /
// restore scenarios of the design (section 5), decided by decide() from what the files say and what else exists.
#include "core/store/matching.hpp"
#include "harness.hpp"
#include "rng.hpp"

using namespace ltl;
using namespace ltl::store;

namespace {

std::vector<gdtl::ObjectRecord> objects(int n, std::uint64_t seed, std::uint32_t keyBase = 1) {
	Rng r(seed);
	std::vector<gdtl::ObjectRecord> v;
	for (int i = 0; i < n; ++i) {
		gdtl::ObjectRecord o;
		o.key = keyBase + static_cast<std::uint32_t>(r.below(30));
		o.x = 15.0f + 30.0f * static_cast<float>(r.below(2000));
		o.y = 15.0f + 30.0f * static_cast<float>(r.below(80));
		v.push_back(o);
	}
	return v;
}

Sketch sk(const std::vector<gdtl::ObjectRecord>& v) { return sketchOf(std::span<const gdtl::ObjectRecord>(v)); }

// A level after some editing: `fraction` of its objects replaced by new ones.
std::vector<gdtl::ObjectRecord> edited(std::vector<gdtl::ObjectRecord> v, double fraction, std::uint64_t seed) {
	Rng r(seed);
	for (auto& o : v)
		if (r.chance(fraction)) {
			o.key = 700 + static_cast<std::uint32_t>(r.below(40));
			o.x = 15.0f + 30.0f * static_cast<float>(r.below(5000));
		}
	return v;
}

CatalogEntry entry(const char* file, const LevelInfo& level, const Sketch& sketch, std::int64_t lastActivity = 1'000'000) {
	CatalogEntry e;
	e.file = file;
	e.id = gdtl::Uuid{};
	for (std::size_t i = 0; i < e.id.size(); ++i) e.id[i] = static_cast<Byte>(file[i % std::char_traits<char>::length(file)] + static_cast<int>(i));
	e.identity.level = level;
	e.identity.sketch = sketch;
	e.lastActivityUnixMs = lastActivity;
	return e;
}

const auto kBase = objects(400, 1);

TEST(an_empty_folder_gives_a_new_recording_without_a_parent) {
	const Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), {}, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);
	CHECK(d.relation == Relation::Unrelated);
	CHECK(!d.reason.empty());
}

TEST(the_same_level_continues_its_recording) {
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK_EQ(d.entry, 0u);
	CHECK(d.relation == Relation::LikelySame);
	CHECK(!d.renamed);
}

TEST(a_level_edited_between_sessions_still_continues) {
	// the game was played with the mod off, or the recorder missed a save: 25 percent of the objects changed
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(edited(kBase, 0.25, 5)), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
}

TEST(a_different_level_that_reuses_a_name_gets_its_own_recording) {
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const auto other = objects(400, 77, 1000);
	const Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(other), es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);  // no parent: it is not a copy, it only shares a name
}

TEST(a_renamed_level_continues_when_the_old_name_is_gone) {
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const std::vector<LevelInfo> others{{"Something else", "", ""}, {"Beta", "", ""}};
	const Decision d = decide(LevelInfo{"Alpha v2", "", ""}, sk(kBase), es, others);
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.relation == Relation::LikelyRenamed);
	CHECK(d.renamed);
	CHECK_EQ(d.entry, 0u);
}

TEST(a_renamed_and_edited_level_still_continues) {
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const Decision d = decide(LevelInfo{"Alpha final", "", ""}, sk(edited(kBase, 0.2, 9)), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.renamed);
}

TEST(a_level_that_looks_like_an_existing_one_under_a_new_name_is_a_copy) {
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const std::vector<LevelInfo> others{{"Alpha", "", ""}};  // the original is still in the level list
	const Decision d = decide(LevelInfo{"Alpha Copy", "", ""}, sk(kBase), es, others);
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK(d.relation == Relation::CopyOf);
	CHECK_EQ(d.entry, 0u);  // its parent
}

TEST(a_copy_that_was_then_edited_is_still_a_copy_and_the_original_keeps_its_recording) {
	const auto copyObjects = edited(kBase, 0.15, 3);
	std::vector<CatalogEntry> es{entry("alpha.gdtl", {"Alpha", "", ""}, sk(kBase)), entry("copy.gdtl", {"Alpha Copy", "", ""}, sk(copyObjects))};
	// opening the copy: its own recording is the best match (same name)
	std::vector<LevelInfo> others{{"Alpha", "", ""}};
	Decision d = decide(LevelInfo{"Alpha Copy", "", ""}, sk(copyObjects), es, others);
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK_EQ(d.entry, 1u);
	// opening the original: also its own
	others = {{"Alpha Copy", "", ""}};
	d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), es, others);
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK_EQ(d.entry, 0u);
}

TEST(the_games_level_id_decides_when_it_exists) {
	const Sketch s = sk(kBase);
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "k-1", ""}, s)};
	// same id: the level is the same whatever its name and objects are now
	Decision d = decide(LevelInfo{"Totally new name", "k-1", ""}, sk(objects(400, 99, 2000)), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.relation == Relation::SameLocalId);
	CHECK(d.renamed);
	// same name, same objects, but another id: another level. A look-alike is a copy, a stranger is just new.
	d = decide(LevelInfo{"Alpha", "k-2", ""}, s, es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK(d.relation == Relation::CopyOf);
	d = decide(LevelInfo{"Alpha", "k-2", ""}, sk(objects(400, 98, 2000)), es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);
}

TEST(a_rename_with_a_known_id_does_not_need_the_old_name_to_be_gone) {
	// another level that happens to carry the old name does not turn a same-id level into a copy
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "k-1", ""}, sk(kBase))};
	const std::vector<LevelInfo> others{{"Alpha", "k-9", ""}};
	const Decision d = decide(LevelInfo{"Alpha 2", "k-1", ""}, sk(kBase), es, others);
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.relation == Relation::SameLocalId);
}

TEST(an_unknown_id_on_one_side_is_no_evidence_either_way) {
	// the recording has an id, the level shows none (the game gave nothing, or the id was shared with another level)
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "k-1", ""}, sk(kBase))};
	Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.relation == Relation::LikelySame);
	// and the other way round
	es = {entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	d = decide(LevelInfo{"Alpha", "k-1", ""}, sk(kBase), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
}

TEST(the_creation_stamp_decides_when_there_is_no_id) {
	const Sketch s = sk(kBase);
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", "stamp-1"}, s)};
	Decision d = decide(LevelInfo{"Renamed", "", "stamp-1"}, sk(objects(400, 98, 2000)), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.relation == Relation::SameCreated);
	d = decide(LevelInfo{"Alpha", "", "stamp-2"}, s, es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK(d.relation == Relation::CopyOf);
}

TEST(the_id_outweighs_the_stamp_which_outweighs_name_and_objects) {
	const Sketch s = sk(kBase);
	std::vector<CatalogEntry> es{
		entry("by-name.gdtl", {"Alpha", "", ""}, s),
		entry("by-stamp.gdtl", {"Old", "", "st"}, s),
		entry("by-id.gdtl", {"Older", "id", ""}, s)};
	Decision d = decide(LevelInfo{"Alpha", "id", "st"}, s, es, {});
	CHECK_EQ(d.entry, 2u);
	CHECK(d.relation == Relation::SameLocalId);
	d = decide(LevelInfo{"Alpha", "", "st"}, s, es, {});
	CHECK_EQ(d.entry, 1u);
	CHECK(d.relation == Relation::SameCreated);
	d = decide(LevelInfo{"Alpha", "", ""}, s, es, {});
	CHECK_EQ(d.entry, 0u);
	CHECK(d.relation == Relation::LikelySame);
}

TEST(a_level_restored_from_a_backup_continues_its_recording) {
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	// rolled back to an older state that has only half of today's objects: 200 of 400 in common
	auto older = kBase;
	older.resize(200);
	Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(older), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.relation == Relation::LikelySame);
	// a level rebuilt from scratch under the same name shares (almost) nothing: it is not that recording's level
	older.resize(20);  // 20 of 400 = 5 percent
	d = decide(LevelInfo{"Alpha", "", ""}, sk(older), es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);
	// under ANOTHER name the same half-restored level is not recognised (no name evidence, and 0.5 is the bar there)
	older = kBase;
	older.resize(120);  // 30 percent
	d = decide(LevelInfo{"Alpha restored", "", ""}, sk(older), es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);
}

TEST(a_recording_without_a_sample_matches_by_name_only) {
	// recordings of Phase 2 carry the level name and nothing else
	std::vector<CatalogEntry> es{entry("old.gdtl", {"Alpha", "", ""}, Sketch{})};
	Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), es, {});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK(d.relation == Relation::LikelySame);
	// a different name has nothing to go on: new recording (never a guess)
	d = decide(LevelInfo{"Beta", "", ""}, sk(kBase), es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);
}

TEST(an_empty_level_matches_by_name_only) {
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	Decision d = decide(LevelInfo{"Alpha", "", ""}, Sketch{}, es, {});
	CHECK(d.kind == Decision::Kind::Continue);  // a new level that was emptied: still that level
	d = decide(LevelInfo{"Beta", "", ""}, Sketch{}, es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);
}

TEST(the_best_candidate_wins_and_ties_are_broken_the_same_way_every_time) {
	const auto s1 = kBase;
	const auto s2 = edited(kBase, 0.3, 1);
	// two recordings carry the same name (two levels called "Alpha"): the one that looks more like the level wins
	std::vector<CatalogEntry> es{entry("first.gdtl", {"Alpha", "", ""}, sk(s1)), entry("second.gdtl", {"Alpha", "", ""}, sk(s2))};
	Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(edited(s2, 0.02, 4)), es, {});
	CHECK_EQ(d.entry, 1u);
	d = decide(LevelInfo{"Alpha", "", ""}, sk(s1), es, {});
	CHECK_EQ(d.entry, 0u);
	// identical in every respect: the more recently used recording, then the file name
	es = {entry("b.gdtl", {"Alpha", "", ""}, sk(s1), 100), entry("a.gdtl", {"Alpha", "", ""}, sk(s1), 100), entry("c.gdtl", {"Alpha", "", ""}, sk(s1), 50)};
	d = decide(LevelInfo{"Alpha", "", ""}, sk(s1), es, {});
	CHECK_EQ(es[d.entry].file, std::string("a.gdtl"));
	es[2].lastActivityUnixMs = 500;
	d = decide(LevelInfo{"Alpha", "", ""}, sk(s1), es, {});
	CHECK_EQ(es[d.entry].file, std::string("c.gdtl"));
}

TEST(identical_levels_with_the_same_name_cannot_be_told_apart) {
	// KNOWN LIMIT (docs/storage.md): an imported or hand-copied level that keeps the name AND has no game id AND
	// has the same objects is indistinguishable from the level it copies. It continues the same recording.
	std::vector<CatalogEntry> es{entry("a.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const std::vector<LevelInfo> others{{"Alpha", "", ""}};
	const Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), es, others);
	CHECK(d.kind == Decision::Kind::Continue);
	// ... but with the game's ids the two are told apart
	es = {entry("a.gdtl", {"Alpha", "k-1", ""}, sk(kBase))};
	const Decision withIds = decide(LevelInfo{"Alpha", "k-2", ""}, sk(kBase), es, std::vector<LevelInfo>{{"Alpha", "k-1", ""}});
	CHECK(withIds.kind == Decision::Kind::NewRecording);
	CHECK_EQ(withIds.entry, 0u);
}

TEST(a_file_with_a_duplicate_id_is_never_chosen) {
	auto dup = entry("copy-by-hand.gdtl", {"Alpha", "", ""}, sk(kBase));
	dup.duplicateId = true;
	std::vector<CatalogEntry> es{dup};
	const Decision d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), es, {});
	CHECK(d.kind == Decision::Kind::NewRecording);
	CHECK_EQ(d.entry, Decision::kNone);
}

TEST(rename_then_copy_then_rename_back_over_a_long_history) {
	// the scenarios chained: the recordings accumulate, every step picks what a person would expect
	std::vector<CatalogEntry> es;
	auto level = kBase;
	es.push_back(entry("alpha.gdtl", {"Alpha", "", ""}, sk(level)));
	// 1. rename Alpha -> Beta (the old name is gone)
	Decision d = decide(LevelInfo{"Beta", "", ""}, sk(level), es, {});
	REQUIRE(d.kind == Decision::Kind::Continue);
	es[0].identity.level.name = "Beta";
	// 2. copy Beta -> Gamma (Beta remains)
	d = decide(LevelInfo{"Gamma", "", ""}, sk(level), es, std::vector<LevelInfo>{{"Beta", "", ""}});
	REQUIRE(d.kind == Decision::Kind::NewRecording);
	REQUIRE_EQ(d.entry, 0u);
	es.push_back(entry("gamma.gdtl", {"Gamma", "", ""}, sk(level)));
	// 3. Gamma is edited and saved (the sample follows), then both are opened again
	level = edited(level, 0.1, 3);
	es[1].identity.sketch = sk(level);
	d = decide(LevelInfo{"Gamma", "", ""}, sk(level), es, std::vector<LevelInfo>{{"Beta", "", ""}});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK_EQ(d.entry, 1u);
	d = decide(LevelInfo{"Beta", "", ""}, sk(kBase), es, std::vector<LevelInfo>{{"Gamma", "", ""}});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK_EQ(d.entry, 0u);
	// 4. Beta is renamed back to Alpha while Gamma still exists: Gamma's recording must not be taken
	d = decide(LevelInfo{"Alpha", "", ""}, sk(kBase), es, std::vector<LevelInfo>{{"Gamma", "", ""}});
	CHECK(d.kind == Decision::Kind::Continue);
	CHECK_EQ(d.entry, 0u);
	CHECK(d.renamed);
}

TEST(the_reason_names_the_level_and_the_file) {
	std::vector<CatalogEntry> es{entry("alpha-1234.gdtl", {"Alpha", "", ""}, sk(kBase))};
	const Decision d = decide(LevelInfo{"Alpha Copy", "", ""}, sk(kBase), es, std::vector<LevelInfo>{{"Alpha", "", ""}});
	CHECK(d.reason.find("Alpha Copy") != std::string::npos);
	CHECK(d.reason.find("alpha-1234.gdtl") != std::string::npos);
	CHECK(std::string(toString(Relation::SameLocalId)).size() > 0);
}

} // namespace

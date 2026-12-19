// Phase 6 tests: the small parts of the viewer: texts, the REC indicator and the hotkey table.
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include "core/ui/format.hpp"
#include "core/ui/hotkeys.hpp"
#include "core/ui/rec_indicator.hpp"
#include "harness.hpp"

using namespace ltl;
using namespace ltl::ui;

namespace {

// An independent UTF-8 validator (strict: no overlong forms, no surrogates, nothing above U+10FFFF).
bool validUtf8(const std::string& s) {
	for (std::size_t i = 0; i < s.size();) {
		const auto b = static_cast<unsigned char>(s[i]);
		std::size_t n = 0;
		unsigned cp = 0;
		if (b < 0x80) { ++i; continue; }
		if ((b & 0xE0) == 0xC0) { n = 2; cp = b & 0x1Fu; }
		else if ((b & 0xF0) == 0xE0) { n = 3; cp = b & 0x0Fu; }
		else if ((b & 0xF8) == 0xF0) { n = 4; cp = b & 0x07u; }
		else return false;
		if (i + n > s.size()) return false;
		for (std::size_t k = 1; k < n; ++k) {
			const auto c = static_cast<unsigned char>(s[i + k]);
			if ((c & 0xC0) != 0x80) return false;
			cp = (cp << 6) | (c & 0x3Fu);
		}
		if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000)) return false;
		if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
		i += n;
	}
	return true;
}

} // namespace

// ---- texts ----

TEST(clock_text_counts_whole_seconds_rounded_down) {
	CHECK_EQ(formatClock(0), "0:00");
	CHECK_EQ(formatClock(999), "0:00");
	CHECK_EQ(formatClock(1000), "0:01");
	CHECK_EQ(formatClock(59'999), "0:59");
	CHECK_EQ(formatClock(60'000), "1:00");
	CHECK_EQ(formatClock(754'000), "12:34");
	CHECK_EQ(formatClock(3'599'999), "59:59");
	CHECK_EQ(formatClock(3'600'000), "1:00:00");
	CHECK_EQ(formatClock(3'723'000), "1:02:03");
	CHECK_EQ(formatClock(86'400'000), "24:00:00");
	const std::string big = formatClock(std::numeric_limits<std::uint64_t>::max());
	CHECK(!big.empty() && big.size() < 40);
}

TEST(speed_text_has_at_most_two_decimals_and_no_trailing_zeros) {
	CHECK_EQ(formatSpeed(0.25), "0.25x");
	CHECK_EQ(formatSpeed(0.5), "0.5x");
	CHECK_EQ(formatSpeed(1.0), "1x");
	CHECK_EQ(formatSpeed(2.0), "2x");
	CHECK_EQ(formatSpeed(1.5), "1.5x");
	CHECK_EQ(formatSpeed(12.5), "12.5x");
	CHECK_EQ(formatSpeed(32.0), "32x");
	CHECK_EQ(formatSpeed(64.0), "64x");
	CHECK_EQ(formatSpeed(10.0), "10x");   // the zeros that belong to the number stay
	CHECK_EQ(formatSpeed(100.0), "100x");
	CHECK_EQ(formatSpeed(0.0), "?x");
	CHECK_EQ(formatSpeed(-1.0), "?x");
	CHECK_EQ(formatSpeed(std::numeric_limits<double>::quiet_NaN()), "?x");
	CHECK_EQ(formatSpeed(std::numeric_limits<double>::infinity()), "?x");
	CHECK(formatSpeed(1e300).size() < 12);
}

TEST(fit_text_says_the_target_in_seconds_or_as_a_clock) {
	CHECK_EQ(formatFit(30'000), "fit 30s");
	CHECK_EQ(formatFit(59'999), "fit 59s");
	CHECK_EQ(formatFit(60'000), "fit 1:00");
	CHECK_EQ(formatFit(120'000), "fit 2:00");
	CHECK_EQ(formatFit(0), "fit 0s");
}

TEST(ellipsize_cuts_by_code_points_and_never_splits_one) {
	CHECK_EQ(ellipsize("short", 10), "short");
	CHECK_EQ(ellipsize("exactly10!", 10), "exactly10!");
	CHECK_EQ(ellipsize("a longer title than fits", 10), "a longe...");
	CHECK_EQ(ellipsize("abcdef", 3), "...");
	CHECK_EQ(ellipsize("abcdef", 2), "..");
	CHECK_EQ(ellipsize("abcdef", 1), ".");
	CHECK_EQ(ellipsize("abcdef", 0), "");
	CHECK_EQ(ellipsize("", 5), "");
	// 2-, 3- and 4-byte characters: the limit counts characters, and the cut falls between them
	const std::string mixed = "h\xC3\xA9llo \xE2\x82\xAC \xF0\x9F\x98\x80 w\xC3\xB6rld end";
	CHECK_EQ(codePoints(mixed), 19u);
	for (std::size_t n = 0; n <= 20; ++n) {
		const std::string cut = ellipsize(mixed, n);
		CHECK(validUtf8(cut));
		CHECK(codePoints(cut) <= n);
		if (n >= 19) CHECK_EQ(cut, mixed);
	}
	CHECK_EQ(ellipsize(mixed, 8), "h\xC3\xA9llo...");
}

TEST(ellipsize_always_returns_valid_utf8_even_for_broken_input) {
	const std::string broken[] = {
		std::string("\xFF\xFE\xFD"), std::string("ab\x80"), std::string("\xC3"), std::string("\xE2\x82"), std::string("\xF0\x9F\x98"),
		std::string("\xC0\x80"), std::string("\xED\xA0\x80"), std::string("\xF4\x90\x80\x80"), std::string("x\xE2\x82\xAC\xE2"),
	};
	for (const std::string& s : broken) {
		for (std::size_t n = 0; n <= 8; ++n) {
			const std::string r = ellipsize(s, n);
			CHECK(validUtf8(r));
			CHECK(codePoints(r) <= n);
		}
	}
	CHECK_EQ(ellipsize(std::string("ab\x80"), 5), "ab");  // the stray byte is dropped
}

TEST(ellipsize_keeps_the_edges_of_every_valid_range_and_drops_the_first_value_beyond_them) {
	// the first and the last character of each length class stay as they are
	const char* const valid[] = {"\x7F", "\xC2\x80", "\xDF\xBF", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80", "\xEF\xBF\xBF", "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF"};
	for (const char* v : valid) {
		const std::string s = std::string("a") + v + "b";
		CHECK(validUtf8(s));
		CHECK_EQ(codePoints(s), 3u);
		CHECK_EQ(ellipsize(s, 10), s);
	}
	// one step beyond each of them is not a character (overlong forms, surrogates, above U+10FFFF): its bytes are dropped
	const char* const invalid[] = {"\xC0\x80", "\xC1\xBF", "\xE0\x80\x80", "\xE0\x9F\xBF", "\xED\xA0\x80", "\xED\xBF\xBF", "\xF0\x80\x80\x80", "\xF0\x8F\xBF\xBF",
		"\xF4\x90\x80\x80", "\xF5\x80\x80\x80"};
	for (const char* v : invalid) {
		const std::string s = std::string("a") + v + "b";
		CHECK(!validUtf8(s));
		CHECK_EQ(ellipsize(s, 20), "ab");
	}
}

// ---- the REC indicator ----

TEST(rec_indicator_without_a_session_says_so) {
	RecStatus s;
	const RecView v = recView(s, 0.0);
	CHECK(v.kind == RecView::Kind::Off);
	CHECK_EQ(v.text, "NOT REC");
	CHECK(!v.dotOn);
}

TEST(rec_indicator_shows_the_session_time_and_blinks_once_a_second) {
	RecStatus s;
	s.state = RecStatus::State::Active;
	s.sessionMs = 754'000;
	RecView v = recView(s, 100.0);
	CHECK(v.kind == RecView::Kind::Recording);
	CHECK_EQ(v.text, "REC 12:34");
	CHECK(v.dotOn);
	CHECK(recView(s, 599.0).dotOn);
	CHECK(!recView(s, 600.0).dotOn);
	CHECK(!recView(s, 999.0).dotOn);
	CHECK(recView(s, 1000.0).dotOn);
	CHECK(recView(s, 12'345'100.0).dotOn);   // any monotonic clock will do
	CHECK(!recView(s, 12'345'700.0).dotOn);
	CHECK(v.tooltip.empty());
	// a clock that is not a number must not break it
	v = recView(s, std::numeric_limits<double>::quiet_NaN());
	CHECK(v.kind == RecView::Kind::Recording);
	CHECK(v.dotOn);  // it reads as time zero: the dot is lit, not left to a comparison with NaN
	v = recView(s, std::numeric_limits<double>::infinity());
	CHECK(v.kind == RecView::Kind::Recording);
	CHECK(v.dotOn);
	// a clock below zero blinks like its mirror image
	CHECK(recView(s, -100.0).dotOn);
	CHECK(!recView(s, -700.0).dotOn);
}

TEST(rec_indicator_shows_pause_and_problems_differently_from_recording) {
	RecStatus s;
	s.state = RecStatus::State::Paused;
	RecView v = recView(s, 0.0);
	CHECK(v.kind == RecView::Kind::Paused);
	CHECK_EQ(v.text, "PAUSED");
	CHECK(v.dotOn);  // a pause shows a steady dot, it does not blink
	CHECK(recView(s, 700.0).dotOn);

	s.state = RecStatus::State::Stopped;
	s.error = "disk full";
	v = recView(s, 0.0);
	CHECK(v.kind == RecView::Kind::Problem);
	CHECK(v.dotOn);
	CHECK(v.tooltip.find("disk full") != std::string::npos);

	// the writer thread failed while the recorder believes it is active: that is a problem too, not a green light
	s = RecStatus{};
	s.state = RecStatus::State::Active;
	s.writerHealthy = false;
	v = recView(s, 0.0);
	CHECK(v.kind == RecView::Kind::Problem);
	CHECK_EQ(v.text, "REC OFF");

	// no session and an unhealthy writer is not a problem to show (there is nothing being recorded)
	s = RecStatus{};
	s.writerHealthy = false;
	CHECK(recView(s, 0.0).kind == RecView::Kind::Off);

	// a long error is cut
	s = RecStatus{};
	s.state = RecStatus::State::Stopped;
	s.error = std::string(2000, 'x');
	CHECK(recView(s, 0.0).tooltip.size() < 300);
}

TEST(rec_indicator_mentions_refused_edits_in_the_tooltip_but_keeps_recording) {
	RecStatus s;
	s.state = RecStatus::State::Active;
	s.droppedMessages = 3;
	const RecView v = recView(s, 0.0);
	CHECK(v.kind == RecView::Kind::Recording);
	CHECK(v.tooltip.find("3") != std::string::npos);
}

// ---- the hotkey table ----

TEST(hotkey_table_has_one_entry_per_action_in_action_order) {
	const HotkeyDef* t = hotkeyTable();
	std::set<std::string> keys, binds, names;
	for (std::size_t i = 0; i < kActionCount; ++i) {
		CHECK_EQ(static_cast<std::size_t>(t[i].action), i);
		CHECK(&hotkeyFor(t[i].action) == &t[i]);
		CHECK(t[i].settingKey != nullptr && t[i].settingKey[0] != 0);
		CHECK(t[i].defaultBind != nullptr && t[i].defaultBind[0] != 0);
		CHECK(t[i].name != nullptr && t[i].name[0] != 0);
		CHECK(keys.insert(t[i].settingKey).second);
		CHECK(binds.insert(t[i].defaultBind).second);  // no two actions share a default key
		CHECK(names.insert(t[i].name).second);
		CHECK(actionOfSetting(t[i].settingKey) == t[i].action);
	}
	CHECK_EQ(keys.size(), kActionCount);
	CHECK(actionOfSetting("not-a-key") == Action::Count);
	CHECK(actionOfSetting("") == Action::Count);
	CHECK(actionOfSetting("key-play-pause ") == Action::Count);
}

TEST(the_live_and_loop_actions_have_their_settings_and_default_keys) {
	CHECK_EQ(kActionCount, std::size_t{17});
	const HotkeyDef& live = hotkeyFor(Action::GoLive);
	CHECK_EQ(std::string(live.settingKey), "key-go-live");
	CHECK_EQ(std::string(live.defaultBind), "Alt+L");
	CHECK(!live.withoutViewer);
	CHECK(actionOfSetting("key-go-live") == Action::GoLive);
	const HotkeyDef& loop = hotkeyFor(Action::ToggleLoop);
	CHECK_EQ(std::string(loop.settingKey), "key-toggle-loop");
	CHECK_EQ(std::string(loop.defaultBind), "Alt+O");
	CHECK(!loop.withoutViewer);
	CHECK(actionOfSetting("key-toggle-loop") == Action::ToggleLoop);
}

TEST(only_showing_the_viewer_and_adding_a_bookmark_work_while_it_is_closed) {
	for (std::size_t i = 0; i < kActionCount; ++i) {
		const HotkeyDef& d = hotkeyTable()[i];
		const bool expected = d.action == Action::TogglePanel || d.action == Action::AddBookmark;
		CHECK_EQ(d.withoutViewer, expected);
	}
}

TEST(every_default_key_is_valid_in_geodes_grammar) {
	for (std::size_t i = 0; i < kActionCount; ++i) {
		const HotkeyDef& d = hotkeyTable()[i];
		const std::string why = checkBind(d.defaultBind, isDefaultKeyName);
		CHECK_EQ(why, "");
	}
}

TEST(the_bind_checker_follows_geodes_exact_case_grammar) {
	auto ok = [](const char* b) { return checkBind(b, isDefaultKeyName).empty(); };
	CHECK(ok("Alt+T"));
	CHECK(ok("Alt+PageUp"));
	CHECK(ok("Ctrl+Shift+Alt+Home"));
	CHECK(ok("Control+Option+Left"));
	CHECK(ok("Super+End"));
	CHECK(ok("T"));                       // a bare key is a bind too
	CHECK(!ok(""));
	CHECK(!ok("alt+T"));                  // modifiers are case-sensitive in Keybind::fromString
	CHECK(!ok("ALT+T"));
	CHECK(!ok("Alt+t"));                  // so are the key names
	CHECK(!ok("Alt+pageup"));
	CHECK(!ok("Alt+"));
	CHECK(!ok("+T"));
	CHECK(!ok("Alt++T"));
	CHECK(!ok("Alt+T+U"));                // two keys
	CHECK(!ok("T+Alt"));                  // a modifier after the key
	CHECK(!ok("Alt"));                    // only modifiers
	CHECK(!ok("Ctrl+Alt"));
	CHECK(!ok("Ctrl+Shift+Alt+Super+Win+T"));  // five modifiers
	CHECK(!ok("Alt+Nope"));
	CHECK(!ok("Alt T"));
	CHECK(!checkBind("Alt+T", nullptr).empty());  // without a key list nothing is known
}

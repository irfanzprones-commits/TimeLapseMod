// Video export: what can be typed, which moment each frame shows, and the real helper programs (curl, tar, ffmpeg).
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include "core/video/ffmpeg.hpp"
#include "core/video/plan.hpp"
#include "core/video/process.hpp"
#include "harness.hpp"

using namespace ltl;
using namespace ltl::video;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const char* name) {
	const fs::path dir = fs::temp_directory_path() / ("ltl-video-" + std::string(name));
	fs::remove_all(dir);
	fs::create_directories(dir);
	return dir;
}

bool have(const char* program) { return std::system((std::string("command -v ") + program + " >/dev/null 2>&1").c_str()) == 0; }

// one session: an edit at 1 s, then nothing until another at 61 s, ending at 62 s
replay::Timeline quietTimeline() {
	replay::TimelineBuilder b;
	b.beginSession(0, 0, 0);
	b.event(1000, gdtl::ObjectsDeleted{{1}});
	b.event(61000, gdtl::ObjectsDeleted{{2}});
	b.event(62000, gdtl::ObjectsDeleted{{3}});
	b.endSession(true, 0);
	return b.view();
}

template <class F>
bool waitFor(F&& done) {
	for (int i = 0; i < 600; ++i) {
		if (done()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	return false;
}

} // namespace

TEST(times_and_pieces_are_read_the_way_they_are_written) {
	CHECK(parseClock("0:34") == 34000u);
	CHECK(parseClock("1:02:03.5") == 3723500u);
	CHECK(parseClock("90") == 90000u);
	CHECK(!parseClock("1:75"));
	CHECK(!parseClock("a"));
	const ParsedRanges one = parseRanges("0:34\xE2\x80\x93" "1:23");  // with an en dash
	CHECK(one.error.empty() && one.ranges == (std::vector<TimeRange>{{34000, 83000}}));
	const ParsedRanges many = parseRanges("2:00-, -0:30; 0:20-0:40");
	CHECK(many.ranges == (std::vector<TimeRange>{{0, 40000}, {120000, kToEnd}}));
	CHECK(!parseRanges("1:00").error.empty());
	CHECK(!parseRanges("2:00-1:00").error.empty());
	CHECK(parseRanges("  ").ranges.empty() && parseRanges("  ").error.empty());
}

TEST(an_area_gives_an_even_frame_of_its_own_shape_inside_the_resolution) {
	CHECK(outputSize({1920, 1080}, 0) == (Dimensions{1920, 1080}));
	CHECK(outputSize({1920, 1080}, 1.0) == (Dimensions{1080, 1080}));
	CHECK(outputSize({1920, 1080}, 4.0) == (Dimensions{1920, 480}));
	const Dimensions odd = outputSize({1280, 720}, 1.234);
	CHECK(odd.width % 2 == 0 && odd.height % 2 == 0 && odd.height == 720);
}

TEST(the_command_line_and_the_file_name_are_safe) {
	EncodeSpec spec;
	spec.codec = Codec::Vp9;
	const std::vector<std::string> args = ffmpegArgs(spec, "out.webm");
	CHECK(args.back() == "out.webm");
	CHECK(containerOf(Codec::Vp9) == "webm" && containerOf(Codec::H265) == "mp4");
	CHECK(safeFileName("a<b>:c/d?.") == "a_b__c_d_");
	CHECK(safeFileName("...") == "level");
	CHECK(quoteArg("plain") == "plain");
	CHECK(quoteArg("C:\\my videos\\") == "\"C:\\my videos\\\\\"");
	CHECK(quoteArg("say \"hi\"") == "\"say \\\"hi\\\"\"");
}

TEST(idle_time_is_skipped_and_only_the_kept_pieces_are_shown) {
	const replay::Timeline tl = quietTimeline();
	PlanSpec spec;
	spec.fps = 10;
	spec.speed = 1.0;
	spec.holdEndSeconds = 0;
	FramePlan plan;
	std::string error;
	spec.skipIdle = false;
	CHECK(plan.build(tl, spec, error));
	CHECK(plan.frames() == 621);
	spec.skipIdle = true;
	CHECK(plan.build(tl, spec, error));
	CHECK(plan.frames() < 40);  // 2 s of edits, the minute of nothing shortened to half a second each time
	CHECK(plan.at(0).recordingMs == 0 && plan.at(0).cut);
	CHECK(plan.at(plan.frames() - 1).recordingMs == 62000);

	spec.ranges = {{0, 2000}, {60000, 62000}};
	spec.skipIdle = false;
	CHECK(plan.build(tl, spec, error));
	CHECK(plan.frames() == 41);
	CHECK(plan.at(20).recordingMs == 60000 && plan.at(20).cut);
	std::uint64_t last = 0;
	for (std::uint64_t i = 0; i < plan.frames(); ++i) {
		CHECK(plan.at(i).recordingMs >= last);
		last = plan.at(i).recordingMs;
	}
	spec.ranges = {{100000, kToEnd}};
	CHECK(!plan.build(tl, spec, error) && !error.empty());
}

TEST(fit_to_a_length_chooses_the_speed) {
	PlanSpec spec;
	spec.fps = 30;
	spec.fitSeconds = 2;
	spec.skipIdle = false;
	spec.holdEndSeconds = 0;
	FramePlan plan;
	std::string error;
	CHECK(plan.build(quietTimeline(), spec, error));
	CHECK(plan.frames() == 61);
	CHECK(plan.speed() > 30.9 && plan.speed() < 31.1);
}

TEST(ffmpeg_is_looked_for_in_the_users_path_first_and_a_wrong_one_is_not_replaced) {
	const fs::path dir = scratch("find");
	std::ofstream(dir / "ffmpeg.exe") << "x";
	CHECK(findFfmpeg({}, dir, {}, "ffmpeg.exe") == dir / "ffmpeg.exe");
	CHECK(findFfmpeg(dir / "other.exe", dir, {}, "ffmpeg.exe").empty());
	CHECK(findFfmpeg({}, dir / "none", {dir}, "ffmpeg.exe") == dir / "ffmpeg.exe");
}

TEST(the_download_is_used_only_when_it_matches_its_checksum) {
	if (!have("curl") || !have("tar") || !have("sha256sum")) return;
	const fs::path dir = scratch("download"), served = dir / "served";
	fs::create_directories(served / "pack" / "bin");
	std::ofstream(served / "pack" / "bin" / "ffmpeg.exe") << "#!/bin/sh\necho ffmpeg version test\n";  // it has to run
	fs::permissions(served / "pack" / "bin" / "ffmpeg.exe", fs::perms::owner_all);
	const std::string make = "cd '" + served.string() + "' && tar -cf f.zip pack && sha256sum f.zip > f.zip.sha256";
	CHECK(std::system(make.c_str()) == 0);
	DownloadSpec spec;
	spec.url = "file://" + (served / "f.zip").string();
	spec.installDir = dir / "installed";
	spec.tools = systemTools();
	spec.allowFileUrls = true;
	{
		Download d(spec);
		CHECK(waitFor([&] { return d.finished(); }));
		CHECK(d.ok());
		CHECK(fs::exists(d.result()));
	}
	fs::remove_all(spec.installDir);
	std::ofstream(served / "f.zip.sha256") << std::string(64, '0');
	Download bad(spec);
	CHECK(waitFor([&] { return bad.finished(); }));
	CHECK(!bad.ok() && !fs::exists(bad.result()));
}

TEST(frames_piped_to_the_real_ffmpeg_become_a_video_of_that_length) {
	if (!have("ffmpeg") || !have("ffprobe")) return;
	const fs::path dir = scratch("encode");
	EncodeSpec e;
	e.size = {64, 48};
	e.fps = 10;
	e.preset = Preset::Ultrafast;
	ProcessSpec spec;
	spec.program = "ffmpeg";
	spec.args = ffmpegArgs(e, (dir / "out.mp4").string());
	spec.logFile = dir / "ffmpeg.log";
	spec.pipeInput = true;
	std::string error;
	auto encoder = Encoder::start(spec, 3, error);
	CHECK(encoder != nullptr);
	if (!encoder) return;
	for (int i = 0; i < 25; ++i) {
		CHECK(waitFor([&] { return encoder->ready(); }));
		encoder->push(std::vector<std::uint8_t>(64 * 48 * 4, static_cast<std::uint8_t>(i * 10)));
	}
	encoder->finish();
	CHECK(waitFor([&] { return encoder->poll() != Encoder::State::Running; }));
	CHECK(encoder->poll() == Encoder::State::Done);
	const std::string probe = "ffprobe -v error -count_frames -select_streams v -show_entries stream=nb_read_frames,width -of csv=p=0 '" +
		(dir / "out.mp4").string() + "' > '" + (dir / "probe.txt").string() + "'";
	CHECK(std::system(probe.c_str()) == 0);
	CHECK(readTail(dir / "probe.txt", 100).find("64,25") != std::string::npos);
	const std::string colors = "ffprobe -v error -select_streams v -show_entries stream=color_space,color_range -of csv=p=0 '" + (dir / "out.mp4").string() +
		"' > '" + (dir / "colors.txt").string() + "'";
	CHECK(std::system(colors.c_str()) == 0);
	CHECK(readTail(dir / "colors.txt", 100).find("bt709") != std::string::npos);
}

TEST(a_failing_or_cancelled_encoder_says_so_and_never_hangs) {
	if (!have("ffmpeg")) return;
	const fs::path dir = scratch("fail");
	ProcessSpec spec;
	spec.program = "ffmpeg";
	spec.args = {"-hide_banner", "-no-such-option"};
	spec.logFile = dir / "log";
	spec.pipeInput = true;
	std::string error;
	auto bad = Encoder::start(spec, 2, error);
	CHECK(bad != nullptr);
	if (!bad) return;
	bad->push(std::vector<std::uint8_t>(1 << 22, 0));
	CHECK(waitFor([&] { return bad->poll() == Encoder::State::Failed; }));
	CHECK(!bad->logTail().empty());
	EncodeSpec e;
	e.size = {640, 480};
	spec.args = ffmpegArgs(e, (dir / "c.mp4").string());
	auto cancelled = Encoder::start(spec, 2, error);
	CHECK(cancelled != nullptr);
	if (!cancelled) return;
	for (int i = 0; i < 2; ++i) cancelled->push(std::vector<std::uint8_t>(640 * 480 * 4, 0));
	cancelled->cancel();
	CHECK(waitFor([&] { return cancelled->poll() == Encoder::State::Failed; }));
}

namespace {
fs::path script(const fs::path& at, const std::string& body) {
	fs::create_directories(at.parent_path());
	std::ofstream(at) << "#!/bin/sh\n" << body << "\n";
	fs::permissions(at, fs::perms::owner_all);
	return at;
}
}

TEST(a_path_copied_from_explorer_and_a_folder_both_find_ffmpeg) {
	CHECK_EQ(cleanToolPath("  \"C:\\tools\\ffmpeg.exe\"  "), std::string("C:\\tools\\ffmpeg.exe"));
	CHECK_EQ(cleanToolPath("C:\\a b\\ffmpeg.exe\r\n"), std::string("C:\\a b\\ffmpeg.exe"));
	const fs::path dir = scratch("resolve");
	const fs::path exe = script(dir / "ffmpeg-7" / "bin" / "ffmpeg.exe", "echo ffmpeg version x");
	CHECK(resolveToolPath(dir / "ffmpeg-7", "ffmpeg.exe") == exe);
	CHECK(resolveToolPath(dir / "ffmpeg-7" / "bin", "ffmpeg.exe") == exe);
	CHECK(resolveToolPath(exe, "ffmpeg.exe") == exe);
	CHECK(resolveToolPath(dir / "nothing", "ffmpeg.exe").empty());
}

TEST(only_an_ffmpeg_that_answers_version_counts) {
	const fs::path dir = scratch("check"), log = dir / "check.log";
	const ToolCheck good = checkFfmpeg(script(dir / "good", "echo 'ffmpeg version 7.1 built'"), log);
	CHECK(good.ok);
	CHECK(good.version.rfind("ffmpeg version 7.1", 0) == 0);
	const ToolCheck failing = checkFfmpeg(script(dir / "failing", "echo boom; exit 3"), log);
	CHECK(!failing.ok);
	CHECK(failing.error.find("3") != std::string::npos);
	CHECK(!checkFfmpeg(script(dir / "other", "echo hello"), log).ok);
	CHECK(!checkFfmpeg(script(dir / "slow", "exec sleep 30"), log, 0.3).ok);
	CHECK(!checkFfmpeg(dir / "missing", log).ok);
}

TEST(the_search_skips_a_broken_ffmpeg_and_a_wrong_custom_one_is_reported_not_replaced) {
	const fs::path dir = scratch("locate");
	const fs::path broken = script(dir / "a" / "ffmpeg.exe", "exit 1");
	const fs::path good = script(dir / "b" / "ffmpeg.exe", "echo ffmpeg version 6");
	LocateSpec spec;
	spec.logFile = dir / "locate.log";
	spec.places = {{dir / "none" / "ffmpeg.exe", "nowhere"}, {broken, "the mod's folder"}, {good, "PATH"}};
	const Located found = locateFfmpeg(spec);
	CHECK(found.path == good);
	CHECK_EQ(found.where, std::string("PATH"));
	CHECK_EQ(found.tried, 2);
	spec.custom = dir / "typo" / "ffmpeg.exe";
	const Located wrong = locateFfmpeg(spec);
	CHECK(wrong.path.empty());
	CHECK(wrong.problem.find("typo") != std::string::npos);
	spec.custom = broken;
	CHECK(locateFfmpeg(spec).path.empty());
	CHECK(locateFfmpeg(spec).problem.find("does not run") != std::string::npos);
	spec.custom = dir / "b";  // a folder
	CHECK(locateFfmpeg(spec).path == good);
	Locator async(spec);
	CHECK(waitFor([&] { return async.finished(); }));
	CHECK(async.result().path == good);
	if (have("ffmpeg")) {  // and the real one on this machine
		LocateSpec real;
		real.logFile = dir / "real.log";
		for (const fs::path& d : searchPathDirs()) real.places.push_back({d / "ffmpeg", "PATH"});
		const Located r = locateFfmpeg(real);
		CHECK(!r.path.empty());
		CHECK(r.version.rfind("ffmpeg version", 0) == 0);
	}
}

TEST(a_download_whose_program_does_not_run_fails_and_says_so) {
	if (!have("curl") || !have("tar") || !have("sha256sum")) return;
	const fs::path dir = scratch("download-broken"), served = dir / "served";
	script(served / "pack" / "bin" / "ffmpeg.exe", "exit 9");
	const std::string make = "cd '" + served.string() + "' && tar -cf f.zip pack && sha256sum f.zip > f.zip.sha256";
	CHECK(std::system(make.c_str()) == 0);
	DownloadSpec spec;
	spec.url = "file://" + (served / "f.zip").string();
	spec.installDir = dir / "installed \xc3\xbc";  // a folder name outside plain ASCII
	spec.tools = systemTools();
	spec.allowFileUrls = true;
	Download d(spec);
	CHECK(waitFor([&] { return d.finished(); }));
	CHECK(!d.ok());
	CHECK(d.message().find("does not run") != std::string::npos);
	CHECK(!fs::exists(d.result()));
}

TEST(the_windows_install_folders_cover_the_common_installers) {
	const EnvFn env = [](const char* name) -> std::string {
		const std::string n = name;
		if (n == "SystemDrive") return "C:";
		if (n == "ProgramFiles") return "C:/Program Files";
		if (n == "LOCALAPPDATA") return "C:/Users/a/AppData/Local";
		if (n == "ProgramData") return "C:/ProgramData";
		if (n == "USERPROFILE") return "C:/Users/a";
		return "";
	};
	const std::vector<fs::path> dirs = windowsFfmpegDirs(env);
	for (const char* want : {"C:/ffmpeg/bin", "C:/Program Files/ffmpeg/bin", "C:/Users/a/AppData/Local/Microsoft/WinGet/Links",
			"C:/ProgramData/chocolatey/bin", "C:/Users/a/scoop/shims"}) {
		bool found = false;
		for (const fs::path& d : dirs) found = found || d == fs::path(want);
		CHECK(found);
	}
}

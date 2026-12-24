// Finding FFmpeg, and fetching it with curl when there is none. No GD headers.
//
// The download is a zip over HTTPS with a ".sha256" file next to it; the zip is used only when the two agree. curl and tar
// are the ones Windows ships (10 and later).
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ltl::video {

struct Tools {
	std::filesystem::path curl, tar;
};
Tools systemTools();
std::vector<std::filesystem::path> searchPathDirs();  // the folders of PATH

// The first that exists: the user's own file, the downloaded one, one in `searchDirs`. Empty when there is none. A custom
// path that does not exist is NOT replaced by another program: the answer is empty.
std::filesystem::path findFfmpeg(const std::filesystem::path& custom, const std::filesystem::path& installDir,
                                 const std::vector<std::filesystem::path>& searchDirs, const std::string& exeName);

// ---- finding an FFmpeg that actually runs

// A path as a person typed or picked it: spaces around it and the quotes of Explorer's "Copy as path" removed.
std::string cleanToolPath(std::string_view text);
// A chosen file as it is; a chosen folder is searched for `exeName` in it and in its bin folder. Empty when neither.
std::filesystem::path resolveToolPath(const std::filesystem::path& chosen, const std::string& exeName);
// The value of an environment variable as UTF-8 (empty when unset).
using EnvFn = std::function<std::string(const char*)>;
std::string environmentUtf8(const char* name);
// The folders where installers and package managers put ffmpeg.exe on Windows (whether they exist or not).
std::vector<std::filesystem::path> windowsFfmpegDirs(const EnvFn& env);

struct ToolCheck {
	bool ok = false;
	std::string version;  // the first line of `-version`
	std::string error;    // why it is not ok
};
// Runs `exe -hide_banner -version` (its output goes to `logFile`). `cancel` may stop it early.
ToolCheck checkFfmpeg(const std::filesystem::path& exe, const std::filesystem::path& logFile, double timeoutSec = 15.0,
                      const std::atomic<bool>* cancel = nullptr);

struct LocatePlace {
	std::filesystem::path file;
	std::string where;  // for the player: "downloaded by the mod", "PATH", ...
};
struct LocateSpec {
	std::filesystem::path custom;     // the player's own choice; when set, nothing else is looked at
	std::vector<LocatePlace> places;  // otherwise these, in order
	std::string exeName = "ffmpeg.exe";
	std::filesystem::path logFile;
	double timeoutSec = 15.0;
};
struct Located {
	std::filesystem::path path;  // empty: no FFmpeg that runs
	std::string where, version;
	std::string problem;         // when path is empty: what to tell the player
	int tried = 0;               // files that exist and were run
};
Located locateFfmpeg(const LocateSpec& spec, const std::atomic<bool>* cancel = nullptr);

class Locator {  // locateFfmpeg on a thread of its own
public:
	explicit Locator(LocateSpec spec);
	~Locator();  // cancels and waits
	bool finished() const { return finished_; }
	const Located& result() const { return result_; }  // once finished()

private:
	std::atomic<bool> cancelled_{false}, finished_{false};
	Located result_;
	std::thread thread_;
};

struct DownloadSpec {
	std::string url;
	std::filesystem::path installDir;
	Tools tools;
	std::string exeName = "ffmpeg.exe";
	bool allowFileUrls = false;  // tests only
};

class Download {
public:
	explicit Download(DownloadSpec spec);
	~Download();  // cancels and waits

	void cancel() { cancelled_ = true; }
	bool finished() const { return finished_; }
	bool ok() const { return ok_; }
	std::string message() const;                    // the step under way, or what went wrong
	std::uint64_t bytes() const;                    // how much of the zip has arrived
	std::uint64_t total() const { return total_; }  // the zip's size as the server states it; 0: unknown
	std::filesystem::path result() const { return spec_.installDir / spec_.exeName; }

private:
	void run();
	bool fetch(const std::string& url, const std::filesystem::path& to);
	bool runTool(const std::filesystem::path& program, std::vector<std::string> args, bool report = true);
	void askSize();
	void say(std::string text);

	DownloadSpec spec_;
	std::atomic<bool> cancelled_{false}, finished_{false}, ok_{false};
	std::atomic<std::uint64_t> total_{0};
	mutable std::mutex lock_;
	std::string message_;
	std::thread thread_;
};

} // namespace ltl::video

// Finding FFmpeg, and fetching it with curl when there is none. No GD headers.
//
// The download is a zip over HTTPS with a ".sha256" file next to it; the zip is used only when the two agree. curl and tar
// are the ones Windows ships (10 and later).
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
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
	std::filesystem::path result() const { return spec_.installDir / spec_.exeName; }

private:
	void run();
	bool fetch(const std::string& url, const std::filesystem::path& to);
	bool runTool(const std::filesystem::path& program, std::vector<std::string> args);
	void say(std::string text);

	DownloadSpec spec_;
	std::atomic<bool> cancelled_{false}, finished_{false}, ok_{false};
	mutable std::mutex lock_;
	std::string message_;
	std::thread thread_;
};

} // namespace ltl::video

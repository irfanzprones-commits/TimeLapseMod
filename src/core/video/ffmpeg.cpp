#include "core/video/ffmpeg.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include "core/store/sha256.hpp"
#include "core/video/process.hpp"

namespace fs = std::filesystem;

namespace ltl::video {

namespace {

bool isFile(const fs::path& p) {
	std::error_code ec;
	return !p.empty() && fs::is_regular_file(p, ec);
}

std::string utf8(const fs::path& p) { return std::string(reinterpret_cast<const char*>(p.u8string().c_str())); }

std::string hashOfFile(const fs::path& file) {
	std::ifstream in(file, std::ios::binary);
	if (!in) return {};
	store::Sha256 sha;
	std::vector<Byte> block(1 << 16);
	while (in) {
		in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(block.size()));
		sha.update(ByteSpan(block.data(), static_cast<std::size_t>(in.gcount())));
	}
	std::string out;
	for (const Byte b : sha.finish()) {
		out.push_back("0123456789abcdef"[static_cast<unsigned>(b) >> 4]);
		out.push_back("0123456789abcdef"[static_cast<unsigned>(b) & 15]);
	}
	return out;
}

// the first 64 hex digits of a ".sha256" file
std::string statedHash(const fs::path& file) {
	std::string out;
	for (const char c : readTail(file, 4096)) {
		if (std::isxdigit(static_cast<unsigned char>(c))) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
		else if (!out.empty()) break;
	}
	return out.size() == 64 ? out : std::string();
}

} // namespace

Tools systemTools() {
#ifdef _WIN32
	const char* root = std::getenv("SystemRoot");
	const fs::path system = fs::path(root ? root : "C:\\Windows") / "System32";
	return {system / "curl.exe", system / "tar.exe"};
#else
	return {"curl", "tar"};
#endif
}

std::vector<fs::path> searchPathDirs() {
	std::vector<fs::path> out;
	const char* path = std::getenv("PATH");
	if (!path) return out;
#ifdef _WIN32
	constexpr char separator = ';';
#else
	constexpr char separator = ':';
#endif
	std::string_view rest = path;
	while (!rest.empty()) {
		const std::size_t at = rest.find(separator);
		if (at != 0) out.emplace_back(std::string(rest.substr(0, at)));
		if (at == std::string_view::npos) break;
		rest.remove_prefix(at + 1);
	}
	return out;
}

fs::path findFfmpeg(const fs::path& custom, const fs::path& installDir, const std::vector<fs::path>& searchDirs, const std::string& exeName) {
	if (!custom.empty()) return isFile(custom) ? custom : fs::path();
	if (isFile(installDir / exeName)) return installDir / exeName;
	for (const fs::path& dir : searchDirs)
		if (isFile(dir / exeName)) return dir / exeName;
	return {};
}

Download::Download(DownloadSpec spec) : spec_(std::move(spec)), thread_([this] { run(); }) {}

Download::~Download() {
	cancel();
	if (thread_.joinable()) thread_.join();
}

std::string Download::message() const {
	std::lock_guard guard(lock_);
	return message_;
}

void Download::say(std::string text) {
	std::lock_guard guard(lock_);
	message_ = std::move(text);
}

std::uint64_t Download::bytes() const {
	std::error_code ec;
	const auto n = fs::file_size(spec_.installDir / "ffmpeg.zip", ec);
	return ec ? 0 : static_cast<std::uint64_t>(n);
}

bool Download::runTool(const fs::path& program, std::vector<std::string> args) {
	ProcessSpec p;
	p.program = program;
	p.args = std::move(args);
	p.logFile = spec_.installDir / "download.log";
	std::string error;
	const auto process = Process::start(p, error);
	if (!process) {
		say(error);
		return false;
	}
	while (!cancelled_) {
		if (const auto code = process->poll()) {
			if (*code == 0) return true;
			say("Failed: " + readTail(p.logFile, 200));
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	say("Cancelled");
	return false;
}

bool Download::fetch(const std::string& url, const fs::path& to) {
	std::vector<std::string> args = {"--location", "--fail", "--silent", "--show-error", "--retry", "2", "--connect-timeout", "20"};
	if (!spec_.allowFileUrls) args.insert(args.end(), {"--proto", "=https", "--proto-redir", "=https"});
	args.insert(args.end(), {"--output", utf8(to), url});
	return runTool(spec_.tools.curl, std::move(args));
}

void Download::run() {
	const fs::path zip = spec_.installDir / "ffmpeg.zip", sum = spec_.installDir / "ffmpeg.zip.sha256", unpack = spec_.installDir / "unpack";
	const auto work = [&]() -> bool {
		std::error_code ec;
		fs::create_directories(spec_.installDir, ec);
		fs::remove(zip, ec);
		say("Fetching the checksum");
		if (!fetch(spec_.url + ".sha256", sum)) return false;
		const std::string expected = statedHash(sum);
		if (expected.empty()) {
			say("The checksum file is not a SHA-256");
			return false;
		}
		say("Downloading FFmpeg");
		if (!fetch(spec_.url, zip)) return false;
		say("Checking the download");
		if (hashOfFile(zip) != expected) {
			say("The download does not match its checksum - try again");
			return false;
		}
		say("Unpacking");
		fs::remove_all(unpack, ec);
		fs::create_directories(unpack, ec);
		if (!runTool(spec_.tools.tar, {"-xf", utf8(zip), "-C", utf8(unpack)})) return false;
		for (fs::recursive_directory_iterator it(unpack, ec), end; !ec && it != end; it.increment(ec)) {
			if (utf8(it->path().filename()) != spec_.exeName || !it->is_regular_file(ec)) continue;
			fs::remove(result(), ec);
			fs::rename(it->path(), result(), ec);
			if (ec) break;
			say("FFmpeg is ready");
			return true;
		}
		say("The download holds no " + spec_.exeName);
		return false;
	};
	ok_ = work();
	std::error_code ec;
	fs::remove(zip, ec);
	fs::remove(sum, ec);
	fs::remove_all(unpack, ec);
	finished_ = true;
}

} // namespace ltl::video

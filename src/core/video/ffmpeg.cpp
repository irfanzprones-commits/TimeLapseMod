#include "core/video/ffmpeg.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <thread>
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

namespace {
fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size())); }
}

std::string environmentUtf8(const char* name) {
#ifdef _WIN32
	const std::wstring wide(name, name + std::char_traits<char>::length(name));
	const wchar_t* v = _wgetenv(wide.c_str());
	if (!v) return {};
	const std::u8string u = fs::path(v).u8string();
	return std::string(reinterpret_cast<const char*>(u.data()), u.size());
#else
	const char* v = std::getenv(name);
	return v ? std::string(v) : std::string();
#endif
}

std::string cleanToolPath(std::string_view text) {
	const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
	while (!text.empty() && blank(text.front())) text.remove_prefix(1);
	while (!text.empty() && blank(text.back())) text.remove_suffix(1);
	if (text.size() >= 2 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
	return std::string(text);
}

fs::path resolveToolPath(const fs::path& chosen, const std::string& exeName) {
	std::error_code ec;
	if (chosen.empty()) return {};
	if (isFile(chosen)) return chosen;
	if (!fs::is_directory(chosen, ec)) return {};
	for (const fs::path& candidate : {chosen / exeName, chosen / "bin" / exeName})
		if (isFile(candidate)) return candidate;
	return {};
}

std::vector<fs::path> windowsFfmpegDirs(const EnvFn& env) {
	std::vector<fs::path> out;
	const auto add = [&](const std::string& base, const char* rest) {
		if (!base.empty()) out.push_back(fromUtf8(base + "/" + rest));
	};
	std::string drive = env("SystemDrive");
	if (drive.empty()) drive = "C:";
	add(drive, "ffmpeg/bin");  // (a string join: fs::path("C:") / "ffmpeg" would be relative to the drive's current folder)
	add(drive, "ffmpeg");
	add(env("ProgramFiles"), "ffmpeg/bin");
	add(env("ProgramFiles(x86)"), "ffmpeg/bin");
	const std::string local = env("LOCALAPPDATA"), user = env("USERPROFILE");
	add(local, "Microsoft/WinGet/Links");
	add(env("ProgramData"), "chocolatey/bin");
	add(user, "scoop/shims");
	add(user, "ffmpeg/bin");
	add(user, "Downloads/ffmpeg/bin");
	// WinGet keeps the real files in a folder per package and version
	std::error_code ec;
	if (!local.empty()) {
		for (fs::directory_iterator pkg(fromUtf8(local + "/Microsoft/WinGet/Packages"), ec), end; !ec && pkg != end; pkg.increment(ec)) {
			const std::string name = utf8(pkg->path().filename());
			if (name.rfind("Gyan.FFmpeg", 0) != 0 && name.rfind("BtbN.FFmpeg", 0) != 0) continue;
			std::error_code inner;
			for (fs::directory_iterator v(pkg->path(), inner), vend; !inner && v != vend; v.increment(inner)) out.push_back(v->path() / "bin");
		}
	}
	return out;
}

ToolCheck checkFfmpeg(const fs::path& exe, const fs::path& logFile, double timeoutSec, const std::atomic<bool>* cancel) {
	ToolCheck out;
	std::error_code ec;
	if (!logFile.empty()) fs::create_directories(logFile.parent_path(), ec);
	ProcessSpec p;
	p.program = exe;
	p.args = {"-hide_banner", "-version"};
	p.logFile = logFile;
	std::string error;
	const auto process = Process::start(p, error);
	if (!process) {
		out.error = error;
		if (error.find("225") != std::string::npos) out.error += " - blocked by antivirus";
		return out;
	}
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(timeoutSec));
	std::optional<int> code;
	while (!(code = process->poll())) {
		if ((cancel && *cancel) || std::chrono::steady_clock::now() > deadline) {
			process->kill();
			out.error = cancel && *cancel ? "cancelled" : "did not answer in time";
			return out;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	std::ifstream in(logFile);
	std::string first;
	std::getline(in, first);
	while (!first.empty() && (first.back() == '\r' || first.back() == ' ')) first.pop_back();
	if (*code != 0) out.error = "it stops with code " + std::to_string(*code) + (first.empty() ? std::string() : ": " + first);
	else if (first.rfind("ffmpeg version", 0) != 0) out.error = "it is not FFmpeg";
	else {
		out.ok = true;
		out.version = first;
	}
	return out;
}

Located locateFfmpeg(const LocateSpec& spec, const std::atomic<bool>* cancel) {
	Located out;
	if (!spec.custom.empty()) {
		const fs::path file = resolveToolPath(spec.custom, spec.exeName);
		if (file.empty()) {
			out.problem = "No " + spec.exeName + " at " + utf8(spec.custom);
			return out;
		}
		const ToolCheck c = checkFfmpeg(file, spec.logFile, spec.timeoutSec, cancel);
		out.tried = 1;
		if (!c.ok) {
			out.problem = "The chosen FFmpeg does not run: " + c.error;
			return out;
		}
		out.path = file;
		out.where = "your choice";
		out.version = c.version;
		return out;
	}
	std::string firstError;
	std::vector<fs::path> seen;
	for (const LocatePlace& place : spec.places) {
		if (cancel && *cancel) break;
		if (!isFile(place.file) || std::find(seen.begin(), seen.end(), place.file) != seen.end()) continue;
		seen.push_back(place.file);
		++out.tried;
		const ToolCheck c = checkFfmpeg(place.file, spec.logFile, spec.timeoutSec, cancel);
		if (c.ok) {
			out.path = place.file;
			out.where = place.where;
			out.version = c.version;
			return out;
		}
		if (firstError.empty()) firstError = utf8(place.file) + ": " + c.error;
	}
	out.problem = out.tried == 0 ? "FFmpeg was not found - press Download, or Browse to your ffmpeg.exe"
								 : "Found FFmpeg, but it does not run (" + firstError + ")";
	return out;
}

Locator::Locator(LocateSpec spec) : thread_([this, spec = std::move(spec)] {
		result_ = locateFfmpeg(spec, &cancelled_);
		finished_ = true;
	}) {}

Locator::~Locator() {
	cancelled_ = true;
	if (thread_.joinable()) thread_.join();
}

std::vector<fs::path> searchPathDirs() {
	std::vector<fs::path> out;
	const std::string path = environmentUtf8("PATH");
#ifdef _WIN32
	constexpr char separator = ';';
#else
	constexpr char separator = ':';
#endif
	std::string_view rest = path;
	while (!rest.empty()) {
		const std::size_t at = rest.find(separator);
		const std::string entry = cleanToolPath(rest.substr(0, at));  // (some installers quote their folder)
		if (!entry.empty()) out.push_back(fromUtf8(entry));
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

bool Download::runTool(const fs::path& program, std::vector<std::string> args, bool report) {
	ProcessSpec p;
	p.program = program;
	p.args = std::move(args);
	p.logFile = spec_.installDir / "download.log";
	// The tools get plain file names and run inside the install folder: Windows' curl reads its arguments in the old
	// code page, so a user name outside it would turn the paths into nonsense.
	p.workingDir = spec_.installDir;
	std::string error;
	const auto process = Process::start(p, error);
	if (!process) {
		if (report) say(error);
		return false;
	}
	while (!cancelled_) {
		if (const auto code = process->poll()) {
			if (*code == 0) return true;
			if (report) say("Failed: " + readTail(p.logFile, 200));
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	process->kill();
	say("Cancelled");
	return false;
}

// The size the server states for the zip (for a percentage). Failing only means no percentage.
void Download::askSize() {
	std::vector<std::string> args = {"--head", "--location", "--fail", "--silent", "--max-time", "20"};
	if (!spec_.allowFileUrls) args.insert(args.end(), {"--proto", "=https", "--proto-redir", "=https"});
	args.insert(args.end(), {"--output", "head.txt", spec_.url});
	if (!runTool(spec_.tools.curl, std::move(args), false)) return;
	std::ifstream in(spec_.installDir / "head.txt");
	std::string line;
	std::uint64_t size = 0;
	while (std::getline(in, line)) {
		std::string lower;
		for (const char c : line) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
		if (lower.rfind("content-length:", 0) == 0) size = std::strtoull(lower.c_str() + 15, nullptr, 10);  // the last answer's counts
	}
	total_ = size;
}

bool Download::fetch(const std::string& url, const fs::path& to) {
	std::vector<std::string> args = {"--location", "--fail", "--silent", "--show-error", "--retry", "2", "--connect-timeout", "20",
		"--speed-limit", "1024", "--speed-time", "45"};  // a connection that stalls is an error, not a wait for ever
	if (!spec_.allowFileUrls) args.insert(args.end(), {"--proto", "=https", "--proto-redir", "=https"});
	args.insert(args.end(), {"--output", utf8(to.filename()), url});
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
		askSize();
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
		if (!runTool(spec_.tools.tar, {"-xf", utf8(zip.filename()), "-C", utf8(unpack.filename())})) return false;
		for (fs::recursive_directory_iterator it(unpack, ec), end; !ec && it != end; it.increment(ec)) {
			if (utf8(it->path().filename()) != spec_.exeName || !it->is_regular_file(ec)) continue;
			const fs::path found = it->path();
			fs::remove(result(), ec);
			fs::rename(found, result(), ec);
			if (ec) fs::copy_file(found, result(), fs::copy_options::overwrite_existing, ec);
			if (ec) {
				say("Could not save " + spec_.exeName + " (" + ec.message() + ")");
				return false;
			}
			say("Testing FFmpeg");
			const ToolCheck check = checkFfmpeg(result(), spec_.installDir / "download.log", 30.0, &cancelled_);
			if (!check.ok) {
				say("The downloaded FFmpeg does not run: " + check.error);
				fs::remove(result(), ec);
				return false;
			}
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
	fs::remove(spec_.installDir / "head.txt", ec);
	fs::remove_all(unpack, ec);
	finished_ = true;
}

} // namespace ltl::video

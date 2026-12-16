#include "core/store/directory.hpp"

#include <algorithm>
#include <chrono>
#include <system_error>

namespace ltl::store {

bool isPlainFileName(std::string_view name) {
	if (name.empty() || name == "." || name == "..") return false;
	for (char c : name)
		if (c == '/' || c == '\\' || c == ':' || c == '\0') return false;
	return true;
}

namespace {

std::int64_t toUnixMs(std::filesystem::file_time_type t) {
	// file_clock and system_clock have different epochs; compare "now" on both to translate (accurate to a few ms,
	// which is plenty: the value only orders recordings and labels their age).
	using namespace std::chrono;
	const auto sysNow = system_clock::now();
	const auto fileNow = std::filesystem::file_time_type::clock::now();
	const auto sys = sysNow + duration_cast<system_clock::duration>(t - fileNow);
	return static_cast<std::int64_t>(duration_cast<milliseconds>(sys.time_since_epoch()).count());
}

bool asciiOnly(const std::filesystem::path& p, std::string& out) {
	out.clear();
	const auto& native = p.native();
	for (auto ch : native) {
		const auto v = static_cast<unsigned long>(ch);
		if (v == 0 || v >= 128) return false;
		out.push_back(static_cast<char>(v));
	}
	return true;
}

} // namespace

Result<void> StdDirectory::ensureExists() {
	std::error_code ec;
	std::filesystem::create_directories(dir_, ec);
	if (ec) return fail(ErrorCode::Io, "cannot create the recordings folder: " + ec.message());
	return {};
}

Result<std::vector<std::string>> StdDirectory::list(std::string_view extension) {
	std::error_code ec;
	std::vector<std::string> names;
	if (!std::filesystem::exists(dir_, ec)) return names;  // nothing recorded yet
	std::filesystem::directory_iterator it(dir_, ec);
	if (ec) return fail(ErrorCode::Io, "cannot read the recordings folder: " + ec.message());
	for (const std::filesystem::directory_iterator end; it != end; it.increment(ec)) {
		if (ec) return fail(ErrorCode::Io, "cannot read the recordings folder: " + ec.message());
		std::error_code ec2;
		if (!it->is_regular_file(ec2) || ec2) continue;
		std::string name;
		if (!asciiOnly(it->path().filename(), name)) continue;
		if (name.size() < extension.size() || name.compare(name.size() - extension.size(), extension.size(), extension) != 0) continue;
		names.push_back(std::move(name));
	}
	std::sort(names.begin(), names.end());
	return names;
}

Result<FileStat> StdDirectory::stat(const std::string& name) {
	if (!isPlainFileName(name)) return fail(ErrorCode::InvalidArgument, "not a plain file name");
	std::error_code ec;
	const auto p = dir_ / name;
	FileStat st;
	st.size = static_cast<std::uint64_t>(std::filesystem::file_size(p, ec));
	if (ec) return fail(ErrorCode::Io, "cannot get the size of " + name + ": " + ec.message());
	const auto t = std::filesystem::last_write_time(p, ec);
	if (ec) return fail(ErrorCode::Io, "cannot get the time of " + name + ": " + ec.message());
	st.mtimeUnixMs = toUnixMs(t);
	return st;
}

bool StdDirectory::exists(const std::string& name) {
	if (!isPlainFileName(name)) return false;
	std::error_code ec;
	return std::filesystem::exists(dir_ / name, ec) && !ec;
}

Result<std::unique_ptr<gdtl::IFile>> StdDirectory::open(const std::string& name, OpenMode mode) {
	if (!isPlainFileName(name)) return fail(ErrorCode::InvalidArgument, "not a plain file name");
	const auto p = dir_ / name;
	if (mode == OpenMode::CreateNew && exists(name)) return fail(ErrorCode::InvalidState, "the file already exists: " + name);
	const auto smode = mode == OpenMode::ReadOnly ? gdtl::StdFile::Mode::ReadOnly
		: mode == OpenMode::ReadWrite ? gdtl::StdFile::Mode::ReadWrite : gdtl::StdFile::Mode::CreateTruncate;
	LTL_ASSIGN(auto f, gdtl::StdFile::open(p, smode));
	return std::unique_ptr<gdtl::IFile>(std::move(f));
}

Result<void> StdDirectory::remove(const std::string& name) {
	if (!isPlainFileName(name)) return fail(ErrorCode::InvalidArgument, "not a plain file name");
	std::error_code ec;
	if (!std::filesystem::remove(dir_ / name, ec) || ec) return fail(ErrorCode::Io, "cannot delete " + name + (ec ? ": " + ec.message() : ""));
	return {};
}

} // namespace ltl::store

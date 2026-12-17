#include "core/gdtl/io.hpp"
#include <algorithm>
#include <system_error>

namespace ltl::gdtl {

// ---- MemoryFile ---------------------------------------------------------------------------------
Result<void> MemoryFile::readAt(std::uint64_t offset, std::span<Byte> out) {
	const std::uint64_t size = s_->data.size();
	if (offset > size || out.size() > size - offset) return fail(ErrorCode::Truncated, "read past the end of the file", offset);
	std::copy_n(s_->data.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
	return {};
}

Result<void> MemoryFile::writeAt(std::uint64_t offset, ByteSpan data) {
	std::size_t n = data.size();
	bool torn = false;
	if (s_->writeBudget) {
		if (*s_->writeBudget < n) { n = static_cast<std::size_t>(*s_->writeBudget); torn = true; }
		*s_->writeBudget -= n;
	}
	if (n != 0) {
		if (offset > s_->data.size()) s_->data.resize(static_cast<std::size_t>(offset), Byte{0});
		const std::size_t end = static_cast<std::size_t>(offset) + n;
		if (end > s_->data.size()) s_->data.resize(end);
		std::copy_n(data.begin(), n, s_->data.begin() + static_cast<std::ptrdiff_t>(offset));
	}
	if (torn) return fail(ErrorCode::Io, "injected write failure (torn write)", offset);
	return {};
}

Result<void> MemoryFile::truncate(std::uint64_t newSize) {
	s_->data.resize(static_cast<std::size_t>(newSize), Byte{0});
	if (s_->syncedSize > newSize) s_->syncedSize = newSize;
	return {};
}

Result<void> MemoryFile::flush() {
	if (s_->failFlush) return fail(ErrorCode::Io, "injected flush failure");
	return {};
}

Result<void> MemoryFile::sync() {
	LTL_TRY(flush());
	s_->syncedSize = s_->data.size();
	++s_->syncCount;
	return {};
}

// ---- StdFile ------------------------------------------------------------------------------------
Result<std::unique_ptr<StdFile>> StdFile::open(const std::filesystem::path& path, Mode mode) {
	std::unique_ptr<StdFile> f(new StdFile(path, mode));
	std::ios::openmode om = std::ios::binary | std::ios::in;
	if (mode != Mode::ReadOnly) om |= std::ios::out;
	if (mode == Mode::CreateTruncate) om |= std::ios::trunc;
	f->f_.open(path, om);
	if (!f->f_.is_open()) return fail(ErrorCode::Io, "cannot open the file");
	return f;
}

Result<void> StdFile::reopen() {
	std::ios::openmode om = std::ios::binary | std::ios::in;
	if (mode_ != Mode::ReadOnly) om |= std::ios::out;
	f_.open(path_, om);  // never trunc here: the file already exists
	if (!f_.is_open()) return fail(ErrorCode::Io, "cannot reopen the file");
	return {};
}

Result<std::uint64_t> StdFile::size() {
	f_.clear();
	f_.seekg(0, std::ios::end);
	const auto pos = f_.tellg();
	if (pos < 0 || !f_) return fail(ErrorCode::Io, "cannot determine file size");
	return static_cast<std::uint64_t>(pos);
}

Result<void> StdFile::readAt(std::uint64_t offset, std::span<Byte> out) {
	f_.clear();
	f_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
	if (!f_) return fail(ErrorCode::Io, "seek failed", offset);
	f_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
	if (static_cast<std::size_t>(f_.gcount()) != out.size()) {
		f_.clear();
		return fail(ErrorCode::Truncated, "read past the end of the file", offset);
	}
	return {};
}

Result<void> StdFile::writeAt(std::uint64_t offset, ByteSpan data) {
	if (mode_ == Mode::ReadOnly) return fail(ErrorCode::InvalidState, "file opened read-only");
	f_.clear();
	f_.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
	if (!f_) return fail(ErrorCode::Io, "seek failed", offset);
	f_.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
	if (!f_) { f_.clear(); return fail(ErrorCode::Io, "write failed", offset); }
	return {};
}

Result<void> StdFile::truncate(std::uint64_t newSize) {
	if (mode_ == Mode::ReadOnly) return fail(ErrorCode::InvalidState, "file opened read-only");
	f_.flush();
	f_.close();
	std::error_code ec;
	std::filesystem::resize_file(path_, newSize, ec);
	if (ec) { (void)reopen(); return fail(ErrorCode::Io, "resize_file failed: " + ec.message()); }
	return reopen();
}

Result<void> StdFile::flush() {
	f_.flush();
	if (!f_) { f_.clear(); return fail(ErrorCode::Io, "flush failed"); }
	return {};
}

Result<void> StdFile::sync() {
	LTL_TRY(flush());
	if (mode_ == Mode::ReadOnly) return {};
	return syncFileByPath(path_);
}

} // namespace ltl::gdtl

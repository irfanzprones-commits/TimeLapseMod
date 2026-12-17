// Pure logic: the tiny file interface the writer/reader use, so the format code can be tested
// against memory (including injected write failures) and run against real files. No GD headers.
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include "core/bytes.hpp"
#include "core/result.hpp"

namespace ltl::gdtl {

class IFile {
public:
	virtual ~IFile() = default;
	virtual Result<std::uint64_t> size() = 0;
	// Reads exactly out.size() bytes or fails (Truncated if the file is too short).
	virtual Result<void> readAt(std::uint64_t offset, std::span<Byte> out) = 0;
	// Writes at `offset`, extending the file if needed (a gap is zero-filled).
	virtual Result<void> writeAt(std::uint64_t offset, ByteSpan data) = 0;
	virtual Result<void> truncate(std::uint64_t newSize) = 0;
	// Hands everything written so far to the operating system (survives the process dying).
	virtual Result<void> flush() = 0;
	// flush() and then makes the bytes durable on the device (survives the machine losing power). The default
	// is flush(): an implementation without a stronger guarantee keeps the weaker one.
	virtual Result<void> sync() { return flush(); }
};

// Shared state so a test can keep looking at (and damaging) the bytes after handing the file to a Writer.
struct MemoryFileState {
	Bytes data;
	// How many leading bytes were durable at the last sync() (what an operating-system crash leaves behind),
	// and how often sync() was called. Writes after the last sync() are not counted as durable.
	std::uint64_t syncedSize = 0;
	std::uint64_t syncCount = 0;
	// Fault injection: once this many more bytes have been written, a write persists only the bytes
	// that still fit and then fails (a torn write). nullopt = never fail.
	std::optional<std::uint64_t> writeBudget;
	bool failFlush = false;
};

class MemoryFile final : public IFile {
	std::shared_ptr<MemoryFileState> s_;
public:
	MemoryFile() : s_(std::make_shared<MemoryFileState>()) {}
	explicit MemoryFile(std::shared_ptr<MemoryFileState> s) : s_(std::move(s)) {}
	explicit MemoryFile(Bytes initial) : s_(std::make_shared<MemoryFileState>()) { s_->data = std::move(initial); }
	const std::shared_ptr<MemoryFileState>& state() const { return s_; }

	Result<std::uint64_t> size() override { return static_cast<std::uint64_t>(s_->data.size()); }
	Result<void> readAt(std::uint64_t offset, std::span<Byte> out) override;
	Result<void> writeAt(std::uint64_t offset, ByteSpan data) override;
	Result<void> truncate(std::uint64_t newSize) override;
	Result<void> flush() override;
	Result<void> sync() override;
};

// A real file through std::fstream (binary). Paths are std::filesystem::path, so Unicode paths work
// on Windows as long as the caller passes a proper path object.
class StdFile final : public IFile {
public:
	enum class Mode { ReadOnly, ReadWrite, CreateTruncate };
	static Result<std::unique_ptr<StdFile>> open(const std::filesystem::path& path, Mode mode);

	Result<std::uint64_t> size() override;
	Result<void> readAt(std::uint64_t offset, std::span<Byte> out) override;
	Result<void> writeAt(std::uint64_t offset, ByteSpan data) override;
	Result<void> truncate(std::uint64_t newSize) override;
	Result<void> flush() override;
	// flush(), then FlushFileBuffers (Windows) / fsync (elsewhere) through a second handle: the operating
	// system caches the file once, so that makes this handle's bytes durable too.
	Result<void> sync() override;

private:
	StdFile(std::filesystem::path p, Mode m) : path_(std::move(p)), mode_(m) {}
	Result<void> reopen();
	std::filesystem::path path_;
	Mode mode_;
	std::fstream f_;
};

// Makes the data of the file at `path` durable (see StdFile::sync). Platform code lives in io_sync.cpp.
Result<void> syncFileByPath(const std::filesystem::path& path);

} // namespace ltl::gdtl

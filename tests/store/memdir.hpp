// TEST SCAFFOLDING: an in-memory recordings folder with the failure modes of a real disk.
//
// Every file has three levels of content, because that is what a crash can keep:
//   live     what the program that wrote it sees (every write)
//   os       what the operating system holds (up to the last flush())   - survives the PROGRAM dying
//   durable  what is on the device (up to the last sync())             - survives the MACHINE losing power
// crashProcess() throws away what only the program had; powerLoss() also throws away what only the OS cache had.
// Nothing here is part of the mod.
#pragma once
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "core/store/directory.hpp"
#include "harness.hpp"

namespace mem {

using namespace ltl;

struct FileData {
	Bytes live, os, durable;
	std::int64_t mtimeUnixMs = 0;
	std::uint64_t flushes = 0, syncs = 0;
};

class MemoryDirectory;

class TrackedFile final : public gdtl::IFile {
public:
	TrackedFile(MemoryDirectory& dir, std::shared_ptr<FileData> data, bool writable) : dir_(dir), f_(std::move(data)), writable_(writable) {}
	Result<std::uint64_t> size() override { return static_cast<std::uint64_t>(f_->live.size()); }
	Result<void> readAt(std::uint64_t offset, std::span<Byte> out) override;
	Result<void> writeAt(std::uint64_t offset, ByteSpan data) override;
	Result<void> truncate(std::uint64_t newSize) override;
	Result<void> flush() override;
	Result<void> sync() override;

private:
	MemoryDirectory& dir_;
	std::shared_ptr<FileData> f_;
	bool writable_;
};

class MemoryDirectory final : public store::IDirectory {
public:
	std::map<std::string, std::shared_ptr<FileData>> files;
	std::int64_t nowMs = 1'700'000'000'000;  // the wall clock that stamps modification times

	// ---- fault injection ----
	std::set<std::string> lockedForWrite;  // open(ReadWrite) fails: another program holds the file
	std::set<std::string> unreadable;      // open(ReadOnly) fails
	std::set<std::string> undeletable;     // remove fails
	bool failEnsure = false;
	bool failCreate = false;               // open(CreateNew) fails (disk full, no permission)
	bool failList = false;
	bool failWritesToNew = false;          // every write to a file that was created through open(CreateNew) fails

	// ---- what happened (for the tests) ----
	std::uint64_t readOpens = 0, writeOpens = 0, creates = 0, removes = 0;
	std::vector<std::string> removed;
	std::vector<std::string> readOpened;

	Result<void> ensureExists() override {
		if (failEnsure) return fail(ErrorCode::Io, "cannot create the recordings folder (injected)");
		return {};
	}
	Result<std::vector<std::string>> list(std::string_view extension) override {
		if (failList) return fail(ErrorCode::Io, "cannot read the recordings folder (injected)");
		std::vector<std::string> names;
		for (const auto& [name, f] : files) {
			(void)f;
			if (name.size() >= extension.size() && name.compare(name.size() - extension.size(), extension.size(), extension) == 0) names.push_back(name);
		}
		return names;  // std::map keeps them sorted
	}
	Result<store::FileStat> stat(const std::string& name) override {
		const auto it = files.find(name);
		if (it == files.end()) return fail(ErrorCode::Io, "no such file: " + name);
		return store::FileStat{static_cast<std::uint64_t>(it->second->live.size()), it->second->mtimeUnixMs};
	}
	bool exists(const std::string& name) override { return files.count(name) != 0; }
	Result<std::unique_ptr<gdtl::IFile>> open(const std::string& name, store::OpenMode mode) override {
		if (!store::isPlainFileName(name)) return fail(ErrorCode::InvalidArgument, "not a plain file name");
		const auto it = files.find(name);
		switch (mode) {
			case store::OpenMode::ReadOnly:
				if (it == files.end()) return fail(ErrorCode::Io, "no such file: " + name);
				if (unreadable.count(name)) return fail(ErrorCode::Io, "cannot open " + name + " (injected)");
				++readOpens;
				readOpened.push_back(name);
				return std::unique_ptr<gdtl::IFile>(std::make_unique<TrackedFile>(*this, it->second, false));
			case store::OpenMode::ReadWrite:
				if (it == files.end()) return fail(ErrorCode::Io, "no such file: " + name);
				if (lockedForWrite.count(name)) return fail(ErrorCode::Io, "the file is in use by another program: " + name);
				++writeOpens;
				return std::unique_ptr<gdtl::IFile>(std::make_unique<TrackedFile>(*this, it->second, true));
			case store::OpenMode::CreateNew: {
				if (it != files.end()) return fail(ErrorCode::InvalidState, "the file already exists: " + name);
				if (failCreate) return fail(ErrorCode::Io, "cannot create " + name + " (injected)");
				auto data = std::make_shared<FileData>();
				data->mtimeUnixMs = nowMs;
				files[name] = data;
				++creates;
				auto f = std::make_unique<TrackedFile>(*this, data, true);
				if (failWritesToNew) failing_.insert(data.get());
				return std::unique_ptr<gdtl::IFile>(std::move(f));
			}
		}
		return fail(ErrorCode::InvalidArgument, "bad mode");
	}
	Result<void> remove(const std::string& name) override {
		const auto it = files.find(name);
		if (it == files.end()) return fail(ErrorCode::Io, "no such file: " + name);
		if (undeletable.count(name)) return fail(ErrorCode::Io, "cannot delete " + name + " (injected)");
		files.erase(it);
		++removes;
		removed.push_back(name);
		return {};
	}

	// ---- helpers ----
	void put(const std::string& name, Bytes bytes) {
		auto d = std::make_shared<FileData>();
		d->live = d->os = d->durable = std::move(bytes);
		d->mtimeUnixMs = nowMs;
		files[name] = std::move(d);
	}
	void copy(const std::string& from, const std::string& to) {
		auto d = std::make_shared<FileData>(*files.at(from));
		d->mtimeUnixMs = nowMs;
		files[to] = std::move(d);
	}
	void rename(const std::string& from, const std::string& to) {
		files[to] = files.at(from);
		files.erase(from);
	}
	const Bytes& bytes(const std::string& name) const { return files.at(name)->live; }
	std::vector<std::string> names() const {
		std::vector<std::string> v;
		for (const auto& [n, f] : files) { (void)f; v.push_back(n); }
		return v;
	}
	std::size_t count() const { return files.size(); }

	// The program died: whatever it had not handed to the operating system is gone.
	void crashProcess() {
		for (auto& [n, f] : files) { (void)n; f->live = f->os; }
	}
	// The machine lost power: whatever was not on the device is gone too.
	void powerLoss() {
		for (auto& [n, f] : files) { (void)n; f->live = f->os = f->durable; }
	}

	bool failsWrites(const FileData* d) const { return failing_.count(d) != 0; }
	void stopFailingWrites() { failing_.clear(); }
	// From now on every write to this (existing) file fails, as if the disk had filled up behind it.
	void failWritesTo(const std::string& name) { failing_.insert(files.at(name).get()); }

private:
	std::set<const FileData*> failing_;
};

inline Result<void> TrackedFile::readAt(std::uint64_t offset, std::span<Byte> out) {
	const std::uint64_t size = f_->live.size();
	if (offset > size || out.size() > size - offset) return fail(ErrorCode::Truncated, "read past the end of the file", offset);
	if (!out.empty()) std::memcpy(out.data(), f_->live.data() + offset, out.size());
	return {};
}

inline Result<void> TrackedFile::writeAt(std::uint64_t offset, ByteSpan data) {
	if (!writable_) return fail(ErrorCode::Io, "the file was opened read-only");
	if (dir_.failsWrites(f_.get())) return fail(ErrorCode::Io, "cannot write (injected: disk full)", offset);
	if (data.empty()) return {};
	const std::size_t end = static_cast<std::size_t>(offset) + data.size();
	if (end > f_->live.size()) f_->live.resize(end, Byte{0});
	std::memcpy(f_->live.data() + offset, data.data(), data.size());
	f_->mtimeUnixMs = dir_.nowMs;
	return {};
}

inline Result<void> TrackedFile::truncate(std::uint64_t newSize) {
	if (!writable_) return fail(ErrorCode::Io, "the file was opened read-only");
	f_->live.resize(static_cast<std::size_t>(newSize), Byte{0});
	f_->mtimeUnixMs = dir_.nowMs;
	return {};
}

inline Result<void> TrackedFile::flush() {
	if (!writable_) return {};
	if (dir_.failsWrites(f_.get())) return fail(ErrorCode::Io, "cannot flush (injected: disk full)");
	f_->os = f_->live;
	++f_->flushes;
	return {};
}

inline Result<void> TrackedFile::sync() {
	if (!writable_) return {};
	LTL_TRY(flush());
	f_->durable = f_->live;
	++f_->syncs;
	return {};
}

} // namespace mem

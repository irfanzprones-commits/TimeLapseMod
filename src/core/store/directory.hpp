// Pure logic: the recordings folder as an interface, so the storage layer can be tested against memory
// (including crashes) and run against the real disk. No GD headers.
//
// Names are plain file names inside the folder: a name with a path separator or ".." is refused, so nothing
// here can reach outside the recordings folder.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "core/gdtl/io.hpp"
#include "core/result.hpp"

namespace ltl::store {

struct FileStat {
	std::uint64_t size = 0;
	std::int64_t mtimeUnixMs = 0;
};

enum class OpenMode { ReadOnly, ReadWrite, CreateNew };  // CreateNew fails if the name already exists

class IDirectory {
public:
	virtual ~IDirectory() = default;
	virtual Result<void> ensureExists() = 0;
	// Names of the regular files whose name ends with `extension` (for example ".gdtl"), sorted.
	virtual Result<std::vector<std::string>> list(std::string_view extension) = 0;
	virtual Result<FileStat> stat(const std::string& name) = 0;
	virtual bool exists(const std::string& name) = 0;
	virtual Result<std::unique_ptr<gdtl::IFile>> open(const std::string& name, OpenMode mode) = 0;
	virtual Result<void> remove(const std::string& name) = 0;
};

// True for a name that stays inside the folder (no separators, not "." / "..", not empty).
bool isPlainFileName(std::string_view name);

class StdDirectory final : public IDirectory {
public:
	explicit StdDirectory(std::filesystem::path dir) : dir_(std::move(dir)) {}
	Result<void> ensureExists() override;
	// Files whose names are not plain ASCII are ignored (never listed, never touched).
	Result<std::vector<std::string>> list(std::string_view extension) override;
	Result<FileStat> stat(const std::string& name) override;
	bool exists(const std::string& name) override;
	Result<std::unique_ptr<gdtl::IFile>> open(const std::string& name, OpenMode mode) override;
	Result<void> remove(const std::string& name) override;
	const std::filesystem::path& path() const { return dir_; }

private:
	std::filesystem::path dir_;
};

} // namespace ltl::store

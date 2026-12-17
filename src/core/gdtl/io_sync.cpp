// Platform part of StdFile::sync(): make a file's data durable. The only code in src/core that includes an
// operating-system header (and no GD header): it is a few lines, compiled for Windows by the mod and for POSIX
// by the unit tests.
#include "core/gdtl/io.hpp"

#include <string>

#if defined(_WIN32)
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
#else
	#include <fcntl.h>
	#include <unistd.h>
#endif

namespace ltl::gdtl {

Result<void> syncFileByPath(const std::filesystem::path& path) {
#if defined(_WIN32)
	// A second handle to the same file: FlushFileBuffers writes out the file's cache, which every handle shares.
	// Full sharing, so it works while the std::fstream handle is still open.
	const std::wstring wide = path.wstring();  // the native form on Windows
	HANDLE h = CreateFileW(wide.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
		OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return fail(ErrorCode::Io, "sync: cannot open the file (error " + std::to_string(GetLastError()) + ")");
	const BOOL ok = FlushFileBuffers(h);
	const DWORD err = ok ? 0 : GetLastError();
	CloseHandle(h);
	if (!ok) return fail(ErrorCode::Io, "FlushFileBuffers failed (error " + std::to_string(err) + ")");
	return {};
#else
	const int fd = ::open(path.c_str(), O_WRONLY);
	if (fd < 0) return fail(ErrorCode::Io, "sync: cannot open the file");
	const int rc = ::fsync(fd);
	::close(fd);
	if (rc != 0) return fail(ErrorCode::Io, "fsync failed");
	return {};
#endif
}

} // namespace ltl::gdtl

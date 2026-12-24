// Process (process.hpp) on Windows: CreateProcessW with a pipe for standard input, no console window.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>

#include "core/video/process.hpp"

namespace ltl::video {

namespace {
std::wstring widen(std::string_view s) {
	if (s.empty()) return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	std::wstring out(static_cast<std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
	return out;
}
} // namespace

std::unique_ptr<Process> Process::start(const ProcessSpec& spec, std::string& error) {
	SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
	HANDLE readEnd = nullptr, writeEnd = nullptr;
	if (!CreatePipe(&readEnd, &writeEnd, &inherit, 1 << 20)) {
		error = "Could not create a pipe";
		return nullptr;
	}
	SetHandleInformation(writeEnd, HANDLE_FLAG_INHERIT, 0);
	// the program's output goes to a file (created anew), or to the null device when nobody wants it
	HANDLE log = spec.logFile.empty()
		? CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
		: CreateFileW(spec.logFile.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

	std::wstring command = widen(quoteArg(std::string(reinterpret_cast<const char*>(spec.program.u8string().c_str()))));
	for (const std::string& a : spec.args) command += L" " + widen(quoteArg(a));

	STARTUPINFOW si{};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = readEnd;
	si.hStdOutput = log;
	si.hStdError = log;
	PROCESS_INFORMATION pi{};
	const std::wstring cwd = spec.workingDir.wstring();
	const BOOL ok = CreateProcessW(spec.program.wstring().c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
		cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
	const DWORD code = ok ? 0 : GetLastError();
	CloseHandle(readEnd);
	if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
	if (!ok) {
		CloseHandle(writeEnd);
		error = "Could not start the program (Windows error " + std::to_string(code) + ")";
		return nullptr;
	}
	CloseHandle(pi.hThread);
	std::unique_ptr<Process> p(new Process());
	p->process_ = pi.hProcess;
	p->input_ = writeEnd;
	if (!spec.pipeInput) p->closeInput();
	return p;
}

Process::~Process() {
	kill();
	closeInput();
	if (process_) CloseHandle(static_cast<HANDLE>(process_));
}

bool Process::write(const void* data, std::size_t size) {
	const char* at = static_cast<const char*>(data);
	while (size > 0 && input_) {
		DWORD done = 0;
		if (!WriteFile(static_cast<HANDLE>(input_), at, static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20)), &done, nullptr) || done == 0) return false;
		at += done;
		size -= done;
	}
	return size == 0;
}

void Process::closeInput() {
	if (input_) CloseHandle(static_cast<HANDLE>(input_));
	input_ = nullptr;
}

std::optional<int> Process::poll() {
	std::lock_guard guard(exitLock_);
	if (!exit_ && process_ && WaitForSingleObject(static_cast<HANDLE>(process_), 0) == WAIT_OBJECT_0) {
		DWORD code = 1;
		GetExitCodeProcess(static_cast<HANDLE>(process_), &code);
		exit_ = static_cast<int>(code);
	}
	return exit_;
}

void Process::kill() {
	if (!poll() && process_) {
		TerminateProcess(static_cast<HANDLE>(process_), 1);
		WaitForSingleObject(static_cast<HANDLE>(process_), 5000);
	}
}


} // namespace ltl::video
#endif

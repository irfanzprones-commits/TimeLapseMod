// Process (process.hpp) elsewhere: fork / exec. It exists so that the tests run the same export code against the real tools.
#ifndef _WIN32
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/video/process.hpp"

namespace ltl::video {

std::unique_ptr<Process> Process::start(const ProcessSpec& spec, std::string& error) {
	std::signal(SIGPIPE, SIG_IGN);
	int fds[2];
	if (pipe(fds) != 0) {
		error = "Could not create a pipe";
		return nullptr;
	}
	std::vector<std::string> args = {spec.program.string()};
	args.insert(args.end(), spec.args.begin(), spec.args.end());
	std::vector<char*> argv;
	for (std::string& a : args) argv.push_back(a.data());
	argv.push_back(nullptr);
	const std::string log = spec.logFile.empty() ? "/dev/null" : spec.logFile.string();
	const std::string cwd = spec.workingDir.string();
	const pid_t pid = fork();
	if (pid == 0) {
		dup2(fds[0], 0);
		const int out = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
		dup2(out, 1);
		dup2(out, 2);
		close(fds[0]);
		close(fds[1]);
		if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	close(fds[0]);
	if (pid < 0) {
		close(fds[1]);
		error = "Could not start the program";
		return nullptr;
	}
	std::unique_ptr<Process> p(new Process());
	p->pid_ = pid;
	p->input_ = fds[1];
	if (!spec.pipeInput) p->closeInput();
	return p;
}

Process::~Process() {
	kill();
	closeInput();
}

bool Process::write(const void* data, std::size_t size) {
	const char* at = static_cast<const char*>(data);
	while (size > 0 && input_ >= 0) {
		const ssize_t done = ::write(input_, at, size);
		if (done < 0 && errno == EINTR) continue;
		if (done <= 0) return false;
		at += done;
		size -= static_cast<std::size_t>(done);
	}
	return size == 0;
}

void Process::closeInput() {
	if (input_ >= 0) close(input_);
	input_ = -1;
}

std::optional<int> Process::poll() {
	std::lock_guard guard(exitLock_);
	int status = 0;
	if (!exit_ && pid_ > 0 && waitpid(pid_, &status, WNOHANG) == pid_) exit_ = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
	return exit_;
}

void Process::kill() {
	if (poll() || pid_ <= 0) return;
	::kill(pid_, SIGKILL);
	std::lock_guard guard(exitLock_);
	int status = 0;
	waitpid(pid_, &status, 0);
	exit_ = 1;
}


} // namespace ltl::video
#endif

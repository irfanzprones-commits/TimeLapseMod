// Running a helper program (ffmpeg, curl, tar) without a console window. No GD headers.
// The Windows build uses CreateProcessW; the other branch exists so that the tests can run the same code against real tools.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ltl::video {

std::string quoteArg(std::string_view arg);  // one argument of a Windows command line

struct ProcessSpec {
	std::filesystem::path program;
	std::vector<std::string> args;    // UTF-8
	std::filesystem::path logFile;    // gets the program's standard output and error; empty: discarded
	std::filesystem::path workingDir;  // where it runs; empty: where the game runs
	bool pipeInput = false;
};

class Process {
public:
	static std::unique_ptr<Process> start(const ProcessSpec& spec, std::string& error);
	~Process();  // kills the program if it is still running
	Process(const Process&) = delete;
	Process& operator=(const Process&) = delete;

	bool write(const void* data, std::size_t size);  // blocks; false when the program no longer reads
	void closeInput();
	std::optional<int> poll();  // the exit code once it has finished
	void kill();

private:
	Process() = default;
#ifdef _WIN32
	void* process_ = nullptr;
	void* input_ = nullptr;
#else
	int pid_ = -1;
	int input_ = -1;
#endif
	std::mutex exitLock_;
	std::optional<int> exit_;
};

// Feeds video frames to a program on a thread of its own, so that a slow encoder never stalls the caller.
class Encoder {
public:
	static std::unique_ptr<Encoder> start(const ProcessSpec& spec, std::size_t queueLimit, std::string& error);
	~Encoder();  // cancels if not finished

	bool ready() const;  // there is room for another frame (also false after a failure)
	void push(std::vector<std::uint8_t> frame);
	std::vector<std::uint8_t> spare();  // a buffer to reuse, possibly empty
	void finish();                      // no more frames

	enum class State { Running, Done, Failed };
	State poll();
	void cancel();
	std::string logTail() const;  // the last lines the program wrote

private:
	Encoder() = default;
	void run();

	std::unique_ptr<Process> process_;
	std::filesystem::path logFile_;
	mutable std::mutex lock_;
	std::condition_variable wake_;
	std::deque<std::vector<std::uint8_t>> queue_;
	std::vector<std::vector<std::uint8_t>> spares_;
	std::size_t limit_ = 4;
	bool closing_ = false, cancelled_ = false;
	std::atomic<bool> broken_{false}, drained_{false};
	std::thread thread_;
};

std::string readTail(const std::filesystem::path& file, std::size_t bytes);

} // namespace ltl::video

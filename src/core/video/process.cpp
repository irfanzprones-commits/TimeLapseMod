#include "core/video/process.hpp"

#include <algorithm>
#include <fstream>

namespace ltl::video {

std::string quoteArg(std::string_view arg) {
	if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos) return std::string(arg);
	std::string out = "\"";
	std::size_t slashes = 0;
	for (const char c : arg) {
		if (c == '\\') {
			++slashes;
			continue;
		}
		// backslashes are doubled only in front of a quote
		out.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
		slashes = 0;
		out.push_back(c);
	}
	out.append(slashes * 2, '\\');
	out.push_back('"');
	return out;
}

std::string readTail(const std::filesystem::path& file, std::size_t bytes) {
	std::ifstream in(file, std::ios::binary | std::ios::ate);
	if (!in) return {};
	const auto size = static_cast<std::size_t>(std::max<std::streamoff>(0, in.tellg()));
	const std::size_t take = std::min(size, bytes);
	in.seekg(static_cast<std::streamoff>(size - take));
	std::string out(take, '\0');
	in.read(out.data(), static_cast<std::streamsize>(take));
	return out;
}


std::unique_ptr<Encoder> Encoder::start(const ProcessSpec& spec, std::size_t queueLimit, std::string& error) {
	std::unique_ptr<Process> process = Process::start(spec, error);
	if (!process) return nullptr;
	std::unique_ptr<Encoder> e(new Encoder());
	e->process_ = std::move(process);
	e->logFile_ = spec.logFile;
	e->limit_ = std::max<std::size_t>(1, queueLimit);
	e->thread_ = std::thread([raw = e.get()] { raw->run(); });
	return e;
}

Encoder::~Encoder() {
	if (!drained_) cancel();
	if (thread_.joinable()) thread_.join();
}

void Encoder::run() {
	while (true) {
		std::vector<std::uint8_t> frame;
		{
			std::unique_lock guard(lock_);
			wake_.wait(guard, [this] { return cancelled_ || closing_ || !queue_.empty(); });
			if (cancelled_) break;
			if (queue_.empty()) break;  // closing
			frame = std::move(queue_.front());
			queue_.pop_front();
		}
		if (!process_->write(frame.data(), frame.size())) {
			broken_ = true;
			break;
		}
		std::lock_guard guard(lock_);
		if (spares_.size() < limit_) spares_.push_back(std::move(frame));
	}
	process_->closeInput();
	drained_ = true;
}

bool Encoder::ready() const {
	std::lock_guard guard(lock_);
	return !broken_ && !closing_ && queue_.size() < limit_;
}

void Encoder::push(std::vector<std::uint8_t> frame) {
	{
		std::lock_guard guard(lock_);
		if (closing_ || cancelled_) return;
		queue_.push_back(std::move(frame));
	}
	wake_.notify_one();
}

std::vector<std::uint8_t> Encoder::spare() {
	std::lock_guard guard(lock_);
	if (spares_.empty()) return {};
	std::vector<std::uint8_t> out = std::move(spares_.back());
	spares_.pop_back();
	return out;
}

void Encoder::finish() {
	{
		std::lock_guard guard(lock_);
		closing_ = true;
	}
	wake_.notify_one();
}

Encoder::State Encoder::poll() {
	const std::optional<int> code = process_->poll();
	if (!code) return State::Running;
	// the program is gone: anything but "it took every frame and said 0" is a failure
	bool closing = false;
	{
		std::lock_guard guard(lock_);
		closing = closing_;
	}
	if (*code != 0 || broken_ || !closing) return State::Failed;
	return drained_ ? State::Done : State::Running;
}

void Encoder::cancel() {
	{
		std::lock_guard guard(lock_);
		cancelled_ = true;
		queue_.clear();
	}
	process_->kill();  // also releases a write that is waiting for the program
	wake_.notify_one();
}

std::string Encoder::logTail() const { return readTail(logFile_, 600); }

} // namespace ltl::video

// Pure logic: a tiny logging callback type, so the recorder core can report problems without knowing
// which logger the platform glue uses (the glue forwards to geode::log). No GD headers.
#pragma once
#include <functional>
#include <string>

namespace ltl::rec {

enum class LogLevel { Info, Warn, Error };
using LogFn = std::function<void(LogLevel, const std::string&)>;

} // namespace ltl::rec

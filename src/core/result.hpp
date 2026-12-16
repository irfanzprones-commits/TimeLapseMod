// Pure logic: error type + propagation macros for the recording library. No GD headers.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include "core/compat.hpp"

namespace ltl {

enum class ErrorCode : std::uint8_t {
	Io,                  // the underlying file/stream failed
	InvalidArgument,     // the caller passed something the API cannot accept
	InvalidState,        // call not allowed right now (writer closed, no session started, ...)
	NotAGdtl,            // magic mismatch: not a .gdtl file
	UnsupportedVersion,  // file major version is newer than this reader understands
	Truncated,           // data ended early
	Corrupt,             // structurally invalid
	ChecksumMismatch,    // a CRC check failed
	UnsupportedCodec,    // chunk compressed with a codec this build cannot decode
	LimitExceeded,       // a sanity limit (chunk size, header size, ...) was hit
};

inline const char* toString(ErrorCode c) {
	switch (c) {
		case ErrorCode::Io: return "Io";
		case ErrorCode::InvalidArgument: return "InvalidArgument";
		case ErrorCode::InvalidState: return "InvalidState";
		case ErrorCode::NotAGdtl: return "NotAGdtl";
		case ErrorCode::UnsupportedVersion: return "UnsupportedVersion";
		case ErrorCode::Truncated: return "Truncated";
		case ErrorCode::Corrupt: return "Corrupt";
		case ErrorCode::ChecksumMismatch: return "ChecksumMismatch";
		case ErrorCode::UnsupportedCodec: return "UnsupportedCodec";
		case ErrorCode::LimitExceeded: return "LimitExceeded";
	}
	return "?";
}

struct Error {
	ErrorCode code = ErrorCode::Corrupt;
	std::string message;
	std::uint64_t offset = 0;  // file offset the problem was detected at (0 if not applicable)
};

template <class T> using Result = Expected<T, Error>;

inline Unexpected<Error> fail(ErrorCode code, std::string message, std::uint64_t offset = 0) {
	return unexpected(Error{code, std::move(message), offset});
}

inline std::string describe(const Error& e) {
	std::string s = toString(e.code);
	s += ": ";
	s += e.message;
	if (e.offset != 0) s += " (at offset " + std::to_string(e.offset) + ")";
	return s;
}

} // namespace ltl

// Error propagation without exceptions (works with std::expected and the C++20 fallback; no
// compiler extensions, so MSVC is fine).
//   LTL_TRY(expr);                     // expr is a Result<...>; on error, returns that error
//   LTL_ASSIGN(auto x, expr);          // declares x from the value, or returns the error
// LTL_ASSIGN expands to several statements: do not use it as the body of an unbraced if/else.
#define LTL_CONCAT_IMPL(a, b) a##b
#define LTL_CONCAT(a, b) LTL_CONCAT_IMPL(a, b)
#define LTL_TRY_IMPL(tmp, expr) \
	do { auto&& tmp = (expr); if (!tmp) return ::ltl::unexpected(tmp.error()); } while (0)
#define LTL_TRY(expr) LTL_TRY_IMPL(LTL_CONCAT(ltl_try_, __COUNTER__), expr)
#define LTL_ASSIGN_IMPL(tmp, decl, expr) \
	auto tmp = (expr); \
	if (!tmp) return ::ltl::unexpected(tmp.error()); \
	decl = std::move(*tmp)
#define LTL_ASSIGN(decl, expr) LTL_ASSIGN_IMPL(LTL_CONCAT(ltl_asg_, __COUNTER__), decl, expr)

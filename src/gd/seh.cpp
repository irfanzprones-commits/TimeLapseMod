#include "gd/seh.hpp"

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace ltl::gd {

namespace {

// Only genuine hardware faults are handled; everything else (above all the C++ exception code 0xE06D7363)
// keeps travelling up to the caller's try/catch.
int faultFilter(unsigned long code) {
	switch (code) {
		case EXCEPTION_ACCESS_VIOLATION:
		case EXCEPTION_IN_PAGE_ERROR:
		case EXCEPTION_DATATYPE_MISALIGNMENT:
		case EXCEPTION_ILLEGAL_INSTRUCTION:
		case EXCEPTION_PRIV_INSTRUCTION:
		case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
		case EXCEPTION_INT_DIVIDE_BY_ZERO:
			return EXCEPTION_EXECUTE_HANDLER;
		default:
			return EXCEPTION_CONTINUE_SEARCH;
	}
}

} // namespace

// This function must not hold any object with a destructor (MSVC C2712): it only forwards.
bool callFaultGuarded(FaultGuardedFn fn, void* context) {
	__try {
		fn(context);
		return true;
	} __except (faultFilter(GetExceptionCode())) {
		return false;
	}
}

void lowerCurrentThreadPriority() noexcept {
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);  // a failure changes nothing that matters
}

} // namespace ltl::gd

#else

namespace ltl::gd {

bool callFaultGuarded(FaultGuardedFn fn, void* context) {
	fn(context);
	return true;
}

void lowerCurrentThreadPriority() noexcept {}

} // namespace ltl::gd

#endif

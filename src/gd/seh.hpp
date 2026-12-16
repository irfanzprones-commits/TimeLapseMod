// A hardware-fault guard for the few places where the mod reads the game's memory (src/gd/gd_model.cpp).
// C++ exceptions are caught by the callers' try/catch; an access violation is not a C++ exception, and
// without this guard a stale pointer in mod code would take the whole editor (and unsaved work) down.
// With it, the read fails, the recorder switches itself off and the editor carries on.
// No Geode headers (the Windows header is only included in seh.cpp).
#pragma once

namespace ltl::gd {

using FaultGuardedFn = void (*)(void* context);

// Runs fn(context). Returns false if it raised a hardware fault (access violation, in-page error, illegal
// instruction, ...) instead of returning. C++ exceptions are NOT caught: they propagate to the caller.
// Off Windows (unit-test builds of the glue) it is a plain call.
bool callFaultGuarded(FaultGuardedFn fn, void* context);

// Lowers the CALLING thread to below-normal scheduling priority (Windows; nothing elsewhere). The recorder's
// writer thread calls it first thing, so that recording can never compete with the game's own threads.
void lowerCurrentThreadPriority() noexcept;

} // namespace ltl::gd

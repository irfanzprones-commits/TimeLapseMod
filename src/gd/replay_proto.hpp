#pragma once
namespace ltl::gd {
// Phase 0 only. Starts the replay-layer frame-cost benchmark on the currently running
// scene. Must NOT be called from inside a node's onEnter/onExit traversal (call it from
// a scheduled callback). Resets the "p0-benchmark" setting to false when it starts.
void startBenchmark();
}

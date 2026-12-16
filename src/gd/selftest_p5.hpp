#pragma once
namespace ltl::gd {
// Phase 5 development switch (the setting "p5-selftest"). Plays synthetic 50,000-object recordings through the replay layer on
// the running scene and logs what it costs on THIS machine: "[LTL][P5]" lines in the Geode log and p5_selftest.csv in the mod's
// save folder. The workload is the one tests/bench/bench_view.cpp measures without a game, so the two can be compared.
// Must NOT be called from inside a node's onEnter/onExit traversal (call it from a scheduled callback). Resets the setting to
// false when it starts. Takes about a minute at 60 fps; the picture is an overlay on the editor, the level is never touched.
void startReplaySelfTest();
}

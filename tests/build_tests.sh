#!/bin/sh
# Builds and runs ALL unit tests with g++ (no Geode SDK needed): the Phase 0 tests, the Phase 1 format
# suite (tests/format), the Phase 2 recorder suite (tests/rec), the Phase 3 storage suite (tests/store) and the
# Phase 4 replay-engine suite (tests/replay), the Phase 5 view suite (tests/view) and the viewer suite (tests/ui: the Phase 6 viewer,
# the Phase 7 live view and the settings core).
#   tests/build_tests.sh            C++23, -O1
#   tests/build_tests.sh san        C++23 with AddressSanitizer + UBSan
#   tests/build_tests.sh tsan       C++23 with ThreadSanitizer (the recorder and storage suites use threads)
#   tests/build_tests.sh cxx20      C++20: exercises the std::expected fallback shim
# An optional 2nd argument filters the format, recorder, storage, replay, view and ui suites by test-name substring
# (the replay suite also accepts alternatives: "a_hub|a_viewer").
# LTL_SUITES="view replay" runs only those suites (p0 format rec store replay view video ui); default: all.
# LTL_FUZZ_SCALE=n multiplies the number of random runs of the replay, view and ui suites (LTL_FUZZ_ONLY=seed repeats one).
set -e
cd "$(dirname "$0")/.."
MODE="${1:-plain}"
FLAGS="-std=c++23 -O1 -g -pthread"
case "$MODE" in
	san)   FLAGS="-std=c++23 -O1 -g -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" ;;
	tsan)  FLAGS="-std=c++23 -O1 -g -pthread -fsanitize=thread -fno-omit-frame-pointer" ;;
	cxx20) FLAGS="-std=c++20 -O1 -g -pthread" ;;
esac
WARN="-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow"
OUT="build/tests-$MODE"
mkdir -p "$OUT"
want() { [ -z "$LTL_SUITES" ] || case " $LTL_SUITES " in *" $1 "*) return 0 ;; *) return 1 ;; esac; }

if [ "$MODE" != "tsan" ] && want p0; then
	echo "== Phase 0 tests ($MODE)"
	g++ $FLAGS $WARN -Isrc tests/test_core.cpp -o "$OUT/p0_core" && "$OUT/p0_core"
	g++ $FLAGS $WARN -Isrc tests/test_plan.cpp -o "$OUT/p0_plan" && "$OUT/p0_plan"
fi

if [ "$MODE" != "tsan" ] && want format; then
	echo "== Phase 1 format suite ($MODE)"
	g++ $FLAGS $WARN -Isrc -Itests/format tests/format/*.cpp src/core/*.cpp src/core/gdtl/*.cpp -o "$OUT/format"
	"$OUT/format" ${2:+"$2"}
fi

if want rec; then
	echo "== Phase 2 recorder suite ($MODE)"
	g++ $FLAGS $WARN -Isrc -Itests/format -Itests/rec tests/rec/*.cpp tests/format/test_main.cpp \
		src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp -o "$OUT/rec"
	"$OUT/rec" ${2:+"$2"}
fi

if want store; then
	echo "== Phase 3 storage suite ($MODE)"
	g++ $FLAGS $WARN -Isrc -Itests/format -Itests/rec -Itests/store tests/store/*.cpp tests/format/test_main.cpp \
		src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp src/core/store/*.cpp -o "$OUT/store"
	"$OUT/store" ${2:+"$2"}
fi

if want replay; then
	echo "== Phase 4 replay suite ($MODE)"
	g++ $FLAGS $WARN -Isrc -Itests/format -Itests/rec -Itests/store -Itests/replay tests/replay/*.cpp tests/format/test_main.cpp \
		src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp src/core/store/*.cpp src/core/replay/*.cpp -o "$OUT/replay"
	"$OUT/replay" ${2:+"$2"}
fi

if want view; then
	echo "== Phase 5 view suite ($MODE)"
	g++ $FLAGS $WARN -Isrc -Itests/format -Itests/rec -Itests/store -Itests/replay -Itests/view tests/view/*.cpp tests/format/test_main.cpp \
		src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp src/core/store/*.cpp src/core/replay/*.cpp src/core/view/*.cpp -o "$OUT/view"
	"$OUT/view" ${2:+"$2"}
fi

if want video; then
	echo "== Video export suite ($MODE)"
	g++ $FLAGS $WARN -Isrc -Itests/format tests/video/*.cpp tests/format/test_main.cpp \
		src/core/*.cpp src/core/gdtl/*.cpp src/core/store/sha256.cpp src/core/replay/timeline.cpp src/core/replay/warp.cpp src/core/video/*.cpp -pthread -o "$OUT/video"
	"$OUT/video" ${2:+"$2"}
fi

if want ui; then
	echo "== Phase 6/7 viewer suite ($MODE)"
	g++ $FLAGS $WARN -Isrc -Itests/format -Itests/rec -Itests/store -Itests/replay -Itests/view -Itests/ui tests/ui/*.cpp tests/format/test_main.cpp \
		src/core/*.cpp src/core/gdtl/*.cpp src/core/rec/*.cpp src/core/store/*.cpp src/core/replay/*.cpp src/core/view/*.cpp src/core/ui/*.cpp \
		src/core/settings/*.cpp -o "$OUT/ui"
	"$OUT/ui" ${2:+"$2"}
fi

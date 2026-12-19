# Standalone build of the unit tests (no Geode SDK needed). NOT RUN by the author (no cmake available
# where this was written); tests/build_tests.sh with g++ is what was run.
#   cmake -S tests -B build-tests && cmake --build build-tests --config Release && ctest --test-dir build-tests -C Release
cmake_minimum_required(VERSION 3.21)
project(LevelTimelapseTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(LTL_SRC ${CMAKE_CURRENT_LIST_DIR}/../src)
file(GLOB LTL_CORE_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/*.cpp ${LTL_SRC}/core/gdtl/*.cpp)
file(GLOB LTL_FORMAT_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/format/*.cpp)

function(ltl_target_options target)
	target_include_directories(${target} PRIVATE ${LTL_SRC} ${CMAKE_CURRENT_LIST_DIR}/format)
	if(MSVC)
		target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
	else()
		target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow)
	endif()
endfunction()

add_executable(ltl_format_tests ${LTL_FORMAT_TESTS} ${LTL_CORE_SOURCES})
ltl_target_options(ltl_format_tests)

# Phase 0 tests: standalone programs that each have their own main()
add_executable(ltl_p0_core ${CMAKE_CURRENT_LIST_DIR}/test_core.cpp)
add_executable(ltl_p0_plan ${CMAKE_CURRENT_LIST_DIR}/test_plan.cpp)
ltl_target_options(ltl_p0_core)
ltl_target_options(ltl_p0_plan)

# Phase 2: the recorder suite (fake editor -> recorder -> pipeline -> .gdtl writer -> reader) and its benchmark
find_package(Threads REQUIRED)
file(GLOB LTL_REC_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/rec/*.cpp)
file(GLOB LTL_REC_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/rec/*.cpp)
add_executable(ltl_rec_tests ${LTL_REC_TESTS} ${CMAKE_CURRENT_LIST_DIR}/format/test_main.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES})
target_include_directories(ltl_rec_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec)
target_link_libraries(ltl_rec_tests PRIVATE Threads::Threads)
ltl_target_options(ltl_rec_tests)
add_executable(ltl_bench_recorder EXCLUDE_FROM_ALL ${CMAKE_CURRENT_LIST_DIR}/bench/bench_recorder.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES})
target_include_directories(ltl_bench_recorder PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec)
target_link_libraries(ltl_bench_recorder PRIVATE Threads::Threads)
ltl_target_options(ltl_bench_recorder)

# Phase 3: the storage suite (identity, catalog, matching, retention, session store, crash and autosave behaviour
# through the whole stack) and its benchmark
file(GLOB LTL_STORE_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/store/*.cpp)
file(GLOB LTL_STORE_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/store/*.cpp)
add_executable(ltl_store_tests ${LTL_STORE_TESTS} ${CMAKE_CURRENT_LIST_DIR}/format/test_main.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES} ${LTL_STORE_SOURCES})
target_include_directories(ltl_store_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec ${CMAKE_CURRENT_LIST_DIR}/store)
target_link_libraries(ltl_store_tests PRIVATE Threads::Threads)
ltl_target_options(ltl_store_tests)
add_executable(ltl_bench_store EXCLUDE_FROM_ALL ${CMAKE_CURRENT_LIST_DIR}/bench/bench_store.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES} ${LTL_STORE_SOURCES})
target_include_directories(ltl_bench_store PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec ${CMAKE_CURRENT_LIST_DIR}/store)
target_link_libraries(ltl_bench_store PRIVATE Threads::Threads)
ltl_target_options(ltl_bench_store)

# Phase 4: the replay-engine suite (clock, timeline, idle compression, seeking, change feed, live subscription) and its benchmark
file(GLOB LTL_REPLAY_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/replay/*.cpp)
file(GLOB LTL_REPLAY_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/replay/*.cpp)
add_executable(ltl_replay_tests ${LTL_REPLAY_TESTS} ${CMAKE_CURRENT_LIST_DIR}/format/test_main.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES} ${LTL_STORE_SOURCES} ${LTL_REPLAY_SOURCES})
target_include_directories(ltl_replay_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec ${CMAKE_CURRENT_LIST_DIR}/store ${CMAKE_CURRENT_LIST_DIR}/replay)
target_link_libraries(ltl_replay_tests PRIVATE Threads::Threads)
ltl_target_options(ltl_replay_tests)
add_executable(ltl_bench_replay EXCLUDE_FROM_ALL ${CMAKE_CURRENT_LIST_DIR}/bench/bench_replay.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES} ${LTL_REPLAY_SOURCES})
target_include_directories(ltl_bench_replay PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec ${CMAKE_CURRENT_LIST_DIR}/replay)
target_link_libraries(ltl_bench_replay PRIVATE Threads::Threads)
ltl_target_options(ltl_bench_replay)

# Phase 5: the view suite (spatial index, level of detail, scene controller, camera, highlights, synthetic recordings; the fuzz
# oracles run the whole engine -> view chain against a counting port) and its benchmark
# Phase 8: the video export core (options, frame plan, helper programs, the encoder). Its tests start the real curl, tar and ffmpeg when
# they are installed and skip those checks when not.
file(GLOB LTL_VIDEO_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/video/*.cpp)
file(GLOB LTL_VIDEO_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/video/*.cpp)
add_executable(ltl_video_tests ${LTL_VIDEO_TESTS} ${CMAKE_CURRENT_LIST_DIR}/format/test_main.cpp ${LTL_CORE_SOURCES} ${LTL_REPLAY_SOURCES} ${LTL_VIDEO_SOURCES} ${LTL_SRC}/core/store/sha256.cpp)
target_link_libraries(ltl_video_tests PRIVATE Threads::Threads)
ltl_target_options(ltl_video_tests)

file(GLOB LTL_VIEW_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/view/*.cpp)
file(GLOB LTL_VIEW_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/view/*.cpp)
add_executable(ltl_view_tests ${LTL_VIEW_TESTS} ${CMAKE_CURRENT_LIST_DIR}/format/test_main.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES} ${LTL_STORE_SOURCES} ${LTL_REPLAY_SOURCES} ${LTL_VIEW_SOURCES})
target_include_directories(ltl_view_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec ${CMAKE_CURRENT_LIST_DIR}/store ${CMAKE_CURRENT_LIST_DIR}/replay ${CMAKE_CURRENT_LIST_DIR}/view)
target_link_libraries(ltl_view_tests PRIVATE Threads::Threads)
ltl_target_options(ltl_view_tests)
add_executable(ltl_bench_view EXCLUDE_FROM_ALL ${CMAKE_CURRENT_LIST_DIR}/bench/bench_view.cpp ${LTL_CORE_SOURCES} ${LTL_REPLAY_SOURCES} ${LTL_VIEW_SOURCES})
target_link_libraries(ltl_bench_view PRIVATE Threads::Threads)
ltl_target_options(ltl_bench_view)

# Phase 6: the viewer suite (panel, layout, pointer handling, scrubber, seek governor, transport session, chrome, loader; the whole
# chain real engine -> view -> session -> viewer is driven with scripted and random input against a fake port and a fake host)
file(GLOB LTL_UI_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/ui/*.cpp)
file(GLOB LTL_SETTINGS_SOURCES CONFIGURE_DEPENDS ${LTL_SRC}/core/settings/*.cpp)
file(GLOB LTL_UI_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/ui/*.cpp)
add_executable(ltl_ui_tests ${LTL_UI_TESTS} ${CMAKE_CURRENT_LIST_DIR}/format/test_main.cpp ${LTL_CORE_SOURCES} ${LTL_REC_SOURCES} ${LTL_STORE_SOURCES} ${LTL_REPLAY_SOURCES} ${LTL_VIEW_SOURCES} ${LTL_UI_SOURCES} ${LTL_SETTINGS_SOURCES})
target_include_directories(ltl_ui_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR}/rec ${CMAKE_CURRENT_LIST_DIR}/store ${CMAKE_CURRENT_LIST_DIR}/replay ${CMAKE_CURRENT_LIST_DIR}/view ${CMAKE_CURRENT_LIST_DIR}/ui)
target_link_libraries(ltl_ui_tests PRIVATE Threads::Threads)
ltl_target_options(ltl_ui_tests)

# Benchmark and sample generator (not run by ctest)
add_executable(ltl_bench EXCLUDE_FROM_ALL ${CMAKE_CURRENT_LIST_DIR}/bench/bench_format.cpp ${LTL_CORE_SOURCES})
add_executable(ltl_gen_sample EXCLUDE_FROM_ALL ${CMAKE_CURRENT_LIST_DIR}/bench/gen_sample.cpp ${LTL_CORE_SOURCES})
ltl_target_options(ltl_bench)
ltl_target_options(ltl_gen_sample)

enable_testing()
add_test(NAME format COMMAND ltl_format_tests)
add_test(NAME rec COMMAND ltl_rec_tests)
add_test(NAME store COMMAND ltl_store_tests)
add_test(NAME replay COMMAND ltl_replay_tests)
add_test(NAME view COMMAND ltl_view_tests)
add_test(NAME video COMMAND ltl_video_tests)
add_test(NAME ui COMMAND ltl_ui_tests)
add_test(NAME p0_core COMMAND ltl_p0_core)
add_test(NAME p0_plan COMMAND ltl_p0_plan)

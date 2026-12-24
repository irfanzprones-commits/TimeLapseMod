// Stand-in for geode/loader/include/Geode/platform/cplatform.h: the real one refuses to compile on anything
// but Windows / macOS / iOS / Android. The glue is checked as the Windows build sees it.
#pragma once

#define GEODE_WINDOWS(...) __VA_ARGS__
#define GEODE_WINDOWS64(...) __VA_ARGS__
#define GEODE_WINDOWS32(...)
#define GEODE_DESKTOP(...) __VA_ARGS__
#define GEODE_MOBILE(...)
#define GEODE_MACOS(...)
#define GEODE_IOS(...)
#define GEODE_INTEL_MAC(...)
#define GEODE_ARM_MAC(...)
#define GEODE_ANDROID(...)
#define GEODE_ANDROID32(...)
#define GEODE_ANDROID64(...)
#ifdef _WIN32  // (the real header defines these for Windows targets only; the stub checks that branch with _WIN32 forced)
#define GEODE_IS_WINDOWS
#define GEODE_IS_WINDOWS64
#endif
#define GEODE_IS_DESKTOP
#define GEODE_PLATFORM_NAME "Windows"
#define GEODE_CALL

#define GEODE_HIDDEN
#define GEODE_DLL
#define GEODE_MOD_ID "irfannazril.level-timelapse"

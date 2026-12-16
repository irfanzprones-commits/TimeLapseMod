#include <Geode/Geode.hpp>
#include <Geode/loader/GameEvent.hpp>

#include "core/compat.hpp"
#include "gd/recorder_host.hpp"
#include "gd/settings_host.hpp"
#include "gd/viewer_input.hpp"

using namespace geode::prelude;

$on_mod(Loaded) {
	constexpr auto f = ltl::featureReport();
	log::info("[LTL] Level Timelapse loaded. C++ standard value={} | std::expected={} span={} ranges={} format={} jthread={}",
		f.cplusplus, f.expected, f.span, f.ranges, f.format, f.jthread);
	ltl::gd::installSettingsWatch();  // notes when one of the mod's settings is changed (what was made from them is made again)
	ltl::gd::installViewerInput();    // the viewer's mouse, wheel and hotkeys (inert until a viewer is opened in an editor)
}

// The game is about to exit (before static destructors run): end the session, drain the writer, close the
// file and join the recorder thread, so no thread outlives the code it runs.
$on_game(Exiting) {
	ltl::gd::shutdownRecorder();
}

// Every hook body that does mod work goes through guarded(): a C++ exception in
// mod code is logged and swallowed, so it can never block the editor or saving.
// (Structured/SEH faults like access violations are not C++ exceptions; hook bodies
// therefore stay tiny and never dereference anything they did not just receive.)
#pragma once
#include <Geode/Geode.hpp>
#include <exception>
#include <utility>

namespace ltl::gd {

template <class F>
inline void guarded(char const* where, F&& f) noexcept {
	try {
		std::forward<F>(f)();
	} catch (std::exception const& e) {
		geode::log::error("[LTL] exception in {}: {}", where, e.what());
	} catch (...) {
		geode::log::error("[LTL] unknown exception in {}", where);
	}
}

} // namespace ltl::gd

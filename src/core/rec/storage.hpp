// Pure logic: where a session's file comes from. The Pipeline (writer thread) asks an ISessionStorage for the
// Writer of every session it starts, and tells it when the editor saved. Phase 2 used a bare factory (one new
// file per session); Phase 3's SessionStore (src/core/store/session_store.hpp) implements this interface with
// one file per level. No GD headers.
#pragma once
#include <functional>
#include <memory>
#include "core/gdtl/state.hpp"
#include "core/gdtl/writer.hpp"
#include "core/level_info.hpp"
#include "core/rec/messages.hpp"
#include "core/result.hpp"

namespace ltl::rec {

class ISessionStorage {
public:
	virtual ~ISessionStorage() = default;

	// Runs on the writer thread when a session begins. `initial` is the level as the editor holds it (it becomes the
	// SessionStart keyframe). The Writer must be ready for a SessionStart event (a new file, or an existing one opened
	// for append). May do any file work: it is background I/O.
	virtual Result<std::unique_ptr<gdtl::Writer>> openSession(const SessionParams& params, const gdtl::Snapshot& initial) = 0;

	// Runs on the writer thread right after the editor saved: the level on disk is now exactly `shadow`, under the
	// name `level`. May append Meta chunks to `writer`. Must not throw.
	virtual void onSave(gdtl::Writer& writer, const gdtl::State& shadow, const LevelInfo& level) noexcept {
		(void)writer; (void)shadow; (void)level;
	}
};

// Phase 2's shape: a function that makes the Writer of a session.
using WriterFactory = std::function<Result<std::unique_ptr<gdtl::Writer>>(const SessionParams&)>;

// Adapts a plain factory (tests, benchmarks) to the interface; the snapshot and the save points are ignored.
std::shared_ptr<ISessionStorage> makeFactoryStorage(WriterFactory factory);

} // namespace ltl::rec

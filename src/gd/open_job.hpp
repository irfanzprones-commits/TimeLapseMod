// The job that opens the recording of the editor that is open: shared by the viewer and the video export.
// Pure glue between the recorder host and core/ui/async_open; it reads nothing of the editor.
#pragma once
#include <atomic>
#include <memory>

#include "core/replay/engine.hpp"
#include "core/ui/async_open.hpp"
#include "gd/recorder_host.hpp"

namespace ltl::gd {

// `src` comes from recordingSource() (with a hub for a live view, without one for a plain read), `live` (optional) is told whether the
// engine took the hub's session in. The returned job runs on the AsyncOpen worker thread.
ltl::ui::AsyncOpen::Job recordingOpenJob(RecordingSource src, ltl::replay::EngineConfig cfg, std::shared_ptr<std::atomic<bool>> live);

} // namespace ltl::gd

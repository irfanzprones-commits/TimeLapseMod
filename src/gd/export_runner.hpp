// One video export: (optionally) fetch FFmpeg, then step through the recording frame by frame, draw each frame off screen with the same
// replay layer the viewer uses, and hand the pixels to FFmpeg on a thread of their own.
//
// The layer that is drawn is NOT in any scene: this owns it, moves its time by hand (no frame depends on how fast the game runs) and
// draws it into a render texture of the video's size. Nothing of the editor is read or written, and the recording is a private copy
// (the engine the dialog read), so editing goes on unhindered. Main thread only; the encoder and the download have threads of their own.
#pragma once
#include <Geode/Geode.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/replay/engine.hpp"
#include "core/settings/settings.hpp"
#include "core/video/ffmpeg.hpp"
#include "core/video/options.hpp"
#include "core/video/plan.hpp"
#include "core/video/process.hpp"
#include "core/view/geometry.hpp"
#include "gd/replay_layer.hpp"

namespace ltl::gd {

struct ExportRequest {
	std::unique_ptr<ltl::replay::ReplayEngine> engine;
	ltl::video::EncodeSpec encode;         // everything but the size
	ltl::video::Dimensions limit;          // the resolution asked for (an area gets the shape of the area inside it)
	ltl::video::PlanSpec plan;
	std::optional<ltl::view::Rect> area;   // a part of the level (level units): the camera is fixed on it
	bool wholeLevel = false;               // the camera fits the whole level as it grows (no area)
	ltl::settings::Settings settings;      // for the picture: colours, grid, background, how much is drawn
	std::filesystem::path ffmpeg;          // empty: fetch it first
	std::string downloadUrl;
	std::filesystem::path output;
};

class ExportRunner {
public:
	explicit ExportRunner(ExportRequest request);
	~ExportRunner();
	ExportRunner(ExportRunner const&) = delete;
	ExportRunner& operator=(ExportRunner const&) = delete;

	enum class Phase : std::uint8_t { Download, Prepare, Render, Finish, Done, Failed, Cancelled };
	Phase phase() const { return m_phase; }
	bool finished() const { return m_phase == Phase::Done || m_phase == Phase::Failed || m_phase == Phase::Cancelled; }

	void poll();                  // once per frame (update): the download, the encoder
	void render(double budgetMs); // once per frame, inside visit(): draws as many frames as fit the budget
	void cancel();                // stops everything and removes the unfinished file

	std::string status() const;   // one line for the dialog
	std::string detail() const;   // a second one: frames done, time left
	double progress() const;      // 0..1
	std::filesystem::path const& output() const { return m_req.output; }
	std::string const& error() const { return m_error; }

private:
	bool prepare();
	bool renderFrame(std::uint64_t index);
	void fail(std::string why);

	ExportRequest m_req;
	Phase m_phase = Phase::Prepare;
	std::string m_error;

	std::unique_ptr<ltl::video::Download> m_download;
	ltl::video::FramePlan m_plan;
	ltl::video::Dimensions m_size;
	std::unique_ptr<ltl::video::Encoder> m_encoder;
	std::filesystem::path m_log;
	geode::Ref<ReplayLayer> m_layer;
	geode::Ref<cocos2d::CCRenderTexture> m_target;
	ltl::replay::ReplayEngine* m_engine = nullptr;  // owned by the layer
	std::uint64_t m_next = 0;
	double m_startedMs = 0.0;
	unsigned m_settleFailures = 0;
};

} // namespace ltl::gd

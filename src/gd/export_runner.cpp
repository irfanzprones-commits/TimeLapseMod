#include "gd/export_runner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "gd/export_host.hpp"
#include "gd/object_book.hpp"
#include "gd/steady_clock.hpp"

using namespace geode::prelude;

namespace ltl::gd {

namespace {

// OpenGL keeps an error flag; errors that earlier code left there must not be taken for the read-back's.
void drainGlErrors() noexcept {
	for (int i = 0; i < 16; ++i)
		if (glGetError() == GL_NO_ERROR) break;
}

std::string clockText(double seconds) {
	auto const total = static_cast<long long>(std::max(0.0, seconds) + 0.5);
	char buf[32];
	if (total >= 3600) std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", total / 3600, (total / 60) % 60, total % 60);
	else std::snprintf(buf, sizeof buf, "%lld:%02lld", total / 60, total % 60);
	return buf;
}

} // namespace

ExportRunner::ExportRunner(ExportRequest request) : m_req(std::move(request)) {
	if (m_req.ffmpeg.empty()) {
		ltl::video::DownloadSpec spec;
		spec.url = m_req.downloadUrl;
		spec.installDir = ffmpegInstallDir();
		spec.tools = ltl::video::systemTools();
		m_download = std::make_unique<ltl::video::Download>(std::move(spec));
		m_phase = Phase::Download;
	}
}

ExportRunner::~ExportRunner() {
	if (m_encoder) m_encoder->cancel();
	m_encoder.reset();
	if (m_phase != Phase::Done && !m_req.output.empty()) {
		std::error_code ec;
		std::filesystem::remove(m_req.output, ec);
	}
}

void ExportRunner::fail(std::string why) {
	if (finished()) return;
	m_error = std::move(why);
	m_phase = Phase::Failed;
	if (m_encoder) m_encoder->cancel();
	std::error_code ec;
	if (!m_req.output.empty()) std::filesystem::remove(m_req.output, ec);
	log::error("[LTL] export failed: {}", m_error);
}

void ExportRunner::cancel() {
	if (finished()) return;
	m_phase = Phase::Cancelled;
	if (m_download) m_download->cancel();
	if (m_encoder) m_encoder->cancel();
	std::error_code ec;
	if (!m_req.output.empty()) std::filesystem::remove(m_req.output, ec);
}

void ExportRunner::poll() {
	try {
		if (m_phase == Phase::Download && m_download && m_download->finished()) {
			if (m_download->ok()) {
				m_req.ffmpeg = m_download->result();
				m_download.reset();
				m_phase = Phase::Prepare;
			} else {
				fail("FFmpeg could not be downloaded: " + m_download->message());
			}
			return;
		}
		if ((m_phase == Phase::Render || m_phase == Phase::Finish) && m_encoder) {
			ltl::video::Encoder::State const s = m_encoder->poll();
			if (s == ltl::video::Encoder::State::Failed) {
				std::string const log = m_encoder->logTail();
				fail("FFmpeg stopped: " + (log.empty() ? std::string("it gave no reason") : log));
			} else if (s == ltl::video::Encoder::State::Done && m_phase == Phase::Finish) {
				std::error_code ec;
				if (std::filesystem::exists(m_req.output, ec)) m_phase = Phase::Done;
				else fail("FFmpeg finished but wrote no file");
			}
		}
	} catch (std::exception const& e) {
		fail(e.what());
	}
}

bool ExportRunner::prepare() {
	std::string error;
	if (!m_req.engine) {
		fail("There is no recording to export");
		return false;
	}
	if (!m_plan.build(m_req.engine->timeline(), m_req.plan, error)) {
		fail(error);
		return false;
	}
	double const aspect = m_req.area && m_req.area->height() > 0.0 ? m_req.area->width() / m_req.area->height() : 0.0;
	m_size = ltl::video::outputSize(m_req.limit, aspect);
	m_req.encode.size = m_size;

	float csf = CCDirector::sharedDirector()->getContentScaleFactor();
	if (!(csf >= 1.f)) csf = 1.f;
	CCSize const viewport(static_cast<float>(m_size.width) / csf, static_cast<float>(m_size.height) / csf);
	// the target is made a little larger than the picture when the size is not a whole number of points: the picture sits at its corner
	m_target = CCRenderTexture::create(static_cast<int>(std::ceil(viewport.width)), static_cast<int>(std::ceil(viewport.height)));
	CCSprite* sprite = m_target ? m_target->getSprite() : nullptr;
	CCTexture2D* texture = sprite ? sprite->getTexture() : nullptr;
	if (!texture) {
		fail("The game could not make a picture of that size (" + std::to_string(m_size.width) + " x " + std::to_string(m_size.height) + ")");
		return false;
	}
	CCSize const pixels = texture->getContentSizeInPixels();
	if (pixels.width + 0.5f < static_cast<float>(m_size.width) || pixels.height + 0.5f < static_cast<float>(m_size.height)) {
		fail("The graphics card could not make a picture of that size");
		return false;
	}

	ltl::view::ViewConfig cfg = gameViewConfig(m_req.settings);
	cfg.scene.frameBudgetMs = 1e9;  // every frame is finished before it is drawn
	cfg.scene.minOpsPerFrame = static_cast<std::size_t>(-1) / 2;
	cfg.camera.minZoom = 0.001;
	cfg.camera.maxZoom = 256.0;
	if (m_req.area) cfg.camera.mode = ltl::view::CameraMode::Free;
	else if (m_req.wholeLevel) cfg.camera.mode = ltl::view::CameraMode::FitLevel;
	else if (cfg.camera.mode == ltl::view::CameraMode::FollowEditor || cfg.camera.mode == ltl::view::CameraMode::Free) cfg.camera.mode = ltl::view::CameraMode::FollowEdits;
	m_layer = ReplayLayer::create(std::move(m_req.engine), viewport, cfg);
	if (!m_layer) {
		fail("The picture could not be started: the game's object sprites were not found (see the Geometry Dash log)");
		return false;
	}
	m_layer->setOptions({m_req.settings.showBackground, m_req.settings.showGrid});
	m_layer->setPosition(CCPoint(0.f, 0.f));
	m_engine = &m_layer->view().engine();
	if (m_req.area) {
		ltl::view::Camera cam;
		cam.center = m_req.area->center();
		cam.zoom = viewport.width / std::max(1.0, m_req.area->width());
		m_layer->view().camera().setCamera(cam);
	}

	std::error_code ec;
	m_log = ffmpegInstallDir() / "last-export.log";
	std::filesystem::create_directories(ffmpegInstallDir(), ec);
	ltl::video::ProcessSpec spec;
	spec.program = m_req.ffmpeg;
	std::string const out(reinterpret_cast<char const*>(m_req.output.u8string().c_str()));
	spec.args = ltl::video::ffmpegArgs(m_req.encode, out);
	spec.logFile = m_log;
	spec.pipeInput = true;
	m_encoder = ltl::video::Encoder::start(spec, 4, error);
	if (!m_encoder) {
		fail("FFmpeg could not be started: " + error);
		return false;
	}
	m_next = 0;
	m_startedMs = steadyNowMs();
	m_phase = Phase::Render;
	return true;
}

bool ExportRunner::renderFrame(std::uint64_t index) {
	ltl::video::FramePlan::Frame const frame = m_plan.at(index);
	double const dt = 1000.0 / m_req.encode.fps;
	double const now = static_cast<double>(index) * dt;
	ltl::view::ReplayView& view = m_layer->view();
	ltl::Result<void> moved = (frame.cut || index == 0) ? view.seekRecording(frame.recordingMs) : m_engine->seekRecording(frame.recordingMs);
	if (!moved) {
		fail("The recording could not be read at " + clockText(static_cast<double>(frame.recordingMs) / 1000.0));
		return false;
	}
	if (!m_layer->stepExact(dt, now) && m_settleFailures++ == 0) log::warn("[LTL] export: a frame was drawn before the scene had caught up");

	std::vector<std::uint8_t> pixels = m_encoder->spare();
	pixels.resize(static_cast<std::size_t>(m_size.width) * static_cast<std::size_t>(m_size.height) * 4);
	bool readOk = false;
	m_target->beginWithClear(0.f, 0.f, 0.f, 1.f);
	m_layer->drawUnclipped();
	drainGlErrors();
	glReadPixels(0, 0, m_size.width, m_size.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());  // the target's framebuffer is bound until end()
	readOk = glGetError() == GL_NO_ERROR;
	m_target->end();
	if (!readOk) {
		fail("Reading the picture back from the graphics card failed");
		return false;
	}
	m_encoder->push(std::move(pixels));
	return true;
}

void ExportRunner::render(double budgetMs) {
	try {
		if (m_phase == Phase::Prepare && !prepare()) return;
		if (m_phase != Phase::Render) return;
		double const start = steadyNowMs();
		int drawn = 0;
		while (m_next < m_plan.frames() && m_phase == Phase::Render) {
			if (!m_encoder->ready()) break;  // FFmpeg is behind: wait for it instead of piling frames up
			if (drawn > 0 && steadyNowMs() - start > budgetMs) break;
			if (!renderFrame(m_next)) return;
			++m_next;
			++drawn;
		}
		if (m_phase == Phase::Render && m_next >= m_plan.frames()) {
			m_encoder->finish();
			m_phase = Phase::Finish;
		}
	} catch (std::exception const& e) {
		fail(e.what());
	} catch (...) {
		fail("unknown error");
	}
}

double ExportRunner::progress() const {
	switch (m_phase) {
		case Phase::Render: return m_plan.frames() ? std::min(1.0, static_cast<double>(m_next) / static_cast<double>(m_plan.frames())) : 0.0;
		case Phase::Finish:
		case Phase::Done: return 1.0;
		default: return 0.0;
	}
}

std::string ExportRunner::status() const {
	switch (m_phase) {
		case Phase::Download: return m_download ? "FFmpeg: " + m_download->message() : "Downloading FFmpeg";
		case Phase::Prepare: return "Getting ready";
		case Phase::Render: return "Rendering the video";
		case Phase::Finish: return "Finishing the file";
		case Phase::Done: return "Done";
		case Phase::Failed: return "The export failed";
		case Phase::Cancelled: return "Cancelled";
	}
	return {};
}

std::string ExportRunner::detail() const {
	char buf[160];
	switch (m_phase) {
		case Phase::Download:
			if (m_download) std::snprintf(buf, sizeof buf, "%.1f MB so far", static_cast<double>(m_download->bytes()) / 1048576.0);
			else buf[0] = 0;
			return buf;
		case Phase::Render: {
			double const elapsed = (steadyNowMs() - m_startedMs) / 1000.0;
			std::string left = "...";
			if (m_next > 8 && elapsed > 1.0) left = clockText(elapsed / static_cast<double>(m_next) * static_cast<double>(m_plan.frames() - m_next));
			std::snprintf(buf, sizeof buf, "frame %llu of %llu   %s x %s   about %s left", static_cast<unsigned long long>(m_next),
				static_cast<unsigned long long>(m_plan.frames()), std::to_string(m_size.width).c_str(), std::to_string(m_size.height).c_str(), left.c_str());
			return buf;
		}
		default: return {};
	}
}

} // namespace ltl::gd

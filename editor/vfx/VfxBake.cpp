// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxBake.h"

#include "Project.h"
#include "VfxReport.h"
#include "VfxTiming.h"
#include "htmlui/VideoImporter.h"
#include "recorder/RecorderSession.h"
#include "recorder/RecorderSettings.h"
#include "titleart/anim/TitleFlipbookBaker.h"
#include "util/FileUtils.h"
#include "vcs/ProcessExec.h"
#include "vfx/VfxBaked.h"
#include "vfx/VfxEffectAsset.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

namespace jasperengine::editor::vfxedit {

namespace {

    // a movie's frames held in memory before they go to the encoder
    constexpr uint64_t VFX_BAKE_MAX_VIDEO_BYTES = uint64_t(512) << 20;

    bool vfxBakeEndsWith(const std::string& text, const std::string& ending) {
        return text.size() > ending.size() && text.compare(text.size() - ending.size(), ending.size(), ending) == 0;
    }

    bool vfxBakeNotReady(const std::string& error) {
        return error.rfind("not_ready", 0) == 0;
    }

}

// the encoder's state, shared with its thread
struct VfxBakeRun::Video {
    std::atomic<bool> done{false};
    bool ok = false;
    std::string error;
    std::string bytes;
};

namespace {

    // The opaque frames into a movie through the user's FFmpeg, as the Recorder encodes (its encoder
    // pick and command line), on a thread of its own: runProcess never runs on the main thread
    template<class VideoState>
    void vfxBakeEncode(std::shared_ptr<VideoState> video, std::string raw, int width, int height, int fps, bool mov) {
        std::thread([video, raw = std::move(raw), width, height, fps, mov]() mutable {
            std::string why;
            const std::string ffmpeg = htmlui::VideoImporter::findFfmpeg(&why);
            if (ffmpeg.empty()) {
                video->error = vfxFfmpegMissingMessage(why);
                video->done = true;
                return;
            }
            vcs::ProcessSpec probe;
            probe.exe = FileUtils::pathFromUtf8(ffmpeg);
            probe.args = {"-hide_banner", "-encoders"};
            probe.timeoutMs = 20000;
            const std::vector<std::string> encoders = recorder::parseEncoders(vcs::runProcess(probe).out);
            const std::string encoder = mov ? (recorder::hasProRes(encoders) ? std::string("prores_ks") : std::string()) : recorder::pickH264(encoders);
            if (encoder.empty()) {
                video->error = mov ? std::string("MOV (ProRes 422 HQ) needs FFmpeg with prores_ks. Nothing was written.")
                                   : vfxFfmpegMissingMessage("this FFmpeg has no H.264 encoder (libx264, h264_videotoolbox, h264_mf, h264_nvenc, ...)");
                video->done = true;
                return;
            }
            std::error_code ec;
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            // FFmpeg writes outside the project; the bytes enter it through the bake's undo step
            const fs::path temp = fs::temp_directory_path(ec) / ("jasperengine-vfx-" + std::to_string(stamp) + (mov ? ".mov" : ".mp4"));
            vcs::ProcessSpec spec;
            spec.exe = FileUtils::pathFromUtf8(ffmpeg);
            spec.args = recorder::movieArguments(encoder, mov ? recorder::Format::Mov : recorder::Format::Mp4, recorder::Quality::High, width, height,
                                                 fps, temp);
            spec.stdinData = std::move(raw);
            spec.timeoutMs = 600000;
            const vcs::ProcessResult ran = vcs::runProcess(spec);
            if (!ran.ok()) {
                video->error = "FFmpeg failed: " + ran.message() + " Nothing was written.";
            } else {
                std::ifstream in(temp, std::ios::binary);
                video->bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                video->ok = !video->bytes.empty();
                if (!video->ok) video->error = "FFmpeg wrote no movie. Nothing was written.";
            }
            fs::remove(temp, ec);
            video->done = true;
        }).detach();
    }

}

bool isVfxBakeOutput(std::string_view output) {
    return output.empty() || output == "sprite_sheet" || output == "sequence" || output == "still" || output == "baked" || output == "video";
}

const char* vfxBakeStepName(const std::string& output) {
    return output == "video" ? "Record Visual Effect Video" : "Bake Visual Effect";
}

bool planVfxBake(const vfx::VfxDocument& document, const std::string& relative, const VfxBakeSettings& settings, VfxBakePlan& plan,
                 std::string& error) {
    plan = VfxBakePlan();
    VfxBakeSettings s = settings;
    if (!isVfxBakeOutput(s.output)) {
        error = "output is sprite_sheet, sequence, still, baked or video (none: the sheet image, nothing written).";
        return false;
    }
    const fs::path effect = FileUtils::pathFromUtf8(relative);
    plan.relative = relative;
    plan.stem = effect.stem().string();
    VfxCaptureRequest& capture = plan.capture;
    capture.path = relative;
    capture.hasDocument = true;
    capture.document = document;
    capture.start = s.start;
    capture.end = s.end;
    double fps = s.fps;
    if (!(capture.start >= 0.0) || (capture.end >= 0.0 && capture.end <= capture.start)) {
        error = "start and end are seconds of the clip, end after start.";
        return false;
    }
    // the default range is the whole run (vfxRunEnd), as the capture takes it
    const double span = (capture.end >= 0.0 ? capture.end : vfxRunEnd(VfxTimingTable::compute(document))) - capture.start;
    if (s.hasFrames) {
        if (s.frames < 1 || s.frames > VfxSheetWriter::MAX_FRAMES || !(span > 0.0)) {
            error = "frames is 1 to 256 over a range after start.";
            return false;
        }
        fps = s.frames / span;
        capture.end = capture.start + span;
    }
    if (!(fps > 0.0) || fps > 60.0) {
        error = "fps is 1 to 60.";
        return false;
    }
    if (s.output == "still") capture.end = capture.start + 1.0 / fps;
    capture.fps = fps;
    s.fps = fps;
    if (s.output != "still" && span * fps > VfxSheetWriter::MAX_FRAMES + 0.5) {
        error = "That is " + std::to_string(static_cast<int>(std::ceil(span * fps))) + " frames; a bake holds at most 256: lower fps, give "
                "frames, or bake a shorter range (start, end).";
        return false;
    }
    if (s.cellWidth < 16 || s.cellWidth > 1024 || s.cellHeight < 16 || s.cellHeight > 1024) {
        error = "cell is 16 to 1024 pixels.";
        return false;
    }
    const bool video = s.output == "video";
    // a movie's 4:2:0 colour needs even sides
    if (video && s.cellWidth % 2) s.cellWidth++;
    if (video && s.cellHeight % 2) s.cellHeight++;
    capture.cellWidth = s.cellWidth;
    capture.cellHeight = s.cellHeight;
    if (s.view != "front" && s.view != "three_quarter" && s.view != "side" && s.view != "top") {
        error = "view is front, three_quarter, side or top.";
        return false;
    }
    capture.view = s.view;
    capture.includeLook = s.includeLook;
    capture.look = s.look;
    capture.background = s.background.empty() ? document.preview.background : s.background;
    capture.opaque = video;

    if (s.name.empty()) s.name = plan.stem;
    if (video) {
        for (const char* extension : {".mp4", ".mov"}) {
            if (vfxBakeEndsWith(s.name, extension)) {
                s.mov = std::string(extension) == ".mov";
                s.name.resize(s.name.size() - std::string(extension).size());
            }
        }
    }
    error = VfxSheetWriter::validateName(s.name);
    if (!error.empty()) {
        error = "name: " + error;
        return false;
    }
    const std::string effectFolder = effect.parent_path().generic_string();
    if (!s.hasFolder) s.folder = effectFolder;
    s.hasFolder = true;
    if (s.output == "baked" && (s.name != plan.stem || s.folder != effectFolder))
        plan.notes.push_back("The Baked render mode and stale_bake read " + plan.stem + vfx::VFX_BAKE_JSON_SUFFIX + " beside the effect; this bake is elsewhere.");
    plan.settings = s;
    return true;
}

bool vfxBakeFiles(const VfxBakePlan& plan, const VfxCapture& capture, const TitleFlipbookBudget& budget, VfxBakeOutputFiles& out,
                  std::string& error) {
    out = VfxBakeOutputFiles();
    const std::string& output = plan.settings.output;
    if (output == "video") {
        error = "A video is encoded from its frames, not written as sheets. Nothing was written.";
        return false;
    }
    if (capture.frames.empty()) {
        error = "The capture of " + plan.relative + " made no frames. Nothing was written.";
        return false;
    }
    out.frames = static_cast<int>(capture.frames.size());
    out.width = capture.frames.front().getWidth();
    out.height = capture.frames.front().getHeight();
    out.warnings = plan.notes;
    out.warnings.insert(out.warnings.end(), capture.warnings.begin(), capture.warnings.end());

    std::string why;
    // the picture of the run: every frame on one grid (one frame for a still)
    if (output == "still") {
        out.sheet = capture.frames.front();
        out.layout.columns = out.layout.rows = 1;
        out.layout.cellWidth = out.width;
        out.layout.cellHeight = out.height;
    } else if (!VfxSheetWriter::composeSpriteSheet(capture.frames, out.sheet, out.layout, why)) {
        error = why + " Nothing was written.";
        return false;
    }
    out.sizedWidth = out.layout.width();
    out.sizedHeight = out.layout.height();
    const std::string& folder = plan.settings.folder;
    const std::string& name = plan.settings.name;
    bool made = true;
    if (output == "sprite_sheet") {
        std::vector<std::string> sheetWarnings;
        made = VfxSheetWriter::spriteSheetFiles(folder, name, capture.frames, out.files, sheetWarnings, why);
        out.warnings.insert(out.warnings.end(), sheetWarnings.begin(), sheetWarnings.end());
    } else if (output == "sequence") {
        made = VfxSheetWriter::sequenceFiles(folder, name, capture.frames, out.files, why);
    } else if (output == "still") {
        made = VfxSheetWriter::stillFiles(folder, name, capture.frames.front(), out.files, why);
    } else if (output == "baked") {
        VfxBakedInfo info;
        info.fps = plan.capture.fps;
        info.originX = capture.originX;
        info.originY = capture.originY;
        info.worldSize = capture.worldSize;
        info.additive = capture.additive;
        info.recipe = capture.recipe;
        info.view = plan.settings.view;
        info.cellWidth = plan.settings.cellWidth;
        info.cellHeight = plan.settings.cellHeight;
        info.look = capture.look;
        VfxBakedPacking packing;
        made = VfxSheetWriter::bakedFiles(folder, name, capture.frames, info, out.files, &packing, why);
        if (made) {
            out.baked = true;
            out.bakedWidth = out.sizedWidth = packing.image.getWidth();
            out.bakedHeight = out.sizedHeight = packing.image.getHeight();
            out.distinctFrames = packing.cells.size();
        }
    }
    if (!made) {
        out.files.clear();
        error = "Nothing was written: " + why;
        return false;
    }
    if (output != "sequence") out.sizes = VfxSheetWriter::sizeReport(out.sizedWidth, out.sizedHeight, budget);
    return true;
}

TitleFlipbookBudget vfxBakeBudget(Project* project) {
    TitleFlipbookBudget budget;
    if (!project) return budget;
    const VfxQaSettings& qa = project->getVfxQaSettings();
    budget.desktop = qa.bakeMibDesktop;
    budget.mobile = qa.bakeMibMobile;
    budget.androidEtc2 = qa.bakeMibMobile;
    budget.web = qa.bakeMibWeb;
    return budget;
}

std::string vfxFfmpegMissingMessage(const std::string& why) {
    return "Movie needs FFmpeg with an H.264 encoder (" + why + "): set it in Preferences > External Tools > FFmpeg, or bake a sequence. "
           "Nothing was written.";
}

std::string vfxVideoRefusal(bool mov) {
    const recorder::FfmpegInfo& info = recorder::RecorderSession::get().ffmpeg();
    if (!info.probed) return std::string();
    if (info.path.empty() || (!mov && info.h264.empty())) return vfxFfmpegMissingMessage(info.why);
    if (mov && !info.proRes) return "MOV (ProRes 422 HQ) needs FFmpeg with prores_ks. Nothing was written.";
    return std::string();
}

VfxBakeStatus vfxBakeStatus(const vfx::VfxDocument& document, bool exists, std::string_view indexText) {
    if (!exists) return VfxBakeStatus::None;
    vfx::BakedSheet sheet;
    if (!vfx::readBakedSheet(indexText, sheet, nullptr)) return VfxBakeStatus::Unreadable;
    return sheet.recipe == vfx::bakeRecipeHash(document) ? VfxBakeStatus::Current : VfxBakeStatus::Stale;
}

VfxBakeStatus vfxBakeStatusOnDisk(Project* project, const vfx::VfxDocument& document, const std::string& relative) {
    if (!project) return VfxBakeStatus::None;
    const fs::path index = project->getProjectPath() / FileUtils::pathFromUtf8(vfx::bakeIndexPath(relative));
    std::error_code ec;
    if (!fs::is_regular_file(index, ec)) return VfxBakeStatus::None;
    std::ifstream in(index, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return vfxBakeStatus(document, true, text.str());
}

// ---------------------------------------------------------------- the run

VfxBakeRun::VfxBakeRun(Project* owner, VfxBakePlan plan) : project(owner), planned(std::move(plan)) {}

VfxBakeRun::~VfxBakeRun() = default;

void VfxBakeRun::fail(const std::string& sentence) {
    failure = sentence;
    current = State::Failed;
}

bool VfxBakeRun::resolveRange() {
    const VfxCaptureRequest& c = planned.capture;
    rangeStart = std::max(0.0, c.start);
    fps = c.fps;
    double end = c.end;
    if (end < 0.0) {
        // the range captureVfxFrames takes for the whole effect: its duration, and a one-shot's last particles (R43)
        VfxPreviewRequest request;
        request.path = c.path;
        request.hasDocument = c.hasDocument;
        request.document = c.document;
        request.frames = 0;
        VfxRunInputs inputs;
        std::string why;
        if (!buildVfxRunInputs(project, request, inputs, why)) {
            fail("The capture of " + planned.relative + " failed: " + why + " Nothing was written.");
            return false;
        }
        end = vfxRunEnd(VfxTimingTable::compute(inputs.document, inputs.resolve));
    }
    if (!(end > rangeStart) || !(fps > 0.0)) {
        fail("The capture of " + planned.relative + " failed: the range is empty (end is after start). Nothing was written.");
        return false;
    }
    const double count = std::ceil((end - rangeStart) * fps - 1e-6);
    if (count > (double)VfxSheetWriter::MAX_FRAMES) {
        char text[200];
        std::snprintf(text, sizeof(text), "%.0f frames at %.3g fps over %.3g s: at most %d. Lower fps or the range.", count, fps, end - rangeStart,
                      VfxSheetWriter::MAX_FRAMES);
        fail("The capture of " + planned.relative + " failed: " + text + " Nothing was written.");
        return false;
    }
    total = std::max(1, (int)count);
    resolved = true;
    return true;
}

bool VfxBakeRun::captureChunk() {
    const int from = framesCaptured();
    const int to = std::min(total, from + FRAMES_PER_STEP);
    // a part of the range: the renderer frames the whole run from its bounds and seeks each time, so
    // the parts are the frames one capture of the whole range would draw
    VfxCaptureRequest request = planned.capture;
    request.start = rangeStart + (double)from / fps;
    request.end = rangeStart + (double)to / fps;
    VfxCapture part;
    std::string why;
    if (!captureVfxFrames(project, request, part, why)) {
        if (vfxBakeNotReady(why) && ++waited < WAIT_STEPS) return true;
        fail("The capture of " + planned.relative + " failed: " + (why.empty() ? std::string("no frames") : why) + " Nothing was written.");
        return false;
    }
    if (part.frames.empty()) {
        fail("The capture of " + planned.relative + " failed: no frames Nothing was written.");
        return false;
    }
    waited = 0;
    if (from == 0) {
        captured.originX = part.originX;
        captured.originY = part.originY;
        captured.worldSize = part.worldSize;
        captured.additive = part.additive;
        captured.recipe = part.recipe;
        captured.look = part.look;
        captured.warnings = part.warnings;
    }
    const size_t wanted = (size_t)(to - from);
    for (size_t i = 0; i < part.frames.size() && i < wanted; i++) captured.frames.push_back(std::move(part.frames[i]));
    return true;
}

void VfxBakeRun::finishCapture() {
    if (planned.settings.output != "video") {
        std::string why;
        if (!vfxBakeFiles(planned, captured, vfxBakeBudget(project), made, why)) {
            fail(why);
            return;
        }
        current = State::Ready;
        return;
    }
    const int width = captured.frames.front().getWidth(), height = captured.frames.front().getHeight();
    const uint64_t bytes = static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4u * captured.frames.size();
    if (bytes > VFX_BAKE_MAX_VIDEO_BYTES) {
        fail("That is " + std::to_string(bytes >> 20) + " MiB of frames: lower fps, frames or cell. Nothing was written.");
        return;
    }
    std::string raw;
    raw.reserve(static_cast<size_t>(bytes));
    for (const PoseImage& frame : captured.frames) raw.append(reinterpret_cast<const char*>(frame.data()), frame.getPixels().size());
    made.frames = static_cast<int>(captured.frames.size());
    made.width = width;
    made.height = height;
    made.warnings = planned.notes;
    made.warnings.insert(made.warnings.end(), captured.warnings.begin(), captured.warnings.end());
    video = std::make_shared<Video>();
    vfxBakeEncode(video, std::move(raw), width, height, static_cast<int>(std::lround(fps)), planned.settings.mov);
    current = State::Encoding;
}

bool VfxBakeRun::step() {
    if (finished()) return true;
    if (current == State::Capturing) {
        if (!resolved && !resolveRange()) return true;
        if (!captureChunk()) return true;
        if (framesCaptured() >= total) finishCapture();
        return finished();
    }
    // Encoding
    if (!video->done) return false;
    if (!video->ok) {
        fail(video->error);
        return true;
    }
    const std::string& folder = planned.settings.folder;
    const std::string file = (folder.empty() ? std::string() : folder + "/") + planned.settings.name + (planned.settings.mov ? ".mov" : ".mp4");
    made.files = {VfxBakeFile{file, std::move(video->bytes)}};
    video.reset();
    current = State::Ready;
    return true;
}

bool VfxBakeRun::commit(bool overwrite) {
    if (current != State::Ready) {
        failure = current == State::Done ? "These files are written already." : "The bake has not finished. Nothing was written.";
        return false;
    }
    if (made.files.empty()) {
        current = State::Done;
        return true;
    }
    std::string why;
    if (!VfxSheetWriter::commit(project, made.files, overwrite, vfxBakeStepName(planned.settings.output), why)) {
        failure = "Nothing was written: " + why;
        return false;
    }
    failure.clear();
    current = State::Done;
    return true;
}

void VfxBakeRun::cancel() {
    if (finished()) return;
    // a running encoder finishes into its own state, which nothing reads any more
    video.reset();
    fail("Cancelled; nothing was written.");
}

double VfxBakeRun::progress() const {
    const bool movie = planned.settings.output == "video";
    switch (current) {
        case State::Capturing:
            return total > 0 ? (movie ? 0.7 : 1.0) * (double)framesCaptured() / (double)total : 0.0;
        case State::Encoding:
            return 0.8;
        case State::Ready:
        case State::Done:
        case State::Failed:
            return 1.0;
    }
    return 0.0;
}

std::string VfxBakeRun::phase() const {
    switch (current) {
        case State::Capturing:
            if (waited > 0) return "Waiting for shaders and textures";
            return "Capturing " + std::to_string(framesCaptured()) + " / " + std::to_string(total);
        case State::Encoding:
            return "Encoding through FFmpeg";
        case State::Ready:
            return "Ready to write";
        case State::Done:
            return "Written";
        case State::Failed:
            return "Failed";
    }
    return std::string();
}

}

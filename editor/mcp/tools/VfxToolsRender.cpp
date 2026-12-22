// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The `vfx` group's renders (docs/specs/VFX-visual-effects.md R43-R46, R90, R92-R97): preview_vfx
// (the filmstrip, the effect report and its checks, `try` and `compare` rows, scene mode),
// bake_vfx (the one bake of vfx/VfxBake.h the Designer's Bake panel runs: the four outputs as one undo
// step, and a video through FFmpeg),
// list_vfx_library's sheet and edit_vfx's preview. Every image comes from the one preview renderer
// (vfx/VfxPreviewRender.h) and every report from the one request builder (vfx/VfxReport.h), so the
// Designer, the Inspector and `check --vfx` show the same numbers. Renders run as jobs on the main
// thread (one editor frame each); a video's encoder runs on a thread of its own.

#include "McpTools.h"
#include "mcp/tools/VfxToolsShared.h"

#include "App.h"
#include "EditorHost.h"
#include "Project.h"
#include "PostProcessingPresets.h"
#include "command/UndoOrigin.h"
#include "io/watch/FileWatchService.h"
#include "mcp/McpContext.h"
#include "mcp/McpJobs.h"
#include "mcp/McpRefs.h"
#include "util/Base64.h"
#include "util/FileUtils.h"
#include "util/NearestName.h"
#include "util/QaChecks.h"
#include "util/SafeWrite.h"
#include "vfx/VfxBake.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxPreviewRender.h"
#include "vfx/VfxSheetWriter.h"
#include "vfx/VisualEffectDocument.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <optional>

namespace jasperengine::editor::mcp::vfxtools {

namespace fs = std::filesystem;
using vfxedit::VfxFilmstrip;
using vfxedit::VfxPreviewRequest;
using vfxedit::VfxRunInputs;
using vfxedit::VfxSheetWriter;
using vfxedit::VisualEffectDocument;

// ==================================================================== shared

bool pngImage(const PoseImage& image, ToolImage& out, std::vector<uint8_t>* png) {
    std::vector<uint8_t> bytes;
    if (image.isEmpty() || !image.encodePng(bytes)) return false;
    out.data = Base64::encode(bytes.data(), bytes.size());
    out.mimeType = "image/png";
    if (png) *png = std::move(bytes);
    return true;
}

bool resolveSavePath(Project* project, const std::string& given, fs::path& target, std::string& error) {
    if (FileUtils::pathFromUtf8(given).extension() != ".png") {
        error = "save_path must be a project-relative .png path.";
        return false;
    }
    if (!McpRefs::resolveProjectWritePath(project, given, target, error, false)) {
        error = "save_path: " + error;
        return false;
    }
    return true;
}

bool writePng(Project* project, const fs::path& target, const std::vector<uint8_t>& png, std::string& error) {
    std::error_code ec;
    // the call's own write and the folders it makes: not outside changes for the watcher
    fs::path created = target;
    while (created.has_parent_path() && created.parent_path() != created && !fs::exists(created.parent_path(), ec)) created = created.parent_path();
    ScopedExpectedWrite expected(created, created != target);
    if (!safewrite::writeFileResolvedBeneath(McpRefs::rootFor(project, target), target, std::string(png.begin(), png.end()), error)) return false;
    for (fs::path dir = target.parent_path(); created != target; dir = dir.parent_path()) {
        expected.reported(dir);
        if (dir == created || !dir.has_parent_path() || dir.parent_path() == dir) break;
    }
    expected.reported(target);
    return true;
}

bool readViewArgs(const Json& args, VfxPreviewRequest& request, std::string& error) {
    static const std::vector<std::string> views = {"three_quarter", "front", "side", "top"};
    static const std::vector<std::string> platforms = {"mobile", "web", "desktop"};
    request.view = args.value("view", request.view);
    if (std::find(views.begin(), views.end(), request.view) == views.end()) {
        error = "view is three_quarter, front, side or top.";
        return false;
    }
    request.background = args.value("background", request.background);
    const std::vector<std::string>& backgrounds = vfx::previewBackgrounds();
    if (std::find(backgrounds.begin(), backgrounds.end(), request.background) == backgrounds.end()) {
        error = "background is dark, light, checker, sky or plates.";
        return false;
    }
    request.platform = args.value("platform", request.platform);
    if (std::find(platforms.begin(), platforms.end(), request.platform) == platforms.end()) {
        error = "platform is mobile, web or desktop.";
        return false;
    }
    const std::string look = args.value("look", std::string());
    if (!look.empty()) {
        const PostProcessingPreset* preset = findPostProcessingPreset(look);
        if (!preset || !preset->isLook()) {
            std::vector<std::string> ids;
            for (const PostProcessingPreset* l : listPostProcessingPresets(PostProcessingPresetFilter::LOOKS)) ids.push_back(l->id);
            const std::string nearest = NearestIdentifier(look, ids);
            error = "look: no Look '" + look + "' (list_vfx_library {kind: 'looks'} lists them)." +
                    (nearest.empty() ? std::string() : " Did you mean '" + nearest + "'?");
            return false;
        }
        request.look = preset->id;
    }
    if (args.contains("seed")) {
        if (!args["seed"].is_number_integer() || args["seed"].get<int64_t>() < 0) {
            error = "seed is a whole number, 0 or more (0: the effect's own).";
            return false;
        }
        request.seed = static_cast<uint32_t>(args["seed"].get<int64_t>());
    }
    return true;
}

namespace {

    struct VfxpTickState {
        std::weak_ptr<McpJob> job;
        std::function<bool(VfxTaskResult&)> tick;
        std::shared_ptr<VfxTaskResult> result;
        CallPtr call;
        App* app = nullptr;
    };

    // one tick per editor frame until the tick says it is done (each frame enqueues anew)
    void vfxpScheduleTick(const std::shared_ptr<VfxpTickState>& s) {
        s->app->requestRedraw();
        getEditorHost().enqueueMainThreadTask([s]() {
            JobPtr live = s->job.lock();
            if (!live || live->finished()) return;
            // the call's write scope and undo attribution, as a handler has them
            McpWriteScope writeScope;
            std::optional<UndoOriginScope> origin;
            if (s->call->attributed()) origin.emplace(s->call->getUndoOrigin());
            bool done = false;
            try {
                if (live->cancelRequested()) {
                    live->markCancelled("Cancelled; nothing was written.");
                    return;
                }
                done = s->tick(*s->result);
            } catch (const std::exception& e) {
                if (!live->finished()) live->fail(std::string("Failed; nothing was written: ") + e.what());
                return;
            }
            if (!done) {
                vfxpScheduleTick(s);
                return;
            }
            live->setImages(s->result->images);
            if (s->result->ok) live->succeed(s->result->text, s->result->structured);
            else live->fail(s->result->text, s->result->structured);
        });
    }

    double vfxpRound(double value) {
        return std::round(value * 1000.0) / 1000.0;
    }

    Json vfxpImageJson(const VfxFilmstrip& film) {
        Json cells = Json::array();
        for (const vfxedit::VfxFilmstripCell& c : film.cells) {
            Json cell = {{"t", vfxpRound(c.time)}, {"row", c.row}, {"col", c.col}};
            if (!c.layer.empty()) cell["layer"] = c.layer;
            if (!c.label.empty()) cell["label"] = c.label;
            cells.push_back(cell);
        }
        return {{"width", film.image.getWidth()}, {"height", film.image.getHeight()}, {"cells", cells}};
    }

    // a run that finishes after another project was opened writes nothing
    bool vfxpSameProject(McpContext* ctx, Project* project, const fs::path& root) {
        return ctx->project() == project && project && project->getProjectPath() == root;
    }

    // the layers of `after` that `before` lacks, lacks of it, or holds otherwise
    Json vfxpLayerDiff(const vfx::VfxDocument& before, const vfx::VfxDocument& after) {
        Json added = Json::array(), removed = Json::array(), changed = Json::array();
        for (const auto& l : after.layers) {
            const vfx::Layer* old = before.layers.find(l.id);
            if (!old) added.push_back(l.id);
            else if (vfx::VfxCodec::layerToJson(*old) != vfx::VfxCodec::layerToJson(l.value)) changed.push_back(l.id);
        }
        for (const auto& l : before.layers) {
            if (!after.layers.find(l.id)) removed.push_back(l.id);
        }
        Json out = {{"added", added}, {"removed", removed}, {"changed", changed}};
        if (before.duration != after.duration) out["duration"] = {vfxpRound(before.duration), vfxpRound(after.duration)};
        return out;
    }

    // the analytic report of a variant (no pixels: its pixel checks SKIP)
    Json vfxpVariantRow(Project* project, const VfxPreviewRequest& base, const vfxedit::VfxVariant& variant, int row) {
        VfxPreviewRequest request = base;
        request.hasDocument = true;
        request.document = variant.document;
        request.frames = 0;
        request.times.clear();
        VfxRunInputs inputs;
        std::string error;
        Json out = {{"row", row}, {"label", variant.label}};
        if (!vfxedit::buildVfxRunInputs(project, request, inputs, error)) {
            out["error"] = error;
            return out;
        }
        const Json report = vfxedit::buildVfxReport(inputs);
        Json fails = Json::array();
        for (const Json& check : report["checks"]) {
            if (check.value("status", "") == "FAIL") fails.push_back(check.value("id", ""));
        }
        out["verdict"] = report.value("verdict", "");
        out["state_hash"] = report.value("state_hash", "");
        out["fails"] = fails;
        return out;
    }

    Json vfxpSizeJson(const std::vector<vfxedit::VfxBakeSizeRow>& rows) {
        Json out = Json::array();
        for (const vfxedit::VfxBakeSizeRow& r : rows) {
            out.push_back({{"family", r.family}, {"bytes", r.bytes}, {"mib", std::round(r.mib * 100.0) / 100.0},
                           {"budget_mib", r.budgetMiB}, {"over", r.over}});
        }
        return out;
    }

} // namespace

void runVfxTicks(const CallPtr& call, const std::string& kind, const std::string& title, std::function<bool(VfxTaskResult& result)> tick) {
    McpContext& ctx = call->ctx();
    JobPtr job = ctx.jobs().create(kind, title);
    job->setProgress(0.0, "rendering");
    auto state = std::make_shared<VfxpTickState>();
    state->job = job;
    state->tick = std::move(tick);
    state->result = std::make_shared<VfxTaskResult>();
    state->call = call;
    state->app = &ctx.app();
    vfxpScheduleTick(state);
    const Json& args = call->args();
    std::shared_ptr<VfxTaskResult> result = state->result;
    replyWhenJobDone(call, job, args.value("wait", true), args.value("timeout_seconds", 120.0), [result](const McpJob& finished) {
        Json structured = finished.result();
        structured["job_id"] = finished.id();
        structured["status"] = jobStatusName(finished.status());
        const std::string text = result->text.empty() ? finished.message() : result->text;
        ToolResult reply = finished.status() == JobStatus::Succeeded ? ToolResult::success(text, structured) : ToolResult::error(text, structured);
        reply.images = finished.images();
        return reply;
    });
}

void runVfxTask(const CallPtr& call, const std::string& kind, const std::string& title, std::function<VfxTaskResult()> work) {
    // the renderer keeps its scene between calls: called again, a waiting render goes on
    auto waitingSince = std::make_shared<std::optional<std::chrono::steady_clock::time_point>>();
    runVfxTicks(call, kind, title, [work, waitingSince](VfxTaskResult& result) {
        result = work();
        if (!result.notReady) return true;
        const auto now = std::chrono::steady_clock::now();
        if (!*waitingSince) *waitingSince = now;
        return std::chrono::duration<double>(now - **waitingSince).count() >= VFX_NOT_READY_SECONDS;
    });
}

// ==================================================================== preview_vfx

void previewVfxTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    std::string error;
    const std::string mode = args.value("mode", std::string("asset"));
    if (mode != "asset" && mode != "scene") {
        call->fail("mode is asset (the .vfx alone) or scene (an entity's Visual Effect through its scene's camera).");
        return;
    }
    const bool sceneMode = mode == "scene";
    uint32_t sceneId = 0;
    Entity entity = NULL_ENTITY;
    if (sceneMode) {
        if (!args.contains("entity")) {
            call->fail("mode scene renders a GameObject's Visual Effect: give entity (and scene when it is not the selected one).");
            return;
        }
        SceneProject* sceneProject = McpRefs::resolveScene(project, args.contains("scene") ? args["scene"] : Json(), error);
        if (!sceneProject) {
            call->fail(error);
            return;
        }
        if (!sceneProject->scene) {
            call->fail(McpRefs::notOpenError(project, *sceneProject));
            return;
        }
        entity = McpRefs::resolveEntity(sceneProject, args["entity"], error);
        if (entity == NULL_ENTITY) {
            call->fail(error);
            return;
        }
        sceneId = sceneProject->id;
        if (args.contains("try") || args.contains("compare")) {
            call->fail("try and compare render the asset: drop mode scene and give path.");
            return;
        }
    } else if (args.contains("entity")) {
        call->fail("entity needs mode: scene (its scene's camera and post-processing); for the effect alone give path.");
        return;
    }

    VfxPreviewRequest request;
    fs::path absolute;
    std::string relative;
    std::shared_ptr<VisualEffectDocument> document;
    if (args.contains("path") || !sceneMode) {
        if (!resolveVfxPath(project, args.value("path", std::string()), true, absolute, relative, error)) {
            call->fail(error);
            return;
        }
        document = keptDocument(project, absolute, error);
        if (!document) {
            call->fail(relative + ": " + error);
            return;
        }
        request.path = relative;
    }
    request.frames = args.value("frames", 6);
    if (args.contains("times")) {
        for (const Json& t : args["times"]) {
            if (!t.is_number()) {
                call->fail("times are seconds of the clip (numbers).");
                return;
            }
            request.times.push_back(t.get<double>());
        }
    }
    request.layers = args.value("layers", false);
    request.overdrawMap = args.value("overdraw_map", false);
    request.failOn = args.value("fail_on", std::string());
    if (!readViewArgs(args, request, error)) {
        call->fail(error);
        return;
    }
    // scene mode without a path: the renderer reads the component's effect
    VfxPreviewRequest checked = request;
    if (checked.path.empty()) checked.hasDocument = true;
    error = vfxedit::validateVfxRequest(checked);
    if (!error.empty()) {
        call->fail(error);
        return;
    }
    fs::path saveTarget;
    if (args.contains("save_path") && !resolveSavePath(project, args.value("save_path", std::string()), saveTarget, error)) {
        call->fail(error);
        return;
    }

    // try and compare: the rows to render beside the current effect
    std::vector<vfxedit::VfxVariant> variants;
    Json compareJson;
    if (args.contains("compare")) {
        const std::string compare = args.value("compare", std::string());
        std::string kept;
        for (uint64_t r : keptRevisions(*document)) kept += (kept.empty() ? "" : ", ") + std::to_string(r);
        if (compare.rfind("rev:", 0) != 0) {
            call->fail("compare is rev:<n>, a revision of this effect this editor session kept (kept: " + (kept.empty() ? "none" : kept) + ").");
            return;
        }
        const uint64_t rev = std::strtoull(compare.c_str() + 4, nullptr, 10);
        std::string text;
        if (!revisionText(*document, rev, text)) {
            call->fail("compare: rev " + std::to_string(rev) + " is not kept (kept: " + (kept.empty() ? "none" : kept) +
                       "): the tools keep the revisions they saw in this editor session; get_vfx shows the current rev.");
            return;
        }
        vfx::VfxDocument older;
        std::vector<vfx::Issue> issues;
        if (!vfx::VfxCodec::read(text, older, issues)) {
            call->fail("compare: rev " + std::to_string(rev) + " does not read any more.");
            return;
        }
        compareJson = {{"against", compare}, {"rev", document->rev()}, {"layers", vfxpLayerDiff(older, document->doc())}};
        variants.push_back({"rev " + std::to_string(rev), older});
    }
    if (args.contains("try")) {
        const Json& tries = args["try"];
        if (!tries.is_array() || tries.empty() || tries.size() > 6) {
            call->fail("try holds 1 to 6 batches {label?, ops}.");
            return;
        }
        const vfxedit::VfxOpContext context = opContext(project, relative);
        for (size_t i = 0; i < tries.size(); i++) {
            // a batch: its ops, or {label, ops}
            const Json& batch = tries[i];
            const bool labelled = batch.is_object() && batch.contains("ops") && batch["ops"].is_array();
            if (!batch.is_array() && !labelled) {
                call->fail("try[" + std::to_string(i) + "] is a list of ops or {label?, ops: [...]}. Nothing was rendered.");
                return;
            }
            vfxedit::VfxVariant variant;
            variant.label = labelled ? batch.value("label", "try " + std::to_string(i + 1)) : "try " + std::to_string(i + 1);
            variant.document = document->doc();
            vfxedit::VfxOpResult applied;
            if (!vfxedit::applyOps(variant.document, toOrdered(labelled ? batch["ops"] : batch), context, applied)) {
                call->fail("try[" + std::to_string(i) + "] " + vfxedit::vfxOpErrorText(applied.error) + " Nothing was rendered.",
                           {{"error", opErrorJson(applied.error)}, {"try", i}});
                return;
            }
            variants.push_back(std::move(variant));
        }
    }
    if (!variants.empty()) {
        vfxedit::VfxVariant now;
        now.label = "now";
        now.document = document->doc();
        variants.insert(variants.begin() + (compareJson.is_null() ? 0 : 1), std::move(now));
    }

    const std::string scope = relative.empty() ? "the Visual Effect of entity " + std::to_string(static_cast<uint64_t>(entity)) : relative;
    const std::string failOn = request.failOn;

    // the report alone: no image, no job
    if (!sceneMode && variants.empty() && request.frames == 0 && request.times.empty()) {
        VfxRunInputs inputs;
        if (!vfxedit::buildVfxRunInputs(project, request, inputs, error)) {
            call->fail(error);
            return;
        }
        Json report = vfxedit::buildVfxReport(inputs);
        vfxedit::vfxFailRounds().record(relative, report["checks"]);
        std::string text = vfxedit::vfxReportText(relative, report);
        if (!saveTarget.empty()) text += "\nframes 0: no filmstrip, nothing saved.";
        ToolResult reply;
        reply.text = text;
        reply.isError = qa::reaches(report.value("verdict", ""), failOn);
        reply.structured = std::move(report);
        call->reply(reply);
        return;
    }

    McpContext* ctx = &call->ctx();
    const fs::path root = project->getProjectPath();
    runVfxTask(call, "preview_vfx", "Preview Visual Effect " + scope,
               [ctx, project, root, request, sceneMode, sceneId, entity, scope, variants, compareJson, saveTarget, failOn]() {
        VfxTaskResult result;
        if (!vfxpSameProject(ctx, project, root)) {
            result.ok = false;
            result.text = "Another project was opened during the preview of " + scope + "; nothing was written.";
            return result;
        }
        std::string error;
        VfxRunInputs inputs;
        VfxFilmstrip film;
        Json report;
        Json variantRows = Json::array();
        bool rendered = false;
        if (!variants.empty()) {
            // the rows: the analytic report of each, the image of all
            VfxPreviewRequest base = request;
            base.frames = 0;
            base.times.clear();
            if (!vfxedit::buildVfxRunInputs(project, base, inputs, error)) {
                result.ok = false;
                result.text = error;
                return result;
            }
            for (size_t i = 0; i < variants.size(); i++) variantRows.push_back(vfxpVariantRow(project, request, variants[i], static_cast<int>(i)));
            rendered = vfxedit::renderVfxVariants(project, request, variants, film, error);
        } else if (sceneMode) {
            if (!request.path.empty() && !vfxedit::buildVfxRunInputs(project, request, inputs, error)) {
                result.ok = false;
                result.text = error;
                return result;
            }
            rendered = vfxedit::renderVfxSceneFilmstrip(project, sceneId, entity, request, inputs, film, error);
        } else {
            if (!vfxedit::buildVfxRunInputs(project, request, inputs, error)) {
                result.ok = false;
                result.text = error;
                return result;
            }
            rendered = vfxedit::renderVfxFilmstrip(project, request, inputs, film, error);
        }
        if (!rendered) {
            result.ok = false;
            result.notReady = vfxNotReady(error);
            result.text = "The preview of " + scope + " failed: " + error;
            return result;
        }
        report = vfxedit::buildVfxReport(inputs);
        const std::string roundsScope = inputs.path.empty() ? scope : inputs.path;
        vfxedit::vfxFailRounds().record(roundsScope, report["checks"]);
        std::string text = vfxedit::vfxReportText(scope, report);
        if (!variantRows.empty()) {
            report["variants"] = variantRows;
            text += "\nRows (top to bottom), analytic checks only (pixel checks SKIP; preview without try or compare to judge them):";
            for (const Json& row : variantRows) {
                text += "\n" + std::to_string(row.value("row", 0)) + " " + row.value("label", "") + ": " + row.value("verdict", row.value("error", ""));
            }
        }
        if (!compareJson.is_null()) report["compare"] = compareJson;
        std::vector<uint8_t> png;
        ToolImage image;
        if (pngImage(film.image, image, &png)) {
            report["image"] = vfxpImageJson(film);
            if (!saveTarget.empty()) {
                if (!writePng(project, saveTarget, png, error)) {
                    result.ok = false;
                    result.text = "Could not write the filmstrip to " + project->normalizeToProjectRelative(saveTarget).generic_string() + ": " + error;
                    return result;
                }
                report["saved_to"] = project->normalizeToProjectRelative(saveTarget).generic_string();
                text += "\nSaved to " + report["saved_to"].get<std::string>() + ".";
            }
            result.images.push_back(image);
        } else if (!saveTarget.empty()) {
            text += "\nNo filmstrip, nothing saved.";
        }
        result.ok = !qa::reaches(report.value("verdict", ""), failOn);
        result.text = text;
        result.structured = std::move(report);
        return result;
    });
}

// ==================================================================== list_vfx_library sheet, edit_vfx preview

void renderLibrarySheet(const CallPtr& call, std::vector<vfxedit::VfxVariant> variants, Json structured, const std::string& text) {
    Project* project = call->ctx().project();
    VfxPreviewRequest request;
    request.hasDocument = true;
    request.document = variants.front().document;
    request.frames = 4;
    request.cellSize = 128;
    runVfxTask(call, "list_vfx_library", "Library sheet", [project, request, variants, structured, text]() {
        VfxTaskResult result;
        VfxFilmstrip film;
        std::string error;
        ToolImage image;
        if (!vfxedit::renderVfxVariants(project, request, variants, film, error) || !pngImage(film.image, image)) {
            result.ok = false;
            result.notReady = vfxNotReady(error);
            result.text = "The sheet did not render: " + (error.empty() ? std::string("no image") : error);
            return result;
        }
        result.structured = structured;
        result.structured["image"] = vfxpImageJson(film);
        result.images.push_back(image);
        result.text = text;
        return result;
    });
}

void replyWithPreview(const CallPtr& call, const std::string& relative, const vfx::VfxDocument& document, const Json& preview, Json structured,
                      const std::string& text) {
    Project* project = call->ctx().project();
    VfxPreviewRequest request;
    request.path = relative;
    request.hasDocument = true;
    request.document = document;
    request.frames = 4;
    request.cellSize = 128;
    if (preview.is_object()) {
        request.frames = preview.value("frames", 4);
        if (preview.contains("times") && preview["times"].is_array()) {
            for (const Json& t : preview["times"]) {
                if (t.is_number()) request.times.push_back(t.get<double>());
            }
        }
    }
    // the edit is done: a preview that cannot run says why beside it
    const std::string problem = vfxedit::validateVfxRequest(request);
    if (!problem.empty() || (request.frames == 0 && request.times.empty())) {
        if (!problem.empty()) structured["preview"] = {{"error", problem}};
        call->ok(text, structured);
        return;
    }
    runVfxTask(call, "edit_vfx", "Preview Visual Effect " + relative, [project, request, structured, text]() {
        VfxTaskResult result;
        result.text = text;
        result.structured = structured;
        VfxRunInputs inputs;
        VfxFilmstrip film;
        std::string error;
        ToolImage image;
        if (!vfxedit::buildVfxRunInputs(project, request, inputs, error) || !vfxedit::renderVfxFilmstrip(project, request, inputs, film, error) ||
            !pngImage(film.image, image)) {
            // the edit stands; only its picture is missing
            result.notReady = vfxNotReady(error);
            result.structured["preview"] = {{"error", error.empty() ? std::string("no image") : error}};
            return result;
        }
        const Json report = vfxedit::buildVfxReport(inputs);
        result.structured["preview"] = {{"verdict", report.value("verdict", "")}, {"image", vfxpImageJson(film)}};
        result.images.push_back(image);
        return result;
    });
}

// ==================================================================== bake_vfx

void bakeVfxTool(const CallPtr& call) {
    const Json& args = call->args();
    Project* project = call->ctx().project();
    fs::path absolute;
    std::string relative, error;
    if (!resolveVfxPath(project, args.value("path", std::string()), true, absolute, relative, error)) {
        call->fail(error);
        return;
    }
    std::shared_ptr<VisualEffectDocument> document = keptDocument(project, absolute, error);
    if (!document) {
        call->fail(relative + ": " + error);
        return;
    }
    // the one bake (vfx/VfxBake.h), as the Designer's Bake and Record panels run it
    vfxedit::VfxBakeSettings settings;
    settings.output = args.value("output", std::string());
    settings.start = args.value("start", 0.0);
    settings.end = args.value("end", -1.0);
    settings.fps = args.value("fps", 30.0);
    settings.hasFrames = args.contains("frames");
    settings.frames = args.value("frames", 1);
    settings.cellWidth = settings.cellHeight = args.value("cell", 256);
    settings.view = args.value("view", std::string("front"));
    settings.includeLook = args.value("include_look", false);
    settings.name = args.value("name", absolute.stem().string());
    settings.hasFolder = args.contains("folder");
    settings.folder = args.value("folder", std::string());
    settings.overwrite = args.value("overwrite", false);
    vfxedit::VfxBakePlan plan;
    if (!vfxedit::planVfxBake(document->doc(), relative, settings, plan, error)) {
        call->fail(error);
        return;
    }
    const std::string output = plan.settings.output;
    if (output == "video") {
        error = vfxedit::vfxVideoRefusal(plan.settings.mov);
        if (!error.empty()) {
            call->fail(error);
            return;
        }
    }

    McpContext* ctx = &call->ctx();
    const fs::path root = project->getProjectPath();
    const std::string title = (output.empty() ? "Preview Bake " : "Bake Visual Effect ") + relative;
    auto run = std::make_shared<vfxedit::VfxBakeRun>(project, plan);
    runVfxTicks(call, "bake_vfx", title, [=](VfxTaskResult& result) {
        if (!vfxpSameProject(ctx, project, root)) {
            run->cancel();
            result.ok = false;
            result.text = "Another project was opened while " + relative + " baked; nothing was written.";
            return true;
        }
        if (!run->step()) return false;
        if (run->state() == vfxedit::VfxBakeRun::State::Failed) {
            result.ok = false;
            result.text = run->error();
            return true;
        }
        const vfxedit::VfxBakeOutputFiles& made = run->output();
        if (!output.empty() && !run->commit(plan.settings.overwrite)) {
            result.ok = false;
            result.text = run->error();
            return true;
        }
        const double fps = plan.capture.fps;
        if (output == "video") {
            const std::string& file = made.files.front().path;
            result.text = relative + ": " + std::to_string(made.frames) + " frames at " + std::to_string(static_cast<int>(std::lround(fps))) +
                          " fps, opaque, written to " + file + " as one undo step.";
            result.structured = {{"written", Json::array({file})}, {"frames", made.frames}, {"fps", std::lround(fps)}, {"undo", {{"scope", "project"}}},
                                 {"next", "A Video Player plays it; the effect itself plays live through a Visual Effect."}};
            return true;
        }
        Json structured = {{"frames", made.frames}, {"fps", vfxpRound(fps)}, {"cell", {made.width, made.height}},
                           {"sheet", {{"width", made.layout.width()}, {"height", made.layout.height()}, {"columns", made.layout.columns}, {"rows", made.layout.rows}}},
                           {"alpha", "straight, from a draw on black and one on white: additive light keeps its glow"}};
        std::string text = relative + ": " + std::to_string(made.frames) + " frame(s) of " + std::to_string(made.width) + "x" + std::to_string(made.height) +
                           " px at " + std::to_string(static_cast<int>(std::lround(fps))) + " fps, straight alpha.";
        if (output.empty()) {
            structured["next"] = "The same arguments plus output (sprite_sheet, sequence, still, baked or video) write files as one undo step.";
            text += " Nothing written (no output).";
        } else {
            if (made.baked)
                structured["baked"] = {{"width", made.bakedWidth}, {"height", made.bakedHeight}, {"distinct_frames", made.distinctFrames}};
            Json written = Json::array();
            for (const vfxedit::VfxBakeFile& f : made.files) written.push_back(f.path);
            structured["written"] = written;
            structured["undo"] = {{"scope", "project"}};
            structured["next"] = output == "baked" ? "A Visual Effect with Render Mode Baked (or Auto on the Low tier) plays it; editing the effect makes it stale (stale_bake)."
                                                   : "Undo with scope project removes these files.";
            text += " Wrote " + std::to_string(made.files.size()) + " file(s) as one undo step \"Bake Visual Effect\".";
        }
        if (output != "sequence") {
            const Json sizes = vfxpSizeJson(made.sizes);
            structured["size"] = sizes;
            for (const Json& s : sizes) {
                if (s.value("over", false)) text += " Over the " + s.value("family", "") + " budget (" + Json(s["mib"]).dump() + " MiB).";
            }
        }
        Json warnings = Json::array();
        for (const std::string& w : made.warnings) warnings.push_back(w);
        structured["warnings"] = warnings;
        if (!warnings.empty()) text += " " + std::to_string(warnings.size()) + " warning(s), first: " + warnings.front().get<std::string>();
        ToolImage image;
        if (pngImage(made.sheet, image)) result.images.push_back(image);
        result.text = text;
        result.structured = std::move(structured);
        return true;
    });
}

} // namespace jasperengine::editor::mcp::vfxtools

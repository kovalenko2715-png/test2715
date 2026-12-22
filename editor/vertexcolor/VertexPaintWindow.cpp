// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "vertexcolor/VertexPaintWindow.h"

#include "Out.h"
#include "Project.h"
#include "Scene.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "component/VertexColorsComponent.h"
#include "external/IconsFontAwesome6.h"
#include "pixelart/Palette.h"
#include "pixelart/PaletteAssets.h"
#include "pixelart/PaletteUse.h"
#include "pixelart/RgbaImage.h"
#include "shortcuts/CommandCatalog.h"
#include "util/FileUtils.h"
#include "util/UIProbe.h"
#include "util/UIUtils.h"
#include "vertexcolor/TextureAOBake.h"
#include "vertexcolor/TextureAOOutput.h"
#include "vertexcolor/VertexPaintImages.h"
#include "widget/ColorField.h"
#include "widget/CurveField.h"
#include "widget/SwatchLibrary.h"
#include "window/PaletteAssetField.h"
#include "window/PaletteWindow.h"
#include "window/Widgets.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string_view>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::vertexcolor {

namespace {

    // the Terrain window's two-column property table (beginTerrainProperties / terrainPropertyRow)
    bool vpBeginProperties(const char* id) {
        if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) return false;
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, std::min(ImGui::GetFontSize() * 8.0f, ImGui::GetContentRegionAvail().x * 0.4f));
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        return true;
    }

    void vpRow(const char* label, const char* tooltip = nullptr) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-1.0f);
    }

    bool vpHeader(const char* label, bool open = true) {
        return ImGui::CollapsingHeader(label, open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    }

    bool vpAction(const char* label, float& lineWidth) {
        const float width = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (lineWidth > 0.0f && lineWidth + width < ImGui::GetContentRegionAvail().x) ImGui::SameLine();
        else lineWidth = 0.0f;
        lineWidth += width + ImGui::GetStyle().ItemSpacing.x;
        return ImGui::Button(label);
    }

    bool vpSingleChannel(vc::ChannelMask mask) {
        return mask && !(mask & (mask - 1));
    }

    bool vpPercent(const char* id, float* value) {
        float percent = *value * 100.0f;
        if (!UIUtils::sliderFloatInput(id, &percent, 0.0f, 100.0f, "%.0f%%")) return false;
        *value = std::clamp(percent / 100.0f, 0.0f, 1.0f);
        return true;
    }

    bool vpToggle(const char* label, bool on, const char* tooltip) {
        ImGui::PushStyleColor(ImGuiCol_Button, on ? Theme::Colors::ButtonActivated : ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        const bool clicked = ImGui::Button(label);
        ImGui::PopStyleColor();
        if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
        return clicked;
    }

    std::string vpAOPath(Project* project, std::string name) {
        if (name.empty() || name.size() > 200) name = "Mesh";
        for (char& c : name) {
            if ((unsigned char)c < 32 || std::string_view("/\\:*?\"<>|.").find(c) != std::string_view::npos) c = '_';
        }
        const std::string stem = "textures/" + name + "_AO";
        for (int n = 1; ; n++) {
            const std::string path = stem + (n == 1 ? "" : "_" + std::to_string(n)) + ".png";
            std::error_code ec;
            if (!std::filesystem::exists(project->getAssetsPath() / FileUtils::pathFromUtf8(path), ec)
                && !std::filesystem::exists(project->getAssetsPath() / FileUtils::pathFromUtf8(path + ".meta"), ec)) return path;
        }
    }

    Vector4 fromRgba8(const jasperengine::pixelart::Rgba8& c) {
        return Vector4(vc::srgbToLinear(c.r / 255.0f), vc::srgbToLinear(c.g / 255.0f), vc::srgbToLinear(c.b / 255.0f), c.a / 255.0f);
    }

    jasperengine::pixelart::Rgba8 toRgba8(const Vector4& linear) {
        auto byte = [](float v) { return (uint8_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
        return jasperengine::pixelart::Rgba8{byte(vc::linearToSrgb(linear.x)), byte(vc::linearToSrgb(linear.y)), byte(vc::linearToSrgb(linear.z)), byte(linear.w)};
    }

    const char* const kBlendNames[] = {"Replace", "Add", "Subtract", "Multiply", "Screen", "Overlay", "Min", "Max", "Lerp"};
    const char* const kFalloffNames[] = {"Smooth", "Linear", "Constant", "Sphere", "Custom"};
    const char* const kChannelLetters[] = {"R", "G", "B", "A"};

}

// Workers keep this state alive if the project changes. Only the main thread touches
// the preview and UI fields. The worker sees just cancel and progress.
struct VertexPaintWindow::TextureAOState {
    std::filesystem::path projectPath;
    uint32_t sceneId = 0;
    Entity entity = NULL_ENTITY;
    size_t position = 0;
    TextureAORequest options;
    int resolution = 5;  // 512
    Job job;
    bool previewing = false;
    std::string note;
    bool failed = false;
    TextureAOResult preview;
    PaletteGpuImage image;

    // Called before submitting any image draw commands for this frame.
    void clearPreview() {
        preview = {};
        if (image.valid()) {
            image.texture.destroy();
            image = {};
        }
    }

    bool uploadPreview() {
        const int size = options.size;
        if (!preview.pixels || preview.pixels->size() != (size_t)size * size) return false;
        // All resolutions are powers of two. Average texels so small contacts survive
        // the thumbnail, then drop the full-size copy before the next bake.
        const int side = std::min(size, 512), scale = size / side;
        jasperengine::editor::pixelart::RgbaImage rgba(side, side);
        for (int y = 0; y < side; y++) {
            for (int x = 0; x < side; x++) {
                int sum = 0;
                for (int j = 0; j < scale; j++) {
                    for (int i = 0; i < scale; i++) sum += (*preview.pixels)[(y * scale + j) * size + x * scale + i];
                }
                const uint8_t gray = (uint8_t)((sum + scale * scale / 2) / (scale * scale));
                rgba.set(x, y, {gray, gray, gray, 255});
            }
        }
        preview.pixels.reset();
        std::vector<Texture> retired;
        const bool ok = image.upload(rgba, retired);
        for (Texture& texture : retired) texture.destroy();
        return ok;
    }
};

VertexPaintWindow& VertexPaintWindow::get() {
    static VertexPaintWindow window;
    return window;
}

void VertexPaintWindow::installPaintToolHook() {
    paintToolHook() = [](Project* project, uint32_t sceneId, Entity entity) {
        if (!project) return;
        project->replaceSelectedEntities(sceneId, {entity});
        VertexPaintWindow& window = VertexPaintWindow::get();
        window.setProject(project);
        window.setOpen(true);
        VertexPaintTools::get().armIn(sceneId, PaintTool::Paint);
    };
}

void VertexPaintWindow::setProject(Project* project) {
    if (projectPtr == project && (!textureAO || !project || textureAO->projectPath == project->getProjectPath())) return;
    cancelJob();
    if (textureAO) textureAO->clearPreview();
    textureAO.reset();
    projectPtr = project;
    dialog = Dialog::None;
    aoNote.clear();
    meshColors = MeshColors();
    VertexPaintTools::get().setProject(project);
}

void VertexPaintWindow::setOpen(bool open) {
    windowOpen = open;
    if (open) focusRequested = true;
}

const char* VertexPaintWindow::dialogTitle(Dialog d) {
    switch (d) {
        case Dialog::None: return "";
        case Dialog::FromTexture: return "From Texture";
        case Dialog::AmbientOcclusion: return "Ambient Occlusion";
        case Dialog::Curvature: return "Curvature";
        case Dialog::Thickness: return "Thickness";
        case Dialog::Gradient: return "Gradient";
        case Dialog::Noise: return "Noise";
        case Dialog::Direction: return "Direction";
        case Dialog::TransferFrom: return "Transfer From";
        case Dialog::Adjust: return "Adjust";
        case Dialog::Channels: return "Channels";
        case Dialog::ExportModel: return "Export as Model";
        case Dialog::BakeTexture: return "Bake to Texture";
    }
    return "";
}

void VertexPaintWindow::openDialog(Dialog d) {
    dialog = d;
    dialogNote.clear();
    fields.useOcclusionMask = false;
    if (!projectPtr) return;
    const uint32_t sceneId = projectPtr->getSelectedSceneId();
    const std::vector<TargetRef> targets = VertexPaintTools::get().actingTargets(sceneId);
    SceneProject* sceneProject = projectPtr->getScene(sceneId);
    const std::string name = !targets.empty() && sceneProject && sceneProject->scene ? sceneProject->scene->getEntityName(targets.front().entity) : std::string("Painted");
    if (d == Dialog::ExportModel && fields.exportPath.empty()) fields.exportPath = "models/" + name + "_painted.glb";
    if (d == Dialog::BakeTexture && fields.bakePath.empty()) fields.bakePath = "textures/" + name + "_vertex_colors.png";
}

bool VertexPaintWindow::isJobRunning() const {
    return job.running || (textureAO && textureAO->job.running);
}

float VertexPaintWindow::jobProgress() const {
    return textureAO && textureAO->job.running ? textureAO->job.progress.load() : job.progress.load();
}

void VertexPaintWindow::cancelJob() {
    if (job.running) job.cancel = true;
    if (textureAO && textureAO->job.running) textureAO->job.cancel = true;
}

// ==================================================================== the dialogs' ops

void VertexPaintWindow::setRayFields(vc::Op& op) const {
    op.rays = std::clamp(fields.rays, 1, 4096);
    op.distance = std::max(1e-4f, fields.distance);
    op.sceneScope = fields.sceneScope;
    op.seed = (uint32_t)std::max(0, fields.seed);
}

bool VertexPaintWindow::dialogOps(Dialog d, std::vector<std::vector<vc::Op>>& perTarget, std::vector<TargetRef>& targets, std::string& undoName,
                                  std::string& error) {
    perTarget.clear();
    targets.clear();
    if (!projectPtr) return false;
    VertexPaintTools& tools = VertexPaintTools::get();
    const VertexPaintSettings& settings = tools.settings();
    const uint32_t sceneId = projectPtr->getSelectedSceneId();
    targets = tools.actingTargets(sceneId);
    if (targets.empty()) {
        error = "Select a Model or a Mesh to paint.";
        return false;
    }
    vc::Op op;
    op.channels = settings.channels;
    op.blend = settings.blend;
    op.strength = 1.0f;
    undoName = std::string(dialogTitle(d));
    switch (d) {
        case Dialog::FromTexture: {
            op.type = vc::OpType::FromTexture;
            op.uvSet = std::clamp(fields.uvSet, 0, 1);
            op.samples = std::max(16, fields.samples);
            op.keepSeams = fields.keepSeams;
            undoName = "Colors From Texture";
            if (fields.fromMaterial) {
                // each target samples its own material's map (R41 material_slot)
                for (const TargetRef& target : targets) {
                    vc::Op mine = op;
                    mine.image = materialImage(projectPtr, sceneId, target, (MaterialSlot)fields.materialSlot, &error);
                    if (!mine.image) return false;
                    perTarget.push_back({mine});
                }
                return true;
            }
            op.image = loadPaintImage(projectPtr, fields.texturePath, fields.colorData, &error);
            if (!op.image) return false;
            break;
        }
        case Dialog::AmbientOcclusion:
        case Dialog::Thickness:
            op.type = d == Dialog::AmbientOcclusion ? vc::OpType::BakeAO : vc::OpType::BakeThickness;
            setRayFields(op);
            undoName = d == Dialog::AmbientOcclusion ? "Bake AO" : "Bake Thickness";
            break;
        case Dialog::Curvature:
            op.type = vc::OpType::BakeCurvature;
            op.iterations = std::clamp(fields.curvatureBlur, 0, 64);
            undoName = "Bake Curvature";
            break;
        case Dialog::Gradient: {
            op = gradientOp(settings, vc::Target(), fields.gradientFrom, fields.gradientTo);
            op.filters.clear();
            op.gradientType = (vc::GradientType)std::clamp(fields.gradientType, 0, 3);
            op.axis = fields.axis;
            op.interpolation = (vc::Interpolation)std::clamp(fields.interpolation, 0, 2);
            op.extend = (vc::Extend)std::clamp(fields.extend, 0, 3);
            op.target.element = fields.gradientElement == 1 ? vc::Element::Face : vc::Element::Vertex;
            undoName = "Gradient Vertex Colors";
            break;
        }
        case Dialog::Noise:
            op.type = vc::OpType::Noise;
            op.noiseKind = (vc::NoiseKind)std::clamp(fields.noiseKind, 0, 2);
            op.noiseScale = std::max(1e-4f, fields.noiseScale);
            op.octaves = std::clamp(fields.octaves, 1, 8);
            op.seed = (uint32_t)std::max(0, fields.seed);
            op.noiseWorld = fields.noiseWorld;
            op.value = settings.secondary;
            op.value2 = settings.primary;
            undoName = "Noise Vertex Colors";
            break;
        case Dialog::Direction:
            op.type = vc::OpType::ByDirection;
            op.direction = fields.direction.length() > 0.0f ? fields.direction.normalized() : Vector3(0.0f, 1.0f, 0.0f);
            op.rangeMin = fields.rangeMin;
            op.rangeMax = fields.rangeMax;
            op.value = settings.primary;
            undoName = "Colors by Direction";
            break;
        case Dialog::TransferFrom:
            op.type = vc::OpType::Transfer;
            if (fields.transferSource == NULL_ENTITY) {
                error = "Choose the GameObject to transfer from.";
                return false;
            }
            // its corners too, so its hard edges carry over (R60)
            op.source = transferSource(projectPtr, sceneId, fields.transferSource, nullptr);
            if (!op.source) {
                error = "The source has no paintable mesh loaded.";
                return false;
            }
            op.maxDistance = std::max(1e-5f, fields.maxDistance);
            op.normalAngle = std::clamp(fields.normalAngle, 0.0f, 180.0f);
            op.unmatched = fields.unmatchedNearest ? vc::Unmatched::Nearest : vc::Unmatched::Keep;
            undoName = "Transfer Vertex Colors";
            break;
        case Dialog::Adjust:
            op.type = vc::OpType::Adjust;
            op.adjustKind = (vc::AdjustKind)std::clamp(fields.adjustKind, 0, 4);
            op.inBlack = fields.inBlack;
            op.inWhite = fields.inWhite;
            op.gamma = std::max(0.01f, fields.gamma);
            op.outBlack = fields.outBlack;
            op.outWhite = fields.outWhite;
            op.brightness = fields.brightness;
            op.contrast = fields.contrast;
            op.hueShift = fields.hueShift;
            op.saturationShift = fields.saturationShift;
            op.valueShift = fields.valueShift;
            undoName = "Adjust Vertex Colors";
            break;
        case Dialog::Channels:
            op.type = vc::OpType::Channel;
            op.channels = vc::CHANNELS_RGBA;
            op.channelKind = (vc::ChannelOpKind)std::clamp(fields.channelKind, 0, 3);
            op.sourceChannel = std::clamp(fields.sourceChannel, 0, 3);
            op.destChannel = std::clamp(fields.destChannel, 0, 3);
            for (int c = 0; c < 4; c++) {
                op.packSource[(size_t)c] = (int8_t)std::clamp(fields.packSource[c], -1, 3);
                op.packConstant[(size_t)c] = fields.packConstant[c];
            }
            undoName = "Edit Vertex Color Channels";
            break;
        case Dialog::None:
        case Dialog::ExportModel:
        case Dialog::BakeTexture:
            error = "This dialog runs no op.";
            return false;
    }
    // the selection narrows every generator (R110: on all selected targets)
    for (const TargetRef& target : targets) {
        vc::Op mine = op;
        if (d == Dialog::AmbientOcclusion && fields.useOcclusionMask) {
            const auto infos = listTargets(projectPtr, sceneId, target.entity);
            const auto info = std::find_if(infos.begin(), infos.end(), [&](const TargetInfo& t) { return t.key == target.key; });
            if (info == infos.end() || !vpSingleChannel(info->occlusionChannels)) {
                error = "Map one channel to Occlusion on each Lit material or choose the Vertex Paint channels.";
                return false;
            }
            mine.channels = info->occlusionChannels;
        }
        vc::Target selection;
        if (selectionTarget(sceneId, target.entity, target.key, selection)) {
            selection.element = mine.target.element;
            mine.target = selection;
        }
        perTarget.push_back({mine});
    }
    return true;
}

bool VertexPaintWindow::runDialog() {
    if (!projectPtr || isJobRunning()) return false;
    dialogNote.clear();
    const uint32_t sceneId = projectPtr->getSelectedSceneId();
    VertexPaintTools& tools = VertexPaintTools::get();
    std::string error;
    if (dialog == Dialog::ExportModel || dialog == Dialog::BakeTexture) {
        const std::vector<TargetRef> targets = tools.actingTargets(sceneId);
        if (targets.empty()) {
            dialogNote = "Select a Model or a Mesh with vertex colors.";
            return false;
        }
        bool ok = false;
        if (dialog == Dialog::ExportModel) {
            ExportModelOptions options;
            options.path = fields.exportPath;
            options.replaceInScene = fields.replaceInScene;
            options.splitHardEdges = fields.splitHardEdges;
            ok = exportAsModel(projectPtr, sceneId, targets.front().entity, options, &error);
            dialogNote = ok ? "Wrote " + fields.exportPath : error;
        } else {
            const int index = std::clamp(fields.bakeTarget, 0, (int)targets.size() - 1);
            BakeTextureOptions options;
            options.key = targets[(size_t)index].key;
            options.path = fields.bakePath;
            options.size = std::clamp(fields.bakeSize, 16, 8192);
            options.padding = std::clamp(fields.bakePadding, 0, 64);
            options.uvSet = std::clamp(fields.bakeUvSet, 0, 1);
            options.srgb = fields.bakeSrgb;
            ok = bakeToTexture(projectPtr, sceneId, targets[(size_t)index].entity, options, &error);
            dialogNote = ok ? "Wrote " + fields.bakePath : error;
        }
        return ok;
    }
    std::vector<std::vector<vc::Op>> perTarget;
    std::vector<TargetRef> targets;
    std::string undoName;
    if (!dialogOps(dialog, perTarget, targets, undoName, error)) {
        dialogNote = error;
        return false;
    }
    EditRequest request;
    request.targets = targets;
    request.perTargetOps = std::move(perTarget);
    request.undoName = undoName;
    return runEdit(sceneId, request, false);
}

bool VertexPaintWindow::runEdit(uint32_t sceneId, EditRequest& request, bool lighting) {
    job.lighting = lighting;
    job.cancel = false;
    job.progress = 0.0f;
    std::vector<vc::ChannelMask> masks;
    if (lighting) {
        for (const auto& ops : request.perTargetOps) masks.push_back(ops.front().channels);
    }
    request.cancel = &job.cancel;
    request.progress = [this](float progress) { job.progress = progress; };
    // R97: a bake (and a big op) goes to a job; its result comes back here on the main thread
    request.done = [this, sceneId, lighting, masks = std::move(masks)](const EditResult& result) {
        job.running = false;
        std::string& note = lighting ? aoNote : dialogNote;
        if (const CommandHistory* history = CommandHandle::find(sceneId); lighting && history) aoPosition = history->position();
        if (!result.ok) note = result.error.empty() ? "Cancelled. Nothing changed." : result.error;
        else if (lighting) {
            float darkest = 1.0f;
            for (size_t i = 0; i < result.targets.size(); i++) {
                for (int c = 0; c < 4; c++) {
                    if (masks[i] & (1 << c)) darkest = std::min(darkest, result.targets[i].result.after.min[c]);
                }
            }
            note = "AO baked into vertex colors.";
            if (darkest == 1.0f) {
                note = fields.sceneScope ? "Mask is all white. Check nearby casters, distance and vertex density."
                                         : "Mask is all white. Try Scene for contacts with nearby meshes.";
            }
            for (const vc::Warning& warning : result.warnings) {
                if (warning.code != "created") {
                    note += " " + warning.message;
                    break;
                }
            }
        } else if (!result.warnings.empty()) note = result.warnings.front().message;
        else note = "Done.";
        if (SceneProject* scene = projectPtr ? projectPtr->getScene(sceneId) : nullptr) scene->needUpdateRender = true;
    };
    job.running = true;
    const EditResult result = applyEdit(projectPtr, sceneId, request);
    // Validation can fail before the job or its completion callback is started.
    if (!result.async && job.running) request.done(result);
    return result.async || result.ok;
}

// ==================================================================== commands (Table 3)

void VertexPaintWindow::bindCommands(CommandCatalog& catalog) {
    auto bind = [&catalog](const char* id, std::function<void()> action, std::function<bool()> enabled) {
        const CommandDef* existing = catalog.find(id);
        if (!existing) return;
        CommandDef def = *existing;
        def.run = [action](const CommandArgs&) { action(); };
        def.enabled = std::move(enabled);
        // not while a field of the window is being edited
        def.keyGate = []() { return !ImGui::IsAnyItemActive(); };
        catalog.add(std::move(def));
    };
    auto armed = []() { return VertexPaintTools::get().isArmed(); };
    auto scene = []() { return VertexPaintTools::get().armedScene(); };
    // a tool's command arms it (the Search palette, run_command); its key only works once one is armed (the context)
    for (int i = 0; i < PAINT_TOOL_COUNT; i++) {
        const PaintTool tool = (PaintTool)i;
        bind(paintToolCommand(tool), [tool]() { VertexPaintTools::get().arm(tool); }, nullptr);
    }
    for (int c = 0; c < 4; c++) {
        static const char* const ids[] = {"vertexPaint.channelR", "vertexPaint.channelG", "vertexPaint.channelB", "vertexPaint.channelA"};
        bind(ids[c], [c]() { toggleChannel(VertexPaintTools::get().settings(), c); }, armed);
    }
    bind("vertexPaint.swapColors", []() { swapColors(VertexPaintTools::get().settings()); }, armed);
    bind("vertexPaint.mode.vertex", [scene]() { VertexPaintTools::get().setSelectionMode(scene(), vc::ElementKind::Vertex); }, armed);
    bind("vertexPaint.mode.face", [scene]() { VertexPaintTools::get().setSelectionMode(scene(), vc::ElementKind::Face); }, armed);
    bind("vertexPaint.mode.corner", [scene]() { VertexPaintTools::get().setSelectionMode(scene(), vc::ElementKind::Corner); }, armed);
    bind("vertexPaint.apply", [scene]() { VertexPaintTools::get().applyToSelection(scene(), false); },
         [armed, scene]() { return armed() && VertexPaintTools::get().selectedCount(scene()) > 0; });
    using Cmd = VertexPaintTools::SelectCommand;
    auto select = [&bind, armed, scene](const char* id, Cmd command) {
        bind(id, [scene, command]() { VertexPaintTools::get().selectCommand(scene(), command); }, armed);
    };
    select("vertexPaint.select.all", Cmd::All);
    select("vertexPaint.select.none", Cmd::None);
    select("vertexPaint.select.invert", Cmd::Invert);
    select("vertexPaint.select.grow", Cmd::Grow);
    select("vertexPaint.select.shrink", Cmd::Shrink);
    select("vertexPaint.select.linked", Cmd::Linked);
    bind("vertexPaint.view.rgb", []() { VertexPaintTools::get().setViewChannel(ViewVertexColorChannel::RGB); }, armed);
    bind("vertexPaint.view.cycle", []() { VertexPaintTools::get().cycleViewChannel(); }, armed);
    bind("vertexPaint.xray", []() { VertexPaintSettings& s = VertexPaintTools::get().settings(); s.xray = !s.xray; }, armed);
}

// ==================================================================== the window

void VertexPaintWindow::show() {
    VertexPaintTools& tools = VertexPaintTools::get();
    if (projectPtr) tools.setProject(projectPtr);
    tools.tick(false);
    if (!windowOpen) {
        if (dialog != Dialog::None && !job.running) dialog = Dialog::None;
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, ImGui::GetFontSize() * 46.0f), ImGuiCond_FirstUseEver);
    if (focusRequested) {
        ImGui::SetNextWindowFocus();
        focusRequested = false;
    }
    if (!ImGui::Begin(WINDOW_NAME, &windowOpen)) {
        ImGui::End();
        return;
    }
    SceneProject* sceneProject = projectPtr ? projectPtr->getSelectedScene() : nullptr;
    if (!sceneProject || !sceneProject->scene) {
        ImGui::TextWrapped("Open a scene to paint vertex colors.");
        ImGui::End();
        return;
    }
    const uint32_t sceneId = sceneProject->id;
    if (sceneProject->playState != ScenePlayState::STOPPED) {
        ImGui::TextWrapped("Stop the scene to paint vertex colors.");
        ImGui::End();
        return;
    }
    drawToolStrip(sceneId);
    drawTargetRow(sceneId);
    drawMaterialWarnings(sceneId);
    if (!tools.lastError().empty()) ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " %s", tools.lastError().c_str());
    else if (!tools.lastNotice().empty()) ImGui::TextDisabled("%s", tools.lastNotice().c_str());
    drawColor(sceneId);
    drawBrush();
    drawMasks(sceneId);
    drawSelection(sceneId);
    drawColorsOnMesh(sceneId);
    drawGenerate(sceneId);
    drawView();
    ImGui::End();
    drawDialog(sceneId);
}

void VertexPaintWindow::drawToolStrip(uint32_t sceneId) {
    VertexPaintTools& tools = VertexPaintTools::get();
    static const char* const icons[PAINT_TOOL_COUNT] = {ICON_FA_ARROW_POINTER, ICON_FA_PAINTBRUSH, ICON_FA_DROPLET, ICON_FA_FILL_DRIP, ICON_FA_CIRCLE_HALF_STROKE,
                                                         ICON_FA_EYE_DROPPER};
    const float size = std::round(ImGui::GetFrameHeight() * 1.6f);
    const CommandCatalog& catalog = CommandCatalog::editor();
    for (int i = 0; i < PAINT_TOOL_COUNT; i++) {
        const PaintTool tool = (PaintTool)i;
        if (i > 0) ImGui::SameLine();
        const bool selected = tools.isArmedIn(sceneId) && tools.currentTool() == tool;
        ImGui::PushStyleColor(ImGuiCol_Button, selected ? Theme::Colors::ButtonActivated : ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        const bool clicked = Widgets::iconButton((std::string("##vp_tool_") + paintToolName(tool)).c_str(), icons[i], ImVec2(size, size));
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", catalog.tooltip(paintToolCommand(tool), paintToolName(tool)).c_str());
        UIProbe::item(paintToolCommand(tool));
        if (clicked) {
            // the armed tool again puts the brush down
            if (selected) tools.exit();
            else tools.armIn(sceneId, tool);
        }
    }
    ImGui::TextUnformatted(tools.isArmedIn(sceneId) ? paintToolName(tools.currentTool()) : "No tool armed");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", paintLegend(catalog, tools.currentTool()).c_str());
    ImGui::PopStyleColor();
}

void VertexPaintWindow::drawTargetRow(uint32_t sceneId) {
    VertexPaintTools& tools = VertexPaintTools::get();
    SceneProject* sceneProject = projectPtr->getScene(sceneId);
    const std::vector<TargetRef> all = tools.targets(sceneId);
    if (all.empty()) {
        ImGui::TextWrapped("Select a Model or a Mesh in the Hierarchy to paint its vertex colors.");
        for (Entity entity : projectPtr->getSelectedEntities(sceneId)) {
            std::string why;
            if (!canPaint(projectPtr, sceneId, entity, &why) && !why.empty()) ImGui::TextColored(Theme::Colors::WarningText, "%s", why.c_str());
        }
        return;
    }
    if (tools.targetFilter >= (int)all.size()) tools.targetFilter = -1;
    auto nameOf = [&](const TargetRef& ref) {
        std::string name = sceneProject->scene->getEntityName(ref.entity);
        const std::vector<TargetInfo> infos = listTargets(projectPtr, sceneId, ref.entity);
        for (const TargetInfo& info : infos) {
            if (info.key == ref.key && infos.size() > 1) name += " / " + info.name;
        }
        return name;
    };
    char preview[256];
    if (tools.targetFilter < 0) std::snprintf(preview, sizeof(preview), "%s (%zu target%s)", all.size() == 1 ? nameOf(all[0]).c_str() : "All", all.size(), all.size() == 1 ? "" : "s");
    else std::snprintf(preview, sizeof(preview), "%s", nameOf(all[(size_t)tools.targetFilter]).c_str());
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Target");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##vp_target", preview)) {
        if (ImGui::Selectable("All selected targets", tools.targetFilter < 0)) tools.targetFilter = -1;
        for (size_t i = 0; i < all.size(); i++) {
            if (ImGui::Selectable((nameOf(all[i]) + "##vp_target" + std::to_string(i)).c_str(), tools.targetFilter == (int)i)) tools.targetFilter = (int)i;
        }
        ImGui::EndCombo();
    }
    UIProbe::item("vertexPaint.target");
}

void VertexPaintWindow::drawMaterialWarnings(uint32_t sceneId) {
    VertexPaintTools& tools = VertexPaintTools::get();
    std::vector<Entity> entities;
    for (const TargetRef& ref : tools.actingTargets(sceneId)) {
        if (std::find(entities.begin(), entities.end(), ref.entity) == entities.end()) entities.push_back(ref.entity);
    }
    int index = 0;
    for (Entity entity : entities) {
        for (const vc::Warning& warning : materialWarnings(projectPtr, sceneId, entity, tools.settings().channels)) {
            ImGui::PushID(index++);
            ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Fix").x - ImGui::GetStyle().FramePadding.x * 4.0f);
            ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " %s", warning.message.c_str());
            ImGui::PopTextWrapPos();
            ImGui::SameLine();
            if (ImGui::SmallButton("Fix")) {
                std::string error;
                if (!fixMaterialWarning(projectPtr, sceneId, entity, warning, &error)) Out::warning("Vertex Paint: %s", error.c_str());
            }
            UIProbe::item("vertexPaint.materialFix");
            ImGui::PopID();
        }
    }
}

void VertexPaintWindow::drawColor(uint32_t sceneId) {
    if (!vpHeader("Color")) return;
    VertexPaintTools& tools = VertexPaintTools::get();
    VertexPaintSettings& s = tools.settings();
    if (!vpBeginProperties("vp_color")) return;
    auto colorRow = [](const char* label, const char* id, Vector4& value) {
        vpRow(label);
        ui::ColorFieldOptions options;
        options.label = label;
        options.width = ImGui::GetFrameHeight() * 2.5f;
        ui::colorField(id, value, options);
        ImGui::SameLine();
        // R53: hex (sRGB) and numeric RGBA
        char hex[16];
        std::snprintf(hex, sizeof(hex), "%s", vc::toHex(value, value.w < 1.0f).c_str());
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::InputText((std::string(id) + "_hex").c_str(), hex, sizeof(hex), ImGuiInputTextFlags_EnterReturnsTrue)) {
            Vector4 parsed;
            if (vc::parseHex(hex, parsed)) value = parsed;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        float rgba[4] = {value.x, value.y, value.z, value.w};
        if (ImGui::DragFloat4((std::string(id) + "_rgba").c_str(), rgba, 0.005f, 0.0f, 1.0f, "%.3f")) value = Vector4(rgba[0], rgba[1], rgba[2], rgba[3]);
    };
    colorRow("Primary", "##vp_primary", s.primary);
    colorRow("Secondary", "##vp_secondary", s.secondary);
    vpRow("", nullptr);
    if (ImGui::Button(ICON_FA_RIGHT_LEFT " Swap")) swapColors(s);
    ImGui::SetItemTooltip("%s", CommandCatalog::editor().tooltip("vertexPaint.swapColors", "Swap primary and secondary").c_str());

    vpRow("Channels", "The channels every tool writes; the others are never touched");
    const std::array<std::string, 4> uses = [&]() {
        const std::vector<TargetRef> targets = tools.actingTargets(sceneId);
        return targets.empty() ? std::array<std::string, 4>() : channelUses(projectPtr, sceneId, targets.front().entity);
    }();
    for (int c = 0; c < 4; c++) {
        if (c > 0) ImGui::SameLine();
        const bool on = (s.channels & (1u << c)) != 0;
        const std::string label = std::string(kChannelLetters[c]) + "##vp_channel" + std::to_string(c);
        const std::string tip = uses[(size_t)c].empty() ? std::string(kChannelLetters[c]) : uses[(size_t)c];
        if (vpToggle(label.c_str(), on, tip.c_str())) toggleChannel(s, c);
    }
    std::string names;
    for (int c = 0; c < 4; c++) names += (c ? " / " : "") + (uses[(size_t)c].empty() ? std::string("-") : uses[(size_t)c]);
    ImGui::SameLine();
    ImGui::TextDisabled("(%s)", names.c_str());

    vpRow("Blend", "How the color meets the stored one (linear space)");
    int blend = (int)s.blend;
    if (ImGui::Combo("##vp_blend", &blend, kBlendNames, IM_ARRAYSIZE(kBlendNames))) s.blend = (vc::Blend)blend;
    vpRow("Strength", "How far toward the color a stroke or Apply moves (a stroke never passes it, R31)");
    vpPercent("##vp_strength", &s.strength);

    // R55: the S43 palette assets, else the default swatch library
    vpRow("Palette", "Click: the primary color. Shift-click: onto the selection");
    std::string picked;
    if (paletteAssetField("##vp_palette", *projectPtr, paletteAsset, picked, true)) {
        if (picked.empty()) {
            paletteAsset.clear();
        } else {
            editor::pixelart::ResolvedPalette resolved;
            bool wroteCopy = false;
            std::string error;
            if (editor::pixelart::usePalette(*projectPtr, picked, resolved, wroteCopy, error)) paletteAsset = resolved.assetPath;
            else Out::warning("Vertex Paint: %s", error.c_str());
        }
    }
    std::vector<jasperengine::pixelart::Rgba8> colors;
    if (!paletteAsset.empty()) {
        if (std::shared_ptr<const jasperengine::pixelart::Palette> palette = jasperengine::pixelart::PaletteLibrary::get(paletteAsset)) colors = palette->colors;
    }
    if (colors.empty()) {
        static const SwatchLibrary library = swatches::defaultLibrary();
        for (const Swatch& swatch : library.swatches) colors.push_back(toRgba8(swatch.linear));
    }
    if (!colors.empty()) {
        const int shown = std::min((int)colors.size(), 64);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        paletteSwatchStrip("##vp_palette_strip", colors, width, ImGui::GetFontSize(), shown);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            const int index = std::clamp((int)((ImGui::GetIO().MousePos.x - origin.x) / width * (float)shown), 0, shown - 1);
            const Vector4 value = fromRgba8(colors[(size_t)index]);
            if (ImGui::GetIO().KeyShift) tools.applyColorToSelection(sceneId, value);
            else s.primary = value;
        }
        UIProbe::item("vertexPaint.palette");
    }
    ImGui::EndTable();
}

void VertexPaintWindow::drawBrush() {
    if (!vpHeader("Brush")) return;
    VertexPaintSettings& s = VertexPaintTools::get().settings();
    if (!vpBeginProperties("vp_brush")) return;
    vpRow("Size", "Radius in world units ([ and ]; Ctrl+Right drag up and down)");
    UIUtils::sliderFloatInput("##vp_size", &s.radius, 0.01f, 10.0f, "%.2f m", ImGuiSliderFlags_Logarithmic);
    s.radius = std::clamp(s.radius, BRUSH_MIN_RADIUS, BRUSH_MAX_RADIUS);
    vpRow("Hardness", "The inner part at full strength (Shift+Right drag)");
    vpPercent("##vp_hardness", &s.hardness);
    vpRow("Falloff");
    int falloff = (int)s.falloff;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    if (ImGui::Combo("##vp_falloff", &falloff, kFalloffNames, IM_ARRAYSIZE(kFalloffNames))) s.falloff = (vc::FalloffPreset)falloff;
    if (s.falloff == vc::FalloffPreset::Custom) {
        ImGui::SameLine();
        ui::CurveFieldOptions options;
        options.label = "Falloff";
        ui::curveField("##vp_falloff_curve", s.falloffCurve, options);
    }
    vpRow("Spacing", "Stamps along the stroke, as a share of the radius");
    vpPercent("##vp_spacing", &s.spacing);
    s.spacing = std::max(0.01f, s.spacing);
    vpRow("Build-up", "Off: a stroke moves a vertex at most Strength of the way, however often it passes. On: every stamp adds.");
    ImGui::Checkbox("##vp_buildup", &s.buildup);
    vpRow("Element", "Vertex: smooth, shared values. Face: whole faces, hard edges.");
    int element = (int)s.element;
    if (ImGui::Combo("##vp_element", &element, "Vertex\0Face\0")) s.element = (vc::Element)element;
    vpRow("Front faces only");
    ImGui::Checkbox("##vp_front", &s.frontFacesOnly);
    vpRow("Skip occluded", "Vertices hidden from the view are not painted");
    ImGui::Checkbox("##vp_occluded", &s.skipOccluded);
    vpRow("Pressure", "A pen's pressure scales the strength and/or the size");
    ImGui::Checkbox("Strength##vp_pressure_strength", &s.pressureStrength);
    ImGui::SameLine();
    ImGui::Checkbox("Size##vp_pressure_size", &s.pressureSize);
    vpRow("Stencil", "A grayscale texture, projected in world space (triplanar), multiplying the falloff");
    char path[512];
    std::snprintf(path, sizeof(path), "%s", s.stencilPath.c_str());
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() * 1.5f);
    if (ImGui::InputTextWithHint("##vp_stencil", "(none)", path, sizeof(path), ImGuiInputTextFlags_EnterReturnsTrue)) {
        s.stencilPath = path;
        std::string error;
        s.stencil = s.stencilPath.empty() ? nullptr : loadPaintImage(projectPtr, s.stencilPath, false, &error);
        if (!s.stencilPath.empty() && !s.stencil) Out::warning("Vertex Paint: %s", error.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_XMARK "##vp_stencil_clear")) {
        s.stencilPath.clear();
        s.stencil.reset();
    }
    if (s.stencil) {
        vpRow("Stencil Scale");
        UIUtils::sliderFloatInput("##vp_stencil_scale", &s.stencilScale, 0.01f, 100.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
        vpRow("Stencil Rotation", "Shift+Right drag left and right");
        UIUtils::sliderFloatInput("##vp_stencil_rotation", &s.stencilRotation, 0.0f, 360.0f, "%.0f deg");
    }
    ImGui::EndTable();
}

void VertexPaintWindow::drawMasks(uint32_t sceneId) {
    if (!vpHeader("Masks", false)) return;
    VertexPaintTools& tools = VertexPaintTools::get();
    PaintMasks& m = tools.settings().masks;
    if (!vpBeginProperties("vp_masks")) return;
    vpRow("Slope", "Degrees from up");
    ImGui::Checkbox("##vp_mask_slope", &m.slope);
    ImGui::SameLine();
    ImGui::DragFloatRange2("##vp_mask_slope_range", &m.slopeMin, &m.slopeMax, 0.5f, 0.0f, 180.0f, "%.0f deg");
    vpRow("Height", "World Y");
    ImGui::Checkbox("##vp_mask_height", &m.height);
    ImGui::SameLine();
    ImGui::DragFloatRange2("##vp_mask_height_range", &m.heightMin, &m.heightMax, 0.01f, -1e6f, 1e6f, "%.2f");
    vpRow("Curvature", "-1 concave .. 1 convex");
    ImGui::Checkbox("##vp_mask_curvature", &m.curvature);
    ImGui::SameLine();
    ImGui::DragFloatRange2("##vp_mask_curvature_range", &m.curvatureMin, &m.curvatureMax, 0.01f, -1.0f, 1.0f, "%.2f");
    vpRow("Channel", "Only where a channel's value is in the range");
    ImGui::Checkbox("##vp_mask_channel", &m.channel);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.0f);
    ImGui::Combo("##vp_mask_channel_index", &m.channelIndex, "R\0G\0B\0A\0");
    ImGui::SameLine();
    ImGui::DragFloatRange2("##vp_mask_channel_range", &m.channelMin, &m.channelMax, 0.005f, 0.0f, 1.0f, "%.2f");
    vpRow("Invert");
    ImGui::Checkbox("##vp_mask_invert", &m.invert);
    vpRow("");
    ImGui::BeginDisabled(!m.any());
    // what the masks let through, as the element selection: the view shows it
    if (ImGui::Button(ICON_FA_EYE " Preview Mask")) {
        std::vector<ElementSelection> selection;
        for (const TargetRef& ref : tools.actingTargets(sceneId)) {
            std::shared_ptr<const vc::MeshView> mesh = meshView(projectPtr, sceneId, ref.entity, ref.key);
            if (!mesh) continue;
            const vc::TargetData data = targetDataOrInitial(projectPtr, sceneId, ref.entity, ref.key);
            const vc::ApplyOptions options = applyOptions(projectPtr, sceneId, ref.entity, ref.key, true);
            vc::Target all;
            all.element = tools.settings().selectionMode == vc::ElementKind::Vertex ? vc::Element::Vertex : vc::Element::Face;
            const std::vector<vc::Filter> filters = maskFilters(tools.settings());
            vc::ElementKind kind = vc::ElementKind::Vertex;
            vc::Selection picked;
            picked.ids = vc::resolveElements(data, *mesh, all, filters, options, kind);
            picked.kind = kind;
            if (!picked.empty()) selection.push_back(ElementSelection{ref.entity, ref.key, picked});
        }
        setElementSelection(projectPtr, sceneId, std::move(selection), "Preview Mask");
        if (!tools.isArmedIn(sceneId)) tools.armIn(sceneId, PaintTool::Select);
    }
    UIProbe::item("vertexPaint.previewMask");
    ImGui::EndDisabled();
    ImGui::EndTable();
}

void VertexPaintWindow::drawSelection(uint32_t sceneId) {
    if (!vpHeader("Selection")) return;
    VertexPaintTools& tools = VertexPaintTools::get();
    VertexPaintSettings& s = tools.settings();
    const CommandCatalog& catalog = CommandCatalog::editor();
    using Cmd = VertexPaintTools::SelectCommand;
    if (!vpBeginProperties("vp_selection")) return;
    vpRow("Mode", "Vertex: shared values (smooth). Face and Corner: hard edges.");
    static const char* const modes[] = {"Vertex", "Face", "Corner"};
    static const char* const modeCommands[] = {"vertexPaint.mode.vertex", "vertexPaint.mode.face", "vertexPaint.mode.corner"};
    for (int i = 0; i < 3; i++) {
        if (i > 0) ImGui::SameLine();
        if (vpToggle((std::string(modes[i]) + "##vp_mode").c_str(), (int)s.selectionMode == i, catalog.tooltip(modeCommands[i], modes[i]).c_str())) {
            tools.setSelectionMode(sceneId, (vc::ElementKind)i);
        }
    }
    ImGui::SameLine();
    if (vpToggle("X-Ray##vp_xray", s.xray, catalog.tooltip("vertexPaint.xray", "X-Ray: select through to hidden elements").c_str())) s.xray = !s.xray;
    vpRow("Drag", "What a drag of the Select tool draws");
    int shape = (int)s.selectShape;
    if (ImGui::Combo("##vp_shape", &shape, "Box\0Lasso\0")) s.selectShape = (SelectShape)shape;
    vpRow("Select");
    struct Button { const char* label; const char* command; Cmd cmd; };
    static const Button buttons[] = {
        {"All", "vertexPaint.select.all", Cmd::All}, {"None", "vertexPaint.select.none", Cmd::None}, {"Invert", "vertexPaint.select.invert", Cmd::Invert},
        {"Grow", "vertexPaint.select.grow", Cmd::Grow}, {"Shrink", "vertexPaint.select.shrink", Cmd::Shrink}, {"Linked", "vertexPaint.select.linked", Cmd::Linked},
    };
    for (size_t i = 0; i < IM_ARRAYSIZE(buttons); i++) {
        if (i > 0) ImGui::SameLine();
        if (ImGui::SmallButton(buttons[i].label)) tools.selectCommand(sceneId, buttons[i].cmd);
        ImGui::SetItemTooltip("%s", catalog.tooltip(buttons[i].command, buttons[i].label).c_str());
    }
    if (ImGui::SmallButton("Flat Region")) tools.selectCommand(sceneId, Cmd::FlatRegion);
    ImGui::SetItemTooltip("Adjacent faces within the angle of the clicked face: one side of a low-poly model");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
    ImGui::DragFloat("##vp_flat_angle", &s.flatRegionAngle, 0.5f, 0.0f, 180.0f, "%.0f deg");
    ImGui::SameLine();
    if (ImGui::SmallButton("Similar")) tools.selectCommand(sceneId, Cmd::Similar);
    ImGui::SetItemTooltip("Elements of the selection's color, within the tolerance");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
    ImGui::DragFloat("##vp_similar_tol", &s.similar.tolerance, 0.002f, 0.0f, 1.0f, "%.3f");
    vpRow("Similar ignores", "HSV parts Similar Color does not compare");
    ImGui::Checkbox("H##vp_ign_h", &s.similar.ignoreH);
    ImGui::SameLine();
    ImGui::Checkbox("S##vp_ign_s", &s.similar.ignoreS);
    ImGui::SameLine();
    ImGui::Checkbox("V##vp_ign_v", &s.similar.ignoreV);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    vpPercent("##vp_coverage", &s.similar.coverage);
    ImGui::SetItemTooltip("Coverage: the share of a face's corners that must match");
    vpRow("By Normal", "Faces within the angle of the clicked face's normal (up when none)");
    if (ImGui::SmallButton("Select##vp_by_normal")) tools.selectCommand(sceneId, Cmd::ByNormal);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
    ImGui::DragFloat("##vp_normal_angle", &s.byNormalAngle, 0.5f, 0.0f, 180.0f, "%.0f deg");
    vpRow("By Channel Range");
    if (ImGui::SmallButton("Select##vp_by_range")) tools.selectCommand(sceneId, Cmd::ByChannelRange);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.0f);
    ImGui::Combo("##vp_range_channel", &s.rangeChannel, "R\0G\0B\0A\0");
    ImGui::SameLine();
    ImGui::DragFloatRange2("##vp_range", &s.rangeMin, &s.rangeMax, 0.005f, 0.0f, 1.0f, "%.2f");
    vpRow("Keep on exit", "The selection stays when the tool is put down");
    ImGui::Checkbox("##vp_pin", &s.pinSelection);
    ImGui::EndTable();

    const size_t count = tools.selectedCount(sceneId);
    ImGui::BeginDisabled(count == 0);
    if (ImGui::Button((std::string(ICON_FA_FILL " Apply ") + catalog.bindingsText("vertexPaint.apply")).c_str())) tools.applyToSelection(sceneId, false);
    UIProbe::item("vertexPaint.apply");
    ImGui::SetItemTooltip("Face and Corner mode: hard edges. Vertex mode: shared values.");
    ImGui::SameLine();
    if (ImGui::Button("Gradient Across")) tools.gradientAcross(sceneId);
    ImGui::SetItemTooltip("Primary to secondary along the selection's longest side");
    ImGui::SameLine();
    if (ImGui::Button("Copy Color")) {
        std::string hex;
        if (tools.copyColorFromSelection(sceneId, &hex)) ImGui::SetClipboardText(hex.c_str());
    }
    ImGui::SetItemTooltip("The selection's average into the primary color and the clipboard");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", selectionCountText(s.selectionMode, count).c_str());
}

void VertexPaintWindow::drawColorsOnMesh(uint32_t sceneId) {
    if (!vpHeader("Colors on this mesh")) return;
    VertexPaintTools& tools = VertexPaintTools::get();
    const std::vector<TargetRef> targets = tools.actingTargets(sceneId);
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t position = history ? history->position() : 0;
    if (meshColors.sceneId != sceneId || meshColors.historyPosition != position || !(meshColors.targets == targets)) {
        meshColors.sceneId = sceneId;
        meshColors.historyPosition = position;
        meshColors.targets = targets;
        meshColors.entries.clear();
        // R54: the distinct values of every acting target, merged by value
        for (const TargetRef& ref : targets) {
            std::shared_ptr<const vc::MeshView> mesh = meshView(projectPtr, sceneId, ref.entity, ref.key);
            if (!mesh) continue;
            const vc::TargetData data = targetDataOrInitial(projectPtr, sceneId, ref.entity, ref.key);
            for (const vc::PaletteEntry& entry : vc::palette(data, *mesh, 64)) {
                auto same = std::find_if(meshColors.entries.begin(), meshColors.entries.end(), [&](const vc::PaletteEntry& e) { return e.value == entry.value; });
                if (same != meshColors.entries.end()) same->corners += entry.corners;
                else meshColors.entries.push_back(entry);
            }
        }
    }
    if (meshColors.entries.empty()) {
        ImGui::TextDisabled("No vertex colors yet.");
        return;
    }
    if (!ImGui::BeginTable("vp_mesh_colors", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) return;
    ImGui::TableSetupColumn("Swatch");
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Select");
    for (size_t i = 0; i < meshColors.entries.size(); i++) {
        const vc::PaletteEntry entry = meshColors.entries[i];
        ImGui::PushID((int)i);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        // editing the swatch recolors every match (replace_color, one undo step when the window closes)
        Vector4 edited = entry.value;
        ui::ColorFieldOptions options;
        options.label = "Recolor";
        options.width = ImGui::GetFrameHeight() * 2.0f;
        const ui::EditPhase phase = ui::colorField("##vp_mesh_color", edited, options);
        if (phase == ui::EditPhase::Committed && !(edited == entry.value)) tools.recolor(sceneId, entry.value, edited);
        ImGui::TableSetColumnIndex(1);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s  %u", vc::toHex(entry.value, entry.value.w < 1.0f).c_str(), entry.corners);
        ImGui::TableSetColumnIndex(2);
        if (ImGui::SmallButton("Select")) {
            tools.selectByColor(sceneId, entry.value);
            if (!tools.isArmedIn(sceneId)) tools.armIn(sceneId, PaintTool::Select);
        }
        UIProbe::item("vertexPaint.meshColor");
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void VertexPaintWindow::drawGenerate(uint32_t sceneId) {
    (void)sceneId;
    if (!vpHeader("Generate & Bake", false)) return;
    static const Dialog generators[] = {Dialog::FromTexture, Dialog::AmbientOcclusion, Dialog::Curvature, Dialog::Thickness, Dialog::Gradient,
                                        Dialog::Noise, Dialog::Direction, Dialog::TransferFrom, Dialog::Adjust, Dialog::Channels};
    float lineWidth = 0.0f;
    auto button = [&](Dialog d) {
        const std::string label = std::string(dialogTitle(d)) + "...";
        if (vpAction(label.c_str(), lineWidth)) openDialog(d);
        UIProbe::item(std::string("vertexPaint.generate.") + dialogTitle(d));
    };
    for (Dialog d : generators) button(d);
    ImGui::Separator();
    lineWidth = 0.0f;
    button(Dialog::ExportModel);
    button(Dialog::BakeTexture);
}

void VertexPaintWindow::drawView() {
    if (!vpHeader("View")) return;
    VertexPaintTools& tools = VertexPaintTools::get();
    VertexPaintSettings& s = tools.settings();
    const CommandCatalog& catalog = CommandCatalog::editor();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Show");
    static const char* const labels[] = {"RGB", "R", "G", "B", "A"};
    const SceneProject* scene = projectPtr->getSelectedScene();
    const bool vertexView = scene && scene->displaySettings.drawMode == ViewDrawMode::VERTEX_COLOR;
    for (int i = 0; i < 5; i++) {
        ImGui::SameLine();
        const bool on = vertexView && (int)scene->displaySettings.vertexColorChannel == i;
        if (vpToggle((std::string(labels[i]) + "##vp_view").c_str(), on, i == 0 ? catalog.tooltip("vertexPaint.view.rgb", "RGB").c_str() : nullptr)) {
            tools.setViewChannel((ViewVertexColorChannel)i);
        }
    }
    ImGui::SameLine();
    if (vpToggle("Off##vp_view", !vertexView, "The Draw Mode the tool found (Shaded)")) tools.setViewOff();
    ImGui::Checkbox("Wire on selection", &s.wireOnSelection);
    ImGui::SameLine();
    ImGui::Checkbox("Show affected vertices", &s.showAffected);
}

// ==================================================================== Lighting

void VertexPaintWindow::drawLightingAO(SceneProject& scene) {
    if (textureAO && textureAO->job.running) {
        const char* phase = textureAO->previewing ? "Tracing texture AO..." : "Checking and writing texture AO...";
        ImGui::TextDisabled("%s", textureAO->job.cancel.load() ? "Cancelling texture AO..." : phase);
        if (!textureAO->previewing) ImGui::TextWrapped("%s", textureAO->options.path.c_str());
        drawJob();
        return;
    }
    if (job.running) {
        ImGui::TextDisabled("%s", job.lighting ? "Baking vertex AO..." : "Vertex Paint is busy.");
        if (job.lighting) drawJob();
        return;
    }
    if (scene.playState != ScenePlayState::STOPPED) {
        ImGui::TextWrapped("Stop Play to bake ambient occlusion.");
        return;
    }
    const uint32_t sceneId = scene.id;
    const std::vector<Entity> entities = projectPtr->getSelectedEntities(sceneId);
    if (!aoNote.empty() && (aoScene != sceneId || aoSelection != entities || aoPosition != CommandHandle::get(sceneId)->position())) aoNote.clear();
    // Keep the way back available if the user deselects or undoes while looking at a mask.
    float lineWidth = 0.0f;
    auto action = [&](const char* label) { return vpAction(label, lineWidth); };
    auto showShaded = [&]() {
        if (scene.displaySettings.drawMode == ViewDrawMode::VERTEX_COLOR && action("Show Shaded")) {
            scene.displaySettings.drawMode = ViewDrawMode::SHADED;
            scene.needUpdateRender = true;
        }
    };
    if (vpToggle("Vertex Colors", !textureAO, "Store AO in a vertex mask on each selected mesh.") && textureAO) {
        textureAO->clearPreview();
        textureAO.reset();
    }
    const float textureWidth = ImGui::CalcTextSize("AO Texture").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    if (ImGui::GetItemRectSize().x + ImGui::GetStyle().ItemSpacing.x + textureWidth <= ImGui::GetContentRegionAvail().x) ImGui::SameLine();
    if (vpToggle("AO Texture", textureAO != nullptr, "Trace AO per texel on one UV layout. Preview before writing a PNG.") && !textureAO) {
        textureAO = std::make_shared<TextureAOState>();
        textureAO->projectPath = projectPtr->getProjectPath();
    }
    if (textureAO) {
        showShaded();
        drawTextureAO(scene, entities);
        return;
    }
    if (entities.empty()) {
        ImGui::TextWrapped("Select a Mesh or Model to bake AO into its vertex colors.");
        showShaded();
        return;
    }

    // Lighting uses the complete selection and one vertex channel per material. Warn
    // before combining that channel with an existing map on any of the selected parts.
    std::vector<std::pair<TargetRef, vc::ChannelMask>> targets;
    uint64_t vertices = 0;
    size_t texturedParts = 0;
    vc::ChannelMask channels = 0;
    bool setup = false, manual = false, painted = true;
    for (Entity entity : entities) {
        const auto infos = listTargets(projectPtr, sceneId, entity);
        if (infos.empty()) {
            std::string why;
            if (canPaint(projectPtr, sceneId, entity, &why)) why = "Wait for the mesh to load.";
            ImGui::TextWrapped("%s: %s", scene.scene->getEntityName(entity).c_str(), why.c_str());
            showShaded();
            return;
        }
        for (const TargetInfo& info : infos) {
            const vc::ChannelMask mask = info.occlusionChannels;
            if (!mask && info.alphaCandidate) setup = true;
            else if (!vpSingleChannel(mask)) manual = true;
            if (info.hasOcclusionTexture) ++texturedParts;
            vertices += info.vertexCount;
            channels |= mask;
            painted = painted && (info.painted || info.hasAssetColors);
            targets.push_back({{entity, info.key}, mask});
        }
    }
    const std::string name = entities.size() == 1 ? scene.scene->getEntityName(entities.front()) : std::to_string(entities.size()) + " objects";
    ImGui::TextWrapped("%s  /  %llu vertices", name.c_str(), (unsigned long long)vertices);
    if (texturedParts) {
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::WarningText);
        ImGui::TextWrapped("Lit multiplies vertex AO by the existing Occlusion Texture on %zu mesh part%s. "
                           "Check the material to avoid darkening the same contact twice.", texturedParts, texturedParts == 1 ? "" : "s");
        ImGui::PopStyleColor();
    }
    int channel = 0;
    while (channel < 4 && channels != (1 << channel)) channel++;
    if (manual) {
        ImGui::TextWrapped("In each Lit material, set Vertex Color to Masks and map one free channel to Occlusion. "
                           "Use Vertex Paint for custom shaders or partial selections.");
    } else if (setup) {
        ImGui::TextWrapped("Store AO in vertex alpha on new Lit meshes. RGB keeps its tint.");
        if (action("Use A for Occlusion")) {
            aoScene = sceneId;
            aoSelection = entities;
            aoPosition = CommandHandle::get(sceneId)->position();
            aoNote.clear();
            if (!useAlphaForOcclusion(projectPtr, sceneId, entities)) aoNote = "Alpha must be unused and opaque. Map a free channel to Occlusion in the material.";
            else scene.needUpdateRender = true;
        }
    } else {
        if (vpBeginProperties("##lighting_ao")) {
            vpRow("Vertex Mask", "Bake AO replaces only the Occlusion channel on each material.");
            ImGui::TextUnformatted(channel < 4 ? kChannelLetters[channel] : "Per material");
            drawRayFields();
            ImGui::EndTable();
        }
        if (fields.sceneScope)
            ImGui::TextWrapped("Nearby meshes need Contribute Baked Lighting and Cast Shadows.");
        if (action("Bake AO")) {
            EditRequest request;
            request.undoName = "Bake AO";
            vc::Op op;
            op.type = vc::OpType::BakeAO;
            setRayFields(op);
            for (const auto& [ref, mask] : targets) {
                op.channels = mask;
                request.targets.push_back(ref);
                request.perTargetOps.push_back({op});
            }
            aoScene = sceneId;
            aoSelection = entities;
            aoNote.clear();
            runEdit(sceneId, request, true);
        }
        ImGui::SetItemTooltip("Replace the Occlusion mask on all selected meshes in one undo step.");
    }
    const bool viewing = scene.displaySettings.drawMode == ViewDrawMode::VERTEX_COLOR;
    if (!manual && !setup && channel < 4 && painted && (!viewing || (int)scene.displaySettings.vertexColorChannel != channel + 1)) {
        if (action("Show Mask")) VertexPaintTools::get().setViewChannel((ViewVertexColorChannel)(channel + 1));
        ImGui::SetItemTooltip("Inspect this vertex channel in the Scene view. White is fully exposed.");
    } else {
        showShaded();
    }
    if (action("Vertex Paint...")) {
        setOpen(true);
        openDialog(Dialog::AmbientOcclusion);
        fields.useOcclusionMask = !manual && !setup;
    }
    ImGui::SetItemTooltip("Open the AO generator with Vertex Paint's blend and selection. Check Output before applying.");
    if (!aoNote.empty()) ImGui::TextWrapped("%s", aoNote.c_str());
}

void VertexPaintWindow::drawTextureAO(SceneProject& scene, const std::vector<Entity>& entities) {
    const auto state = textureAO;
    TextureAORequest& options = state->options;
    const Entity entity = entities.size() == 1 ? entities.front() : NULL_ENTITY;
    const size_t position = CommandHandle::get(scene.id)->position();
    if (state->sceneId != scene.id || state->entity != entity) {
        state->sceneId = scene.id;
        state->entity = entity;
        options.key = {};
        options.path.clear();
        state->clearPreview();
        state->note.clear();
    }
    if (entity == NULL_ENTITY) {
        ImGui::TextWrapped("Select one Mesh or Model with non-overlapping UVs. Use Vertex Colors to bake several objects together.");
        return;
    }
    const auto targets = listTargets(projectPtr, scene.id, entity);
    if (targets.empty()) {
        state->clearPreview();
        std::string why;
        if (canPaint(projectPtr, scene.id, entity, &why)) why = "Wait for the mesh to load.";
        ImGui::TextWrapped("%s", why.c_str());
        return;
    }
    const std::string name = scene.scene->getEntityName(entity);
    const TargetInfo* target = &targets.front();
    for (const TargetInfo& part : targets) {
        if (part.key == options.key) target = &part;
    }
    ImGui::TextWrapped("%s  /  %u triangles", name.c_str(), target->triangleCount);
    bool changed = state->position != position;
    state->position = position;
    if (vpBeginProperties("##lighting_texture_ao")) {
        if (targets.size() > 1) {
            vpRow("Target", "Each texture covers one mesh part.");
            if (ImGui::BeginCombo("##vp_ao_target", target->name.c_str())) {
                for (const TargetInfo& part : targets) {
                    if (ImGui::Selectable(part.name.c_str(), target == &part)) target = &part;
                }
                ImGui::EndCombo();
            }
        }
        vpRow("UV Set", "Use non-overlapping UVs inside the unit square.\n"
                        "To create UV1, enable Contribute Baked Lighting on a primitive\n"
                        "or Generate Lightmap UVs in a model's import settings.");
        changed |= ImGui::Combo("##vp_ao_uv", &options.uvSet, "UV0\0UV1\0");
        vpRow("Resolution", "Square texture in pixels. Doubling a side traces up to four times as many rays.");
        changed |= ImGui::Combo("##vp_ao_size", &state->resolution, "16\0" "32\0" "64\0" "128\0" "256\0" "512\0" "1024\0" "2048\0" "4096\0");
        options.size = 16 << state->resolution;
        vpRow("Padding", "Extend UV island edges by this many texels to guard against filtering seams.");
        changed |= ImGui::DragInt("##vp_ao_padding", &options.padding, 0.1f, 0, 64, "%d", ImGuiSliderFlags_AlwaysClamp);
        drawRayFields(true);
        ImGui::EndTable();
    }
    if (options.key != target->key) {
        options.key = target->key;
        options.path.clear();
        changed = true;
    }
    // The Vertex Paint dialog can change these fields even when Lighting is closed.
    if (changed || options.rays != fields.rays || options.distance != fields.distance ||
        options.seed != (uint32_t)fields.seed || options.sceneScope != fields.sceneScope) {
        options.rays = fields.rays;
        options.distance = fields.distance;
        options.seed = (uint32_t)fields.seed;
        options.sceneScope = fields.sceneScope;
        state->clearPreview();
        state->note.clear();
    }
    if (options.sceneScope) ImGui::TextWrapped("Nearby meshes need Contribute Baked Lighting and Cast Shadows.");
    if (!state->preview.ok && state->image.valid()) state->clearPreview();
    bool checkOutput = state->preview.ok && !state->image.valid();
    if (checkOutput) {
        if (!state->uploadPreview()) {
            state->clearPreview();
            state->failed = true;
            state->note = "Could not display the AO texture. Try Preview AO again.";
        } else if (options.path.empty()) {
            options.path = vpAOPath(projectPtr, name);
        }
    }

    if (state->preview.ok) {
        if (vpBeginProperties("##lighting_ao_output")) {
            vpRow("Path", "A new .png relative to the assets folder. Existing files are never replaced.");
            char path[512];
            std::snprintf(path, sizeof(path), "%s", options.path.c_str());
            if (ImGui::InputText("##vp_ao_path", path, sizeof(path))) {
                options.path = path;
                state->note.clear();
            }
            checkOutput |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::EndTable();
        }
        checkOutput |= ImGui::Checkbox("Assign to Material", &options.assign);
        ImGui::SetItemTooltip("Use an empty Occlusion slot on a local Lit material. Undo restores the material and keeps the PNG.");
        // Check when the destination changes, never every frame. The actual bake
        // rechecks at start and commit, including changes made outside the editor.
        if (checkOutput) {
            state->note.clear();
            state->failed = !prepareTextureAOOutput(projectPtr, scene.id, entity, options, state->note);
        }
        if (options.assign && target->occlusionChannels) ImGui::TextWrapped("The material already uses vertex AO. Assigning a texture combines both masks.");
    }
    float width = 0.0f;
    if (vpAction(state->preview.ok ? "Refresh Preview" : "Preview AO", width)) startTextureAO(true);
    ImGui::SetItemTooltip("Trace up to %llu rays without changing the material or writing any files.",
                          (unsigned long long)options.size * options.size * options.rays);
    if (state->preview.ok) {
        if (vpAction(options.assign ? "Apply Texture" : "Export PNG", width)) startTextureAO(false);
        ImGui::SetItemTooltip("Trace again and save only if the result matches the preview.");
    }
    if (!state->note.empty()) {
        if (state->failed) ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::WarningText);
        ImGui::TextWrapped("%s", state->note.c_str());
        if (state->failed) ImGui::PopStyleColor();
    }
    const TextureAOResult& preview = state->preview;
    if (!preview.ok) return;
    const float available = ImGui::GetContentRegionAvail().x;
    const float side = std::clamp(available, 1.0f, ImGui::GetFontSize() * 7.5f);
    ImGui::Image(ImTextureRef(state->image.imguiId()), ImVec2(side, side));
    UIProbe::item("lighting.ao.preview");
    if (ImGui::BeginItemTooltip()) {
        const float larger = std::min(512.0f, ImGui::GetIO().DisplaySize.y * 0.55f);
        ImGui::Image(ImTextureRef(state->image.imguiId()), ImVec2(larger, larger));
        ImGui::EndTooltip();
    }
    if (available - side > ImGui::GetFontSize() * 12.0f) ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextWrapped("%.1f%% UV coverage", preview.covered * 100.0f / (options.size * options.size));
    ImGui::TextWrapped("Visibility %.0f%% to %.0f%%", preview.minimum * 100.0f, preview.maximum * 100.0f);
    ImGui::TextWrapped("%.1f%% mean visibility", preview.mean * 100.0f);
    ImGui::TextWrapped("%s", preview.minimum < 1.0f ? "White is fully exposed." :
                       options.sceneScope ? "All white. Check nearby casters and Max Distance." : "All white. Try Scene for nearby contacts.");
    ImGui::EndGroup();
}

void VertexPaintWindow::startTextureAO(bool dryRun) {
    const auto state = textureAO;
    state->note.clear();
    state->job.cancel = false;
    state->job.progress = 0.0f;
    state->job.running = true;
    state->previewing = dryRun;
    TextureAORequest request = state->options;
    request.dryRun = dryRun;
    if (dryRun) state->clearPreview();
    else request.expectedHash = state->preview.hash;
    request.cancelled = [state]() { return state->job.cancel.load(); };
    request.progress = [state](float progress) { state->job.progress = progress; };
    request.done = [state](const TextureAOResult& result) {
        state->job.running = false;
        state->failed = !result.ok && !result.cancelled;
        // Lighting skips the controls while tracing. The edit that invalidated this
        // bake must not also dismiss its error on the first frame back.
        const size_t startedAt = state->position;
        if (const CommandHistory* history = CommandHandle::find(state->sceneId)) state->position = history->position();
        if (!result.ok) {
            if (result.stale || state->position != startedAt) state->preview = {};
            state->note = result.cancelled ? "Cancelled. Nothing changed." : result.error;
        } else if (state->previewing) {
            state->preview = result;
        } else {
            state->preview = {};
            state->note = (result.assigned ? "Assigned " : "Exported ") + state->options.path + ".";
            if (result.assigned) state->note += " Undo restores the material and keeps the PNG.";
            state->options.path.clear();
        }
    };
    const TextureAOResult result = bakeTextureAO(projectPtr, state->sceneId, state->entity, request);
    if (!result.async) request.done(result);
}

// ==================================================================== the dialog window

void VertexPaintWindow::drawRayFields(bool texels) {
    vpRow("Scope", "Object tests each mesh part on its own. Scene includes meshes with\n"
                   "Contribute Baked Lighting and Cast Shadows enabled.\n"
                   "For AO on an Instanced Mesh, choose Object to share a mask across copies.");
    int scope = fields.sceneScope ? 1 : 0;
    bool changed = ImGui::Combo("##vp_ao_scope", &scope, "Object\0Scene\0");
    fields.sceneScope = scope == 1;
    vpRow("Max Distance", "How far each ray travels in world units.");
    changed |= ImGui::DragFloat("##vp_ao_distance", &fields.distance, 0.01f, 0.0001f, 1e5f, "%.4g", ImGuiSliderFlags_AlwaysClamp);
    vpRow("Rays", texels ? "More rays per texel reduce noise and take longer." : "More rays per vertex reduce noise and take longer.");
    changed |= ImGui::DragInt("##vp_ao_rays", &fields.rays, 1.0f, 1, 4096, "%d", ImGuiSliderFlags_AlwaysClamp);
    vpRow("Seed", "Keep this value to repeat the ray directions.");
    changed |= ImGui::DragInt("##vp_ao_seed", &fields.seed, 1.0f, 0, 1 << 30, "%d", ImGuiSliderFlags_AlwaysClamp);
    if (changed) aoNote.clear();
}

void VertexPaintWindow::drawJob() {
    ImGui::ProgressBar(jobProgress(), ImVec2(-ImGui::GetFrameHeight() * 4.0f, 0.0f));
    ImGui::SameLine();
    const bool texture = textureAO && textureAO->job.running;
    ImGui::BeginDisabled(texture ? textureAO->job.cancel.load() : job.cancel.load());
    if (ImGui::Button("Cancel")) cancelJob();
    UIProbe::item(texture ? "lighting.ao.cancel" : "vertexPaint.dialog.cancel");
    ImGui::EndDisabled();
}

bool VertexPaintWindow::dialogFields(uint32_t sceneId) {
    Fields& f = fields;
    if (!vpBeginProperties("vp_dialog")) return false;
    switch (dialog) {
        case Dialog::FromTexture:
            vpRow("Source");
            {
                int source = f.fromMaterial ? 1 : 0;
                if (ImGui::Combo("##vp_ft_source", &source, "Texture asset\0Material slot\0")) f.fromMaterial = source == 1;
            }
            if (f.fromMaterial) {
                vpRow("Slot", "Albedo: the albedo map times the base color factor");
                ImGui::Combo("##vp_ft_slot", &f.materialSlot, "Albedo\0Emissive\0Occlusion\0Metallic Roughness\0");
            } else {
                vpRow("Texture", "An assets-relative path");
                char path[512];
                std::snprintf(path, sizeof(path), "%s", f.texturePath.c_str());
                if (ImGui::InputText("##vp_ft_path", path, sizeof(path))) f.texturePath = path;
                vpRow("Color data (sRGB)");
                ImGui::Checkbox("##vp_ft_srgb", &f.colorData);
            }
            vpRow("UV Set");
            ImGui::Combo("##vp_ft_uv", &f.uvSet, "UV0\0UV1\0");
            vpRow("Samples", "Per corner, stratified (at least 16)");
            ImGui::DragInt("##vp_ft_samples", &f.samples, 1.0f, 16, 1024);
            vpRow("Keep texture seams", "Hard edges where a vertex's corners differ by more than dE 2");
            ImGui::Checkbox("##vp_ft_seams", &f.keepSeams);
            break;
        case Dialog::AmbientOcclusion: {
            const auto& paint = VertexPaintTools::get().settings();
            std::string label = "Vertex Paint (";
            for (int c = 0; c < 4; c++) {
                if (paint.channels & (1 << c)) label += kChannelLetters[c];
            }
            label += ")";
            const char* destinations[] = {"Material Occlusion", label.c_str()};
            vpRow("Output", "Use each Lit material's Occlusion channel or the channels selected in Vertex Paint.");
            int output = f.useOcclusionMask ? 0 : 1;
            if (ImGui::Combo("##vp_ao_output", &output, destinations, 2)) f.useOcclusionMask = output == 0;
            drawRayFields();
            break;
        }
        case Dialog::Thickness:
            drawRayFields();
            break;
        case Dialog::Curvature:
            vpRow("Blur", "Rings of edges");
            ImGui::DragInt("##vp_curv_blur", &f.curvatureBlur, 0.1f, 0, 64);
            break;
        case Dialog::Gradient:
            vpRow("Type");
            ImGui::Combo("##vp_gr_type", &f.gradientType, "Linear\0Radial\0Height\0Axis\0");
            if (f.gradientType <= 1) {
                vpRow("From (world)");
                ImGui::DragFloat3("##vp_gr_from", &f.gradientFrom.x, 0.01f);
                vpRow("To (world)");
                ImGui::DragFloat3("##vp_gr_to", &f.gradientTo.x, 0.01f);
            } else if (f.gradientType == 3) {
                vpRow("Axis");
                ImGui::DragFloat3("##vp_gr_axis", &f.axis.x, 0.01f, -1.0f, 1.0f);
            }
            vpRow("Interpolation");
            ImGui::Combo("##vp_gr_interp", &f.interpolation, "Linear\0OKLab\0HSV\0");
            vpRow("Extend");
            ImGui::Combo("##vp_gr_extend", &f.extend, "Off\0Forward\0Backward\0Both\0");
            vpRow("Element");
            ImGui::Combo("##vp_gr_element", &f.gradientElement, "Vertex\0Face\0");
            break;
        case Dialog::Noise:
            vpRow("Kind");
            ImGui::Combo("##vp_noise_kind", &f.noiseKind, "Value\0Simplex\0Cellular\0");
            vpRow("Scale");
            ImGui::DragFloat("##vp_noise_scale", &f.noiseScale, 0.01f, 0.0001f, 1e4f, "%.3f");
            vpRow("Octaves");
            ImGui::DragInt("##vp_noise_octaves", &f.octaves, 0.1f, 1, 8);
            vpRow("Seed");
            ImGui::DragInt("##vp_noise_seed", &f.seed, 1.0f, 0, 1 << 30);
            vpRow("World space");
            ImGui::Checkbox("##vp_noise_world", &f.noiseWorld);
            break;
        case Dialog::Direction:
            vpRow("Direction", "World; up paints tops (moss), down paints bottoms (dirt)");
            ImGui::DragFloat3("##vp_dir", &f.direction.x, 0.01f, -1.0f, 1.0f);
            vpRow("Range", "smoothstep of the normal against the direction");
            ImGui::DragFloatRange2("##vp_dir_range", &f.rangeMin, &f.rangeMax, 0.005f, -1.0f, 1.0f, "%.2f");
            break;
        case Dialog::TransferFrom: {
            vpRow("Source");
            SceneProject* sceneProject = projectPtr->getScene(sceneId);
            const std::string current = f.transferSource != NULL_ENTITY && sceneProject && sceneProject->scene->isEntityCreated(f.transferSource)
                                            ? sceneProject->scene->getEntityName(f.transferSource) : std::string("(choose)");
            if (ImGui::BeginCombo("##vp_tr_source", current.c_str())) {
                auto components = sceneProject->scene->getComponentArray<VertexColorsComponent>();
                for (size_t i = 0; i < components->size(); i++) {
                    const Entity entity = components->getEntity(i);
                    if (ImGui::Selectable((sceneProject->scene->getEntityName(entity) + "##vp_tr" + std::to_string(entity)).c_str(), f.transferSource == entity)) {
                        f.transferSource = entity;
                    }
                }
                ImGui::EndCombo();
            }
            vpRow("Max Distance");
            ImGui::DragFloat("##vp_tr_dist", &f.maxDistance, 0.001f, 0.00001f, 1e4f, "%.4f");
            vpRow("Normal Angle");
            ImGui::DragFloat("##vp_tr_angle", &f.normalAngle, 0.5f, 0.0f, 180.0f, "%.0f deg");
            vpRow("Unmatched", "Keep their value, or take the nearest overall");
            {
                int unmatched = f.unmatchedNearest ? 1 : 0;
                if (ImGui::Combo("##vp_tr_unmatched", &unmatched, "Keep\0Nearest\0")) f.unmatchedNearest = unmatched == 1;
            }
            break;
        }
        case Dialog::Adjust:
            vpRow("Adjust");
            ImGui::Combo("##vp_adj_kind", &f.adjustKind, "Levels\0Brightness / Contrast\0HSV\0Invert\0Clamp\0");
            if (f.adjustKind == 0) {
                vpRow("Input");
                ImGui::DragFloatRange2("##vp_adj_in", &f.inBlack, &f.inWhite, 0.005f, 0.0f, 1.0f, "%.2f");
                vpRow("Gamma");
                ImGui::DragFloat("##vp_adj_gamma", &f.gamma, 0.01f, 0.01f, 10.0f, "%.2f");
                vpRow("Output");
                ImGui::DragFloatRange2("##vp_adj_out", &f.outBlack, &f.outWhite, 0.005f, 0.0f, 1.0f, "%.2f");
            } else if (f.adjustKind == 1) {
                vpRow("Brightness");
                ImGui::DragFloat("##vp_adj_b", &f.brightness, 0.005f, -1.0f, 1.0f, "%.2f");
                vpRow("Contrast");
                ImGui::DragFloat("##vp_adj_c", &f.contrast, 0.005f, -1.0f, 1.0f, "%.2f");
            } else if (f.adjustKind == 2) {
                vpRow("Hue");
                ImGui::DragFloat("##vp_adj_h", &f.hueShift, 0.5f, -180.0f, 180.0f, "%.0f deg");
                vpRow("Saturation");
                ImGui::DragFloat("##vp_adj_s", &f.saturationShift, 0.005f, -1.0f, 1.0f, "%.2f");
                vpRow("Value");
                ImGui::DragFloat("##vp_adj_v", &f.valueShift, 0.005f, -1.0f, 1.0f, "%.2f");
            }
            break;
        case Dialog::Channels:
            vpRow("Operation");
            ImGui::Combo("##vp_ch_kind", &f.channelKind, "Copy\0Swap\0Invert\0Pack\0");
            if (f.channelKind == 0 || f.channelKind == 1) {
                vpRow("From");
                ImGui::Combo("##vp_ch_src", &f.sourceChannel, "R\0G\0B\0A\0");
                vpRow("To");
                ImGui::Combo("##vp_ch_dst", &f.destChannel, "R\0G\0B\0A\0");
            } else if (f.channelKind == 2) {
                vpRow("Channel");
                ImGui::Combo("##vp_ch_inv", &f.sourceChannel, "R\0G\0B\0A\0");
            } else {
                for (int c = 0; c < 4; c++) {
                    vpRow(kChannelLetters[c], "Packed from a channel, or a constant");
                    int source = f.packSource[c] + 1;
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
                    if (ImGui::Combo((std::string("##vp_pack") + std::to_string(c)).c_str(), &source, "Constant\0R\0G\0B\0A\0")) f.packSource[c] = source - 1;
                    if (f.packSource[c] < 0) {
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(-1.0f);
                        ImGui::DragFloat((std::string("##vp_packc") + std::to_string(c)).c_str(), &f.packConstant[c], 0.005f, 0.0f, 1.0f, "%.2f");
                    }
                }
            }
            break;
        case Dialog::ExportModel: {
            vpRow("Path", "A new .glb, project-relative under assets");
            char path[512];
            std::snprintf(path, sizeof(path), "%s", f.exportPath.c_str());
            if (ImGui::InputText("##vp_ex_path", path, sizeof(path))) f.exportPath = path;
            vpRow("Split hard edges", "Corner values become their own vertices in the file");
            ImGui::Checkbox("##vp_ex_split", &f.splitHardEdges);
            vpRow("Replace in scene", "The Model uses the new file and the component goes, in one undo step");
            ImGui::Checkbox("##vp_ex_replace", &f.replaceInScene);
            break;
        }
        case Dialog::BakeTexture: {
            const std::vector<TargetRef> targets = VertexPaintTools::get().actingTargets(sceneId);
            vpRow("Target");
            SceneProject* sceneProject = projectPtr->getScene(sceneId);
            f.bakeTarget = std::clamp(f.bakeTarget, 0, std::max(0, (int)targets.size() - 1));
            const std::string current = targets.empty() || !sceneProject ? std::string("(none)")
                : sceneProject->scene->getEntityName(targets[(size_t)f.bakeTarget].entity) + " / " + targets[(size_t)f.bakeTarget].key.describe();
            if (ImGui::BeginCombo("##vp_bk_target", current.c_str())) {
                for (size_t i = 0; i < targets.size(); i++) {
                    const std::string name = sceneProject->scene->getEntityName(targets[i].entity) + " / " + targets[i].key.describe() + "##vp_bk" + std::to_string(i);
                    if (ImGui::Selectable(name.c_str(), f.bakeTarget == (int)i)) f.bakeTarget = (int)i;
                }
                ImGui::EndCombo();
            }
            vpRow("Path", "A new .png, project-relative under assets");
            char path[512];
            std::snprintf(path, sizeof(path), "%s", f.bakePath.c_str());
            if (ImGui::InputText("##vp_bk_path", path, sizeof(path))) f.bakePath = path;
            vpRow("Size");
            {
                static const int sizes[] = {256, 512, 1024, 2048, 4096};
                int index = 2;
                for (int i = 0; i < 5; i++) {
                    if (sizes[i] == f.bakeSize) index = i;
                }
                if (ImGui::Combo("##vp_bk_sizes", &index, "256\0" "512\0" "1024\0" "2048\0" "4096\0")) f.bakeSize = sizes[index];
            }
            vpRow("Padding", "Texels the edges dilate into");
            ImGui::DragInt("##vp_bk_pad", &f.bakePadding, 0.1f, 0, 64);
            vpRow("UV Set");
            ImGui::Combo("##vp_bk_uv", &f.bakeUvSet, "UV0\0UV1\0");
            vpRow("sRGB", "Off: linear values, for data");
            ImGui::Checkbox("##vp_bk_srgb", &f.bakeSrgb);
            break;
        }
        case Dialog::None:
            break;
    }
    ImGui::EndTable();
    return true;
}

void VertexPaintWindow::drawDialog(uint32_t sceneId) {
    if (dialog == Dialog::None) return;
    bool open = true;
    const std::string title = std::string("Vertex Paint: ") + dialogTitle(dialog) + "###VertexPaintDialog";
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 24.0f, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        if (!open && !job.running) dialog = Dialog::None;
        return;
    }
    // auto-resize follows the widest item: the stretched fields have none, so a floor keeps the width
    ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 22.0f, 0.0f));
    const size_t targets = VertexPaintTools::get().actingTargets(sceneId).size();
    ImGui::TextDisabled("On %zu target%s%s", targets, targets == 1 ? "" : "s", VertexPaintTools::get().selectedCount(sceneId) ? ", the selection only" : "");
    ImGui::BeginDisabled(isJobRunning());
    dialogFields(sceneId);
    ImGui::EndDisabled();
    if (isJobRunning()) {
        if (textureAO && textureAO->job.running) ImGui::TextDisabled("Lighting is baking an AO texture.");
        drawJob();
    } else {
        const char* action = dialog == Dialog::ExportModel ? "Export" : dialog == Dialog::BakeTexture ? "Bake" : "Apply";
        if (ImGui::Button(action)) runDialog();
        UIProbe::item("vertexPaint.dialog.run");
        ImGui::SameLine();
        if (ImGui::Button("Close")) open = false;
    }
    if (!dialogNote.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
        ImGui::TextUnformatted(dialogNote.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    if (!open && !job.running) dialog = Dialog::None;
}

}  // namespace jasperengine::editor::vertexcolor

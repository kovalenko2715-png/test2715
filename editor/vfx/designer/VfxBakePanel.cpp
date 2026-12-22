// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The Visual Effect Designer's Bake and Record panels (docs/specs/VFX-visual-effects.md R44-R46,
// R89): R44's and R46's options as rows inside the window (never a native save dialog), the sheet
// shown before anything is written, its size per platform against the budget, the capture's
// progress, and the files written as one undo step. The bake itself is vfx/VfxBake.h's, the one
// bake_vfx runs; its steps run on the editor's main-thread tasks, inside the frames that draw.

#include "vfx/designer/VfxDesignerParts.h"

#include "vfx/designer/VfxPanelImage.h"

#include "EditorHost.h"
#include "PostProcessingPresets.h"
#include "Project.h"
#include "Theme.h"
#include "vfx/VfxBake.h"
#include "vfx/VisualEffectDocument.h"

#include "vfx/VfxDocument.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>

namespace fs = std::filesystem;

namespace jasperengine::editor::vfxedit {

namespace {

    struct VfxBakepChoice {
        const char* token;
        const char* label;
    };

    const VfxBakepChoice VFX_BAKEP_OUTPUTS[] = {
        {"sprite_sheet", "Sprite Sheet"}, {"sequence", "PNG Sequence"}, {"still", "Still"}, {"baked", "Baked"}};
    const VfxBakepChoice VFX_BAKEP_VIEWS[] = {{"front", "Front"}, {"three_quarter", "Three Quarter"}, {"side", "Side"}, {"top", "Top"}};
    const int VFX_BAKEP_CELLS[] = {64, 128, 256, 512, 1024};
    // a video's sizes within the capture's 1024 px a side
    const int VFX_BAKEP_RESOLUTIONS[][2] = {{1024, 576}, {960, 540}, {640, 360}, {576, 1024}, {720, 720}, {512, 512}};
    const int VFX_BAKEP_VIDEO_FPS[] = {24, 30, 60};
    // how often the Baked data's status is read again from disk
    constexpr double VFX_BAKEP_STATUS_SECONDS = 1.0;

    bool vfxBakepInput(const char* label, const char* hint, std::string& value, float width) {
        char buffer[512];
        std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
        ImGui::SetNextItemWidth(width);
        if (ImGui::InputTextWithHint(label, hint, buffer, sizeof(buffer))) {
            value = buffer;
            return true;
        }
        return false;
    }

    void vfxBakepText(const ImVec4& color, const std::string& text) {
        if (text.empty()) return;
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }

    const char* vfxBakepStatusText(VfxBakeStatus status) {
        switch (status) {
            case VfxBakeStatus::None:
                return "No Baked data beside the effect.";
            case VfxBakeStatus::Current:
                return "The Baked data beside the effect is current.";
            case VfxBakeStatus::Stale:
                return "The Baked data beside the effect is stale: the effect changed since. Bake it again.";
            case VfxBakeStatus::Unreadable:
                return "The Baked data beside the effect does not read. Bake it again.";
        }
        return "";
    }

}

struct VfxBakePanel::Impl {
    // a run and whether it writes its files once they are made
    struct Run {
        std::shared_ptr<VfxBakeRun> run;
        bool write = false;
        bool overwrite = false;
    };

    // steps the run on the main thread's tasks, one per editor frame, until it stops; a run that
    // writes commits there, so it finishes even while the panel is not drawn
    static void schedule(std::weak_ptr<Run> weak) {
        getEditorHost().enqueueMainThreadTask([weak]() {
            std::shared_ptr<Run> s = weak.lock();
            if (!s) return;
            if (!s->run->step()) {
                schedule(weak);
                return;
            }
            if (s->write && s->run->state() == VfxBakeRun::State::Ready) s->run->commit(s->overwrite);
        });
    }

    bool open = false;
    Kind kind = Kind::Bake;
    std::string forPath;            // the effect the rows below were filled for

    // Bake (R44)
    int output = 0;
    int fps = 30;
    bool wholeEffect = true;
    float rangeStart = 0.0f;
    float rangeEnd = 1.0f;
    int cell = 2;                   // VFX_BAKEP_CELLS index
    int view = 0;
    bool includeLook = false;
    std::string name;
    std::string folder;
    bool overwrite = false;

    // Record Video (R46)
    int videoFps = 1;
    int resolution = 0;
    int background = 0;
    std::string look;               // "": the effect's preview Look; "none": no Look
    bool mov = false;

    std::shared_ptr<Run> current;
    VfxPanelImage sheet;
    bool sheetShown = false;
    std::string error;
    std::string message;

    VfxBakeStatus status = VfxBakeStatus::None;
    uint64_t statusRev = 0;
    double statusAt = -1.0;

    void reset(const VfxDesignerContext& c) {
        forPath = c.document->projectPath();
        const fs::path effect(forPath);
        name = effect.stem().string();
        folder = effect.parent_path().generic_string();
        rangeEnd = c.document->doc().duration;
        const std::vector<std::string>& backgrounds = vfx::previewBackgrounds();
        const auto at = std::find(backgrounds.begin(), backgrounds.end(), c.document->doc().preview.background);
        background = at == backgrounds.end() ? 0 : (int)(at - backgrounds.begin());
        current.reset();
        sheet.reset();
        sheetShown = false;
        error.clear();
        message.clear();
        statusAt = -1.0;
    }

    VfxBakeSettings settings(const VfxDesignerContext& c) const {
        VfxBakeSettings s;
        s.name = name;
        s.hasFolder = true;
        s.folder = folder;
        s.overwrite = overwrite;
        if (kind == Kind::Record) {
            s.output = "video";
            s.fps = VFX_BAKEP_VIDEO_FPS[videoFps];
            s.cellWidth = VFX_BAKEP_RESOLUTIONS[resolution][0];
            s.cellHeight = VFX_BAKEP_RESOLUTIONS[resolution][1];
            s.view = "three_quarter";
            s.background = vfx::previewBackgrounds()[(size_t)background];
            s.includeLook = look != "none" && (!look.empty() || !c.document->doc().preview.look.empty());
            s.look = look == "none" ? std::string() : look;
            s.mov = mov;
            return s;
        }
        s.output = VFX_BAKEP_OUTPUTS[output].token;
        s.fps = fps;
        if (!wholeEffect) {
            s.start = rangeStart;
            s.end = rangeEnd;
        }
        s.cellWidth = s.cellHeight = VFX_BAKEP_CELLS[cell];
        s.view = VFX_BAKEP_VIEWS[view].token;
        s.includeLook = includeLook;
        return s;
    }

    // a run of the rows' options; `write`: commit as soon as the files are made
    void begin(const VfxDesignerContext& c, bool write) {
        error.clear();
        message.clear();
        sheet.reset();
        sheetShown = false;
        VfxBakePlan plan;
        if (!planVfxBake(c.document->doc(), c.document->projectPath(), settings(c), plan, error)) return;
        if (kind == Kind::Record) {
            error = vfxVideoRefusal(plan.settings.mov);
            if (!error.empty()) return;
        }
        auto s = std::make_shared<Run>();
        s->run = std::make_shared<VfxBakeRun>(c.project, plan);
        s->write = write;
        s->overwrite = overwrite;
        current = s;
        schedule(s);
    }

    void drawBakeRows(const VfxDesignerContext& c);
    void drawRecordRows(const VfxDesignerContext& c);
    void drawRun(const VfxDesignerContext& c);
};

void VfxBakePanel::Impl::drawBakeRows(const VfxDesignerContext& c) {
    const float width = Theme::dpi(160.0f);
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("Output", VFX_BAKEP_OUTPUTS[output].label)) {
        for (int i = 0; i < (int)(sizeof(VFX_BAKEP_OUTPUTS) / sizeof(VFX_BAKEP_OUTPUTS[0])); i++) {
            if (ImGui::Selectable(VFX_BAKEP_OUTPUTS[i].label, output == i)) output = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Sprite Sheet: a plain grid any sprite reads. PNG Sequence and Still: images. Baked: what a Visual Effect "
                          "with Render Mode Baked plays.");
    ImGui::SetNextItemWidth(width);
    ImGui::SliderInt("FPS", &fps, 1, 60);
    ImGui::Checkbox("Whole Effect", &wholeEffect);
    if (!wholeEffect) {
        const float duration = c.document->doc().duration;
        ImGui::SetNextItemWidth(width);
        ImGui::DragFloatRange2("Frame Range", &rangeStart, &rangeEnd, 0.01f, 0.0f, std::max(duration, 0.01f) * 4.0f, "%.2f s", "%.2f s");
    }
    ImGui::SetNextItemWidth(width);
    char cellLabel[16];
    std::snprintf(cellLabel, sizeof(cellLabel), "%d px", VFX_BAKEP_CELLS[cell]);
    if (ImGui::BeginCombo("Cell Size", cellLabel)) {
        for (int i = 0; i < (int)(sizeof(VFX_BAKEP_CELLS) / sizeof(VFX_BAKEP_CELLS[0])); i++) {
            std::snprintf(cellLabel, sizeof(cellLabel), "%d px", VFX_BAKEP_CELLS[i]);
            if (ImGui::Selectable(cellLabel, cell == i)) cell = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("View", VFX_BAKEP_VIEWS[view].label)) {
        for (int i = 0; i < (int)(sizeof(VFX_BAKEP_VIEWS) / sizeof(VFX_BAKEP_VIEWS[0])); i++) {
            if (ImGui::Selectable(VFX_BAKEP_VIEWS[i].label, view == i)) view = i;
        }
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(c.document->doc().preview.look.empty());
    ImGui::Checkbox("Include Look", &includeLook);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", c.document->doc().preview.look.empty() ? "The effect has no preview Look (Library > Looks)."
                                                                         : "The effect's preview Look on every frame (its alpha is then approximate).");
}

void VfxBakePanel::Impl::drawRecordRows(const VfxDesignerContext& c) {
    const float width = Theme::dpi(160.0f);
    ImGui::SetNextItemWidth(width);
    char label[32];
    std::snprintf(label, sizeof(label), "%d", VFX_BAKEP_VIDEO_FPS[videoFps]);
    if (ImGui::BeginCombo("FPS", label)) {
        for (int i = 0; i < (int)(sizeof(VFX_BAKEP_VIDEO_FPS) / sizeof(VFX_BAKEP_VIDEO_FPS[0])); i++) {
            std::snprintf(label, sizeof(label), "%d", VFX_BAKEP_VIDEO_FPS[i]);
            if (ImGui::Selectable(label, videoFps == i)) videoFps = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(width);
    std::snprintf(label, sizeof(label), "%d x %d", VFX_BAKEP_RESOLUTIONS[resolution][0], VFX_BAKEP_RESOLUTIONS[resolution][1]);
    if (ImGui::BeginCombo("Resolution", label)) {
        for (int i = 0; i < (int)(sizeof(VFX_BAKEP_RESOLUTIONS) / sizeof(VFX_BAKEP_RESOLUTIONS[0])); i++) {
            std::snprintf(label, sizeof(label), "%d x %d", VFX_BAKEP_RESOLUTIONS[i][0], VFX_BAKEP_RESOLUTIONS[i][1]);
            if (ImGui::Selectable(label, resolution == i)) resolution = i;
        }
        ImGui::EndCombo();
    }
    const std::vector<std::string>& backgrounds = vfx::previewBackgrounds();
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("Background", backgrounds[(size_t)background].c_str())) {
        for (size_t i = 0; i < backgrounds.size(); i++) {
            if (ImGui::Selectable(backgrounds[i].c_str(), background == (int)i)) background = (int)i;
        }
        ImGui::EndCombo();
    }
    const std::string& effectLook = c.document->doc().preview.look;
    const PostProcessingPreset* chosen = look.empty() || look == "none" ? nullptr : findPostProcessingPreset(look);
    const std::string lookLabel = look == "none" ? std::string("None")
                                  : chosen       ? chosen->name
                                                 : "The Effect's" + (effectLook.empty() ? std::string(" (none)") : " (" + effectLook + ")");
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("Look", lookLabel.c_str())) {
        if (ImGui::Selectable("The Effect's", look.empty())) look.clear();
        if (ImGui::Selectable("None", look == "none")) look = "none";
        for (const PostProcessingPreset* p : listPostProcessingPresets(PostProcessingPresetFilter::LOOKS)) {
            if (ImGui::Selectable(p->name.c_str(), look == p->id)) look = p->id;
        }
        ImGui::EndCombo();
    }
    if (ImGui::RadioButton("MP4", !mov)) mov = false;
    ImGui::SameLine();
    if (ImGui::RadioButton("MOV", mov)) mov = true;
    ImGui::SetItemTooltip("MOV is ProRes 422 HQ (FFmpeg with prores_ks)");
    // R46: says so when FFmpeg is missing, with the Recorder's reason
    vfxBakepText(Theme::Colors::WarningText, vfxVideoRefusal(mov));
}

void VfxBakePanel::Impl::drawRun(const VfxDesignerContext& c) {
    if (!current) return;
    const VfxBakeRun& run = *current->run;
    if (!run.finished()) {
        ImGui::ProgressBar((float)run.progress(), ImVec2(-FLT_MIN, 0.0f), run.phase().c_str());
        if (ImGui::Button("Cancel")) current->run->cancel();
        return;
    }
    if (run.state() == VfxBakeRun::State::Failed) {
        vfxBakepText(Theme::Colors::ErrorText, run.error());
        return;
    }
    const VfxBakeOutputFiles& made = run.output();
    // the sheet before anything is written (R89)
    if (!sheetShown) {
        sheetShown = true;
        if (!made.sheet.isEmpty()) sheet.set(made.sheet);
    }
    if (const uint64_t texture = sheet.texture()) {
        const float side = Theme::dpi(220.0f);
        const float scale = std::min(side / (float)sheet.width(), side / (float)sheet.height());
        ImGui::Image((ImTextureID)texture, ImVec2((float)sheet.width() * scale, (float)sheet.height() * scale));
    }
    char line[160];
    std::snprintf(line, sizeof(line), "%d frame(s) of %d x %d px", made.frames, made.width, made.height);
    ImGui::TextUnformatted(line);
    if (!made.sizes.empty() && ImGui::BeginTable("##sizes", 3, ImGuiTableFlags_SizingFixedFit)) {
        for (const VfxBakeSizeRow& row : made.sizes) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.family.c_str());
            ImGui::TableNextColumn();
            std::snprintf(line, sizeof(line), "%.2f MiB of %.1f", row.mib, row.budgetMiB);
            ImGui::TextUnformatted(line);
            ImGui::TableNextColumn();
            if (row.over) vfxBakepText(Theme::Colors::ErrorText, "over budget");
            else ImGui::TextUnformatted("fits");
        }
        ImGui::EndTable();
    }
    for (const std::string& w : made.warnings) vfxBakepText(Theme::Colors::WarningText, w);
    for (const VfxBakeFile& f : made.files) ImGui::BulletText("%s", f.path.c_str());
    if (run.state() == VfxBakeRun::State::Done) {
        vfxBakepText(Theme::Colors::SubtleText, made.files.empty() ? std::string("Nothing to write.") : "Written as one undo step.");
        return;
    }
    // Ready: a preview, or a write that was refused (a file exists): write it now
    if (!run.error().empty()) vfxBakepText(Theme::Colors::ErrorText, run.error());
    ImGui::Checkbox("Overwrite", &overwrite);
    ImGui::SameLine();
    ImGui::BeginDisabled(made.files.empty() || !c.project);
    if (ImGui::Button("Write Files")) {
        if (current->run->commit(overwrite)) message = "Wrote " + std::to_string(made.files.size()) + " file(s) as one undo step.";
    }
    ImGui::EndDisabled();
}

VfxBakePanel::VfxBakePanel() : impl(std::make_unique<Impl>()) {}

VfxBakePanel::~VfxBakePanel() = default;

void VfxBakePanel::open(Kind kind) {
    if (impl->kind != kind) {
        impl->current.reset();
        impl->sheet.reset();
        impl->sheetShown = false;
        impl->error.clear();
        impl->message.clear();
    }
    impl->kind = kind;
    impl->open = true;
}

bool VfxBakePanel::isOpen() const {
    return impl->open;
}

void VfxBakePanel::draw(const VfxDesignerContext& context) {
    Impl& s = *impl;
    if (!s.open || !context.document) return;
    if (s.forPath != context.document->projectPath()) s.reset(context);

    ImGui::PushID("vfxBakePanel");
    ImGui::TextUnformatted(s.kind == Kind::Bake ? "Bake" : "Record Video");
    ImGui::SameLine();
    if (ImGui::SmallButton("Close")) {
        s.open = false;
        s.current.reset();
        s.sheet.reset();
        ImGui::PopID();
        return;
    }
    const bool running = s.current && !s.current->run->finished();
    ImGui::BeginDisabled(running);
    if (s.kind == Kind::Bake) s.drawBakeRows(context);
    else s.drawRecordRows(context);
    const float width = Theme::dpi(160.0f);
    vfxBakepInput("Folder", "project-relative folder", s.folder, width);
    vfxBakepInput("Name", "file name", s.name, width);
    ImGui::Checkbox("Overwrite Files", &s.overwrite);
    ImGui::EndDisabled();

    if (s.kind == Kind::Bake) {
        // R44: a bake older than its document is stale
        const double now = ImGui::GetTime();
        if (s.statusRev != context.document->rev() || s.statusAt < 0.0 || now - s.statusAt > VFX_BAKEP_STATUS_SECONDS) {
            s.status = vfxBakeStatusOnDisk(context.project, context.document->doc(), context.document->projectPath());
            s.statusRev = context.document->rev();
            s.statusAt = now;
        }
        vfxBakepText(s.status == VfxBakeStatus::Current || s.status == VfxBakeStatus::None ? Theme::Colors::SubtleText : Theme::Colors::WarningText,
                     vfxBakepStatusText(s.status));
    }

    ImGui::BeginDisabled(running || !context.project);
    if (s.kind == Kind::Bake) {
        if (ImGui::Button("Preview")) s.begin(context, false);
        ImGui::SetItemTooltip("Capture and show the sheet and its size; nothing is written");
        ImGui::SameLine();
        if (ImGui::Button("Bake")) s.begin(context, true);
    } else {
        if (ImGui::Button("Record")) s.begin(context, true);
    }
    ImGui::EndDisabled();
    vfxBakepText(Theme::Colors::ErrorText, s.error);
    vfxBakepText(Theme::Colors::SubtleText, s.message);
    s.drawRun(context);
    ImGui::PopID();
}

}

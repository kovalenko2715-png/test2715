// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R90-R99)
// - Purpose: what the `vfx` group's tools share (VfxTools.cpp: list_vfx_library, get_vfx, edit_vfx;
//   VfxToolsRender.cpp: preview_vfx, bake_vfx and the renders of the others): `.vfx` paths, the
//   documents the tools keep open (so `rev` keeps rising across calls) with the texts of their recent
//   revisions (`compare: rev:<n>`), the JSON flavours (the tools' nlohmann::json and the documents'
//   ordered_json), the op context, PNG results and the one-shot render job.
// - Thread-safety: main thread.

#pragma once

#include "mcp/McpCall.h"
#include "mcp/McpJson.h"
#include "pose/PoseImage.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxOps.h"
#include "vfx/VfxPreviewRender.h"
#include "vfx/VfxReport.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {
    class VisualEffectDocument;
}

namespace jasperengine::editor::mcp::vfxtools {

    vfx::Json toOrdered(const Json& value);
    Json fromOrdered(const vfx::Json& value);

    // a `.vfx` argument (project- or assets-relative): its absolute and project-relative paths;
    // false with `error` (naming the fix)
    bool resolveVfxPath(Project* project, const std::string& given, bool mustExist, std::filesystem::path& absolute, std::string& relative,
                        std::string& error);

    // The document of a path, kept open for the session (the registry holds documents weakly: one
    // closed after each call would start its rev again). Records the text of its current rev.
    std::shared_ptr<vfxedit::VisualEffectDocument> keptDocument(Project* project, const std::filesystem::path& absolute, std::string& error);
    // records the document's current text under its rev (the 16 newest per document are kept)
    void rememberRevision(const vfxedit::VisualEffectDocument& document);
    // the text the document held at `rev`, false when this session did not keep it
    bool revisionText(const vfxedit::VisualEffectDocument& document, uint64_t rev, std::string& text);
    // the revs kept for the document, newest first
    std::vector<uint64_t> keptRevisions(const vfxedit::VisualEffectDocument& document);

    // the op context of an effect (the library, its project-relative path)
    vfxedit::VfxOpContext opContext(Project* project, const std::string& relative);
    // an op refusal: its sentence and "Nothing was applied.", and its parts as JSON
    std::string opErrorText(const vfxedit::VfxOpError& error);
    Json opErrorJson(const vfxedit::VfxOpError& error);

    // PNG bytes of an image as a ToolResult image; false for an empty image
    bool pngImage(const PoseImage& image, ToolImage& out, std::vector<uint8_t>* png = nullptr);
    // a save_path argument: a project-relative .png a tool may write; false with `error`
    bool resolveSavePath(Project* project, const std::string& given, std::filesystem::path& target, std::string& error);
    // writes the PNG beneath the project (the call's own write, not an outside change)
    bool writePng(Project* project, const std::filesystem::path& target, const std::vector<uint8_t>& png, std::string& error);

    // The request fields preview_vfx, edit_vfx's preview and the library sheet share (view,
    // background, look, platform, seed); false with `error` naming the valid values
    bool readViewArgs(const Json& args, vfxedit::VfxPreviewRequest& request, std::string& error);

    // Runs `work` on the next editor frame as a job (its images and text are the reply's), the
    // call waiting per `wait` / `timeout_seconds` (default true, 120 s); `work` finishes the job.
    // A result marked notReady (the renderer said `not_ready:`: shaders or textures still loading)
    // runs `work` again on a later frame, for at most VFX_NOT_READY_SECONDS, then stands as it is.
    struct VfxTaskResult {
        bool ok = true;
        bool notReady = false;
        std::string text;
        Json structured = Json::object();
        std::vector<ToolImage> images;
    };
    inline constexpr double VFX_NOT_READY_SECONDS = 120.0;
    // the renderer's error asks to be called again on a later frame
    inline bool vfxNotReady(const std::string& error) {
        return error.rfind("not_ready", 0) == 0;
    }
    void runVfxTask(const CallPtr& call, const std::string& kind, const std::string& title, std::function<VfxTaskResult()> work);
    // the same, ticking `tick` once per editor frame until it returns true (bake_vfx's video
    // waits for its encoder); `tick` fills `result`
    void runVfxTicks(const CallPtr& call, const std::string& kind, const std::string& title, std::function<bool(VfxTaskResult& result)> tick);

    // ---- the handlers (VfxTools.cpp, VfxToolsRender.cpp)

    void listVfxLibraryTool(const CallPtr& call);
    void getVfxTool(const CallPtr& call);
    void editVfxTool(const CallPtr& call);
    void previewVfxTool(const CallPtr& call);
    void bakeVfxTool(const CallPtr& call);

    // list_vfx_library {sheet}: the variants as numbered rows (VfxToolsRender.cpp)
    void renderLibrarySheet(const CallPtr& call, std::vector<vfxedit::VfxVariant> variants, Json structured, const std::string& text);
    // edit_vfx {preview}: a small filmstrip of `document` added to the edit's reply (VfxToolsRender.cpp)
    void replyWithPreview(const CallPtr& call, const std::string& relative, const vfx::VfxDocument& document, const Json& preview, Json structured,
                          const std::string& text);

}

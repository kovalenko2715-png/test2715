// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R43-R46, R89, AC24, AC25)
// - Purpose: the one bake of a Visual Effect, shared by bake_vfx (MCP) and the Designer's Bake and
//   Record panels (VfxBakePanel), so both write the same files with the same messages:
//   - planVfxBake checks the options and resolves them into a capture request (pure);
//   - VfxBakeRun captures the frames a few at a time, one step per editor frame (a capture that
//     waits for shaders or textures, `not_ready:`, is tried again on the next step), then makes the
//     output's files (vfxBakeFiles, pure) or, for a video, encodes the opaque frames through the
//     user's FFmpeg on a thread of its own (the Recorder's encoder pick and command line);
//   - commit() writes the files as one undo step whose undo removes them (VfxSheetWriter::commit).
//   Nothing is written before commit(): a caller can show the sheet first (R89).
// - Outputs: "" (the sheet image only), sprite_sheet, sequence, still, baked, video (R44, R46).
// - Staleness (R44): a Baked index records the recipe hash of the document it was made from
//   (vfx::bakeRecipeHash); vfxBakeStatus compares it with the document's. The bake's options (fps,
//   view, cell size, an Included Look) are recorded apart, in the index's `options`: a bake made
//   with other options is current all the same, only a changed document makes it stale.
// - Thread-safety: main thread; the encoder's thread only touches its own shared state.

#pragma once

#include "VfxPreviewRender.h"
#include "VfxSheetWriter.h"

#include "pose/PoseImage.h"
#include "vfx/VfxDocument.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::editor {
    class Project;
    struct TitleFlipbookBudget;
}

namespace jasperengine::editor::vfxedit {

    struct VfxBakeSettings {
        std::string output;             // "", sprite_sheet, sequence, still, baked or video
        double start = 0.0;             // seconds of the clip
        double end = -1.0;              // < 0: the effect's duration (plus a one-shot's particle tail)
        double fps = 30.0;              // 1 to 60
        bool hasFrames = false;         // frames, not fps: `frames` spread over [start, end or duration]
        int frames = 0;
        int cellWidth = 256;            // 16 to 1024 pixels (a video's sides are made even)
        int cellHeight = 256;
        std::string view = "front";     // front, three_quarter, side, top
        bool includeLook = false;       // R44 Include Look (a video always shows its Look)
        std::string look;               // "": the document's preview.look
        std::string background;         // a video's background; "": the document's preview background
        std::string name;               // "": the effect's file stem; a video's ".mp4" or ".mov" ending picks the container
        bool hasFolder = false;         // false: the effect's folder
        std::string folder;             // project-relative
        bool overwrite = false;
        bool mov = false;               // a video: MOV (ProRes 422 HQ) instead of MP4
    };

    struct VfxBakePlan {
        std::string relative;           // the effect, project-relative
        std::string stem;               // the effect's file stem
        VfxBakeSettings settings;       // resolved: name without its movie ending, folder, fps, even video sides
        VfxCaptureRequest capture;
        std::vector<std::string> notes; // said with the result ("The Baked render mode ... reads ...")
    };

    // the output names bake_vfx takes; false for another
    bool isVfxBakeOutput(std::string_view output);
    // "Bake Visual Effect", or "Record Visual Effect Video" for a video
    const char* vfxBakeStepName(const std::string& output);

    // Checks `settings` against `document` (at `relative`) and resolves them; false with `error`, one
    // sentence naming the fix
    bool planVfxBake(const vfx::VfxDocument& document, const std::string& relative, const VfxBakeSettings& settings, VfxBakePlan& plan,
                     std::string& error);

    // what a capture's frames make
    struct VfxBakeOutputFiles {
        int frames = 0;
        int width = 0, height = 0;          // a frame's pixels
        PoseImage sheet;                    // every frame on one grid (the frame itself for a still)
        VfxSpriteSheetLayout layout;
        std::vector<VfxBakeFile> files;     // empty for "" (nothing to write) and before a video is encoded
        std::vector<std::string> warnings;  // the plan's notes, the capture's and the sheet's
        int sizedWidth = 0, sizedHeight = 0;    // the sheet the size report is of
        bool baked = false;                 // the Baked output's packing below is filled
        int bakedWidth = 0, bakedHeight = 0;
        size_t distinctFrames = 0;
        std::vector<VfxBakeSizeRow> sizes;  // per platform against the budget; empty for a sequence and a video
    };

    // The sheet and the files of the plan's output from captured frames (not a video's); pure.
    // False with `error` naming why (the sheet writer's sentence)
    bool vfxBakeFiles(const VfxBakePlan& plan, const VfxCapture& capture, const TitleFlipbookBudget& budget, VfxBakeOutputFiles& out,
                      std::string& error);

    // the project's bake budgets (vfx.qa.bake*), per platform family, in MiB
    TitleFlipbookBudget vfxBakeBudget(Project* project);

    // "Movie needs FFmpeg with an H.264 encoder (<why>): set it in Preferences > ..." (the Recorder's reason)
    std::string vfxFfmpegMissingMessage(const std::string& why);
    // why a video cannot be recorded now, as far as the Recorder's FFmpeg probe knows ("" when it can,
    // or while the probe runs)
    std::string vfxVideoRefusal(bool mov);

    // R44: the effect's Baked data against the document
    enum class VfxBakeStatus : uint8_t {
        None,           // no index
        Current,        // the index's recipe is the document's
        Stale,          // made from an older document
        Unreadable      // the index does not read
    };
    // `indexText`: the `<name>.vfxbake.json` beside the effect, `exists` whether there is one
    VfxBakeStatus vfxBakeStatus(const vfx::VfxDocument& document, bool exists, std::string_view indexText);
    // the status of the effect at `relative` (project-relative) on disk
    VfxBakeStatus vfxBakeStatusOnDisk(Project* project, const vfx::VfxDocument& document, const std::string& relative);

    // One bake, stepped from the editor's frames (see the contract)
    class VfxBakeRun {
    public:
        enum class State : uint8_t { Capturing, Encoding, Ready, Done, Failed };
        // frames captured per step: a step stays within an editor frame's budget on a small cell
        static constexpr int FRAMES_PER_STEP = 8;
        // steps a capture may wait for shaders and textures before it fails
        static constexpr int WAIT_STEPS = 600;

        VfxBakeRun(Project* project, VfxBakePlan plan);
        ~VfxBakeRun();
        VfxBakeRun(const VfxBakeRun&) = delete;
        VfxBakeRun& operator=(const VfxBakeRun&) = delete;

        // one step; true once it has stopped (Ready, Done or Failed)
        bool step();
        // Ready: writes the files as one undo step (Done); false with error() when it cannot (the run
        // stays Ready, so a caller may retry after fixing the cause, e.g. overwrite)
        bool commit(bool overwrite);
        // stops a run that has not finished (Failed, "Cancelled; nothing was written.")
        void cancel();

        State state() const { return current; }
        bool finished() const { return current == State::Ready || current == State::Done || current == State::Failed; }
        // 0 to 1
        double progress() const;
        // "Capturing 24 / 60", "Encoding", ...
        std::string phase() const;
        // the sentence of a failure (ends "Nothing was written.")
        const std::string& error() const { return failure; }
        const VfxBakePlan& plan() const { return planned; }
        const VfxCapture& capture() const { return captured; }
        const VfxBakeOutputFiles& output() const { return made; }
        int framesCaptured() const { return (int)captured.frames.size(); }
        int framesTotal() const { return total; }

    private:
        struct Video;

        Project* project = nullptr;
        VfxBakePlan planned;
        VfxCapture captured;
        VfxBakeOutputFiles made;
        State current = State::Capturing;
        std::string failure;
        bool resolved = false;          // the range and frame count are known
        double rangeStart = 0.0;
        double fps = 30.0;
        int total = 0;
        int waited = 0;
        std::shared_ptr<Video> video;

        bool resolveRange();
        bool captureChunk();
        void finishCapture();
        void fail(const std::string& sentence);
    };

}

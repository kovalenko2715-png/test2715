// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R96, R97, AC29, AC58: every check of a Visual Effect, each with a minimal effect that fails
// (or warns) and one that passes. The checks that need pixels SKIP without a renderer's
// VfxFrameStats and judge made-up ones; the others are analytic. A single-edit fix is a ready
// edit_vfx op.

#include "players/ModuleUsage.h"
#include "util/QaChecks.h"
#include "vfx/VfxChecks.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxQaSettings.h"
#include "vfx/VfxReport.h"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

namespace VfxChecksTest_cpp {

namespace vx = jasperengine::vfx;
namespace qa = jasperengine::editor::qa;
using namespace jasperengine::editor::vfxedit;

namespace {

    vx::Layer checksLayer(const std::string& id, vx::LayerType type, int order, float start, float duration){
        vx::Layer layer;
        layer.id = id;
        layer.name = id;
        layer.type = type;
        layer.order = order;
        layer.start.seconds = start;
        layer.duration = duration;
        return layer;
    }

    void checksSet(vx::Layer& layer, const char* key, const vx::Value& value){
        const vx::FieldSetResult result = vx::setValue(layer, key, value);
        ASSERT_TRUE(result.ok) << key << ": " << result.error;
    }

    vx::VfxDocument checksDoc(float duration, bool loop = false){
        vx::VfxDocument doc;
        doc.duration = duration;
        doc.loop = loop;
        return doc;
    }

    void checksAdd(vx::VfxDocument& doc, const vx::Layer& layer){
        doc.layers.set(layer.id, layer);
    }

    // a Mesh ring over the whole clip
    vx::VfxDocument checksRingDoc(float duration = 1.0f, bool loop = false){
        vx::VfxDocument doc = checksDoc(duration, loop);
        checksAdd(doc, checksLayer("ring", vx::LayerType::Mesh, 0, 0.0f, duration));
        return doc;
    }

    VfxRunInputs checksInputs(const vx::VfxDocument& doc){
        VfxRunInputs in;
        in.path = "Effects/test.vfx";
        in.document = doc;
        vx::compile(in.document, in.compiled, in.issues);
        in.seed = doc.seed;
        return in;
    }

    struct ChecksRun {
        qa::Json rows;
        qa::Json fixes = qa::Json::array();
    };

    ChecksRun checksRun(const VfxRunInputs& in){
        ChecksRun run;
        run.rows = VfxChecks::rows(in, estimateVfx(in), run.fixes);
        return run;
    }

    qa::Json checksRow(const ChecksRun& run, const std::string& id){
        for (const qa::Json& row : run.rows){
            if (row.value("id", "") == id) return row;
        }
        ADD_FAILURE() << "no row " << id;
        return qa::Json::object();
    }

    std::string checksStatus(const VfxRunInputs& in, const std::string& id){
        return checksRow(checksRun(in), id).value("status", "");
    }

    // the fix of a check, null when it has none
    qa::Json checksFix(const ChecksRun& run, const std::string& id){
        for (const qa::Json& fix : run.fixes){
            if (fix.value("check", "") == id) return fix;
        }
        return qa::Json();
    }

    // a frame of `coverage` % of a 100 x 100 view (`clipped` % of it at white)
    VfxFrameStats checksFrame(double t, double coverage, double clipped = 0.0){
        VfxFrameStats f;
        f.time = t;
        f.width = 100;
        f.height = 100;
        f.composite.live = coverage > 0.0;
        f.composite.coveragePixels = (uint64_t)(coverage * 100.0);
        f.composite.clippedPixels = (uint64_t)((double)f.composite.coveragePixels * clipped / 100.0);
        f.composite.maxLuma = coverage > 0.0 ? 0.8f : 0.0f;
        return f;
    }

    // one emitter: a rate, lifetimes of `lifetime`, Max Particles `maxParticles`
    vx::Json checksEmitter(float rate, float lifetime, int maxParticles, bool analytic){
        vx::Json doc = {{"version", 1}, {"duration", 2}, {"looping", false}, {"maxParticles", maxParticles},
                        {"modules", vx::Json::array({{{"type", "main"}, {"startLifetime", lifetime}, {"startSpeed", 1}, {"startSize", 0.1}},
                                                     {{"type", "emission"}, {"rateOverTime", rate}}})}};
        if (analytic) doc["simulationMode"] = "analytic";
        return doc;
    }

    vx::VfxDocument checksParticlesDoc(const vx::Json& emitter){
        vx::VfxDocument doc = checksDoc(2.0f);
        vx::Layer layer = checksLayer("s1", vx::LayerType::Particles, 0, 0.0f, 1.0f);
        layer.hasDuration = false;
        layer.inlineEmitter = emitter;
        checksAdd(doc, layer);
        return doc;
    }

}

TEST(VfxChecks, EveryCheckHasOneRowInOrder){
    const ChecksRun run = checksRun(checksInputs(checksRingDoc()));
    const std::vector<std::string>& ids = VfxChecks::checkIds();
    ASSERT_EQ(ids.size(), 23u);
    ASSERT_EQ(run.rows.size(), ids.size());
    for (size_t i = 0; i < ids.size(); i++){
        const qa::Json& row = run.rows[i];
        EXPECT_EQ(row.value("id", ""), ids[i]);
        // S35's row shape
        for (const char* member : {"kind", "status", "round", "measured", "threshold", "threshold_source", "limited_by", "at", "fix_hint", "method"})
            EXPECT_TRUE(row.contains(member)) << ids[i] << " has no " << member;
        const std::string status = row.value("status", "");
        EXPECT_TRUE(status == "PASS" || status == "FAIL" || status == "WARN" || status == "SKIP") << ids[i] << ": " << status;
    }
}

TEST(VfxChecks, PixelChecksSkipWithoutStats){
    const VfxRunInputs in = checksInputs(checksRingDoc(1.0f, true));
    const ChecksRun run = checksRun(in);
    for (const char* id : {"invisible", "empty_window", "blown_out", "loop_seam"})
        EXPECT_EQ(checksRow(run, id).value("status", ""), "SKIP") << id;
    // one_shot_end judges the timing without pixels: a ring inside a one-shot clip passes
    EXPECT_EQ(checksStatus(checksInputs(checksRingDoc()), "one_shot_end"), "PASS");
}

TEST(VfxChecks, Invisible){
    // AC29: an empty effect fails, from the document alone
    EXPECT_EQ(checksStatus(checksInputs(checksDoc(1.0f)), "invisible"), "FAIL");

    // all-zero coverage fails; a frame that shows passes
    VfxRunInputs blank = checksInputs(checksRingDoc());
    blank.times = {0.25, 0.75};
    blank.stats = {checksFrame(0.25, 0.0), checksFrame(0.75, 0.0)};
    const qa::Json row = checksRow(checksRun(blank), "invisible");
    EXPECT_EQ(row.value("status", ""), "FAIL");
    EXPECT_TRUE(row["fix_hint"].is_string());

    VfxRunInputs shown = blank;
    shown.stats = {checksFrame(0.25, 0.0), checksFrame(0.75, 12.0)};
    EXPECT_EQ(checksStatus(shown, "invisible"), "PASS");

    // a layer the evaluator calls live that drew no pixel warns
    VfxRunInputs silent = shown;
    VfxLayerStats ring;
    ring.layer = "ring";
    ring.live = true;
    silent.stats[0].layers.push_back(ring);
    silent.stats[1].layers.push_back(ring);
    EXPECT_EQ(checksStatus(silent, "invisible"), "WARN");
}

TEST(VfxChecks, EmptyWindow){
    VfxRunInputs gap = checksInputs(checksRingDoc());
    gap.times = {0.1, 0.5, 0.9};
    gap.stats = {checksFrame(0.1, 10.0), checksFrame(0.5, 0.0), checksFrame(0.9, 10.0)};
    const qa::Json row = checksRow(checksRun(gap), "empty_window");
    EXPECT_EQ(row.value("status", ""), "WARN");
    EXPECT_EQ(row["at"].size(), 1u);

    VfxRunInputs full = gap;
    full.stats[1] = checksFrame(0.5, 4.0);
    EXPECT_EQ(checksStatus(full, "empty_window"), "PASS");
}

TEST(VfxChecks, LayerOutOfRange){
    vx::VfxDocument doc = checksDoc(1.0f);
    checksAdd(doc, checksLayer("late", vx::LayerType::Mesh, 0, 3.0f, 0.4f));
    const ChecksRun run = checksRun(checksInputs(doc));
    EXPECT_EQ(checksRow(run, "layer_out_of_range").value("status", ""), "FAIL");
    const qa::Json fix = checksFix(run, "layer_out_of_range");
    ASSERT_TRUE(fix.is_object());
    EXPECT_EQ(fix["op"]["op"], "retime");
    EXPECT_EQ(fix["op"]["layer"], "late");
    EXPECT_NEAR(fix["op"].value("start", -1.0), 0.6, 1e-6);

    EXPECT_EQ(checksStatus(checksInputs(checksRingDoc()), "layer_out_of_range"), "PASS");
}

TEST(VfxChecks, OneShotEnd){
    // AC29: a layer that outlives the duration fails; the fix lengthens the clip
    vx::VfxDocument doc = checksDoc(1.0f);
    checksAdd(doc, checksLayer("long", vx::LayerType::Mesh, 0, 0.5f, 1.0f));
    const ChecksRun run = checksRun(checksInputs(doc));
    EXPECT_EQ(checksRow(run, "one_shot_end").value("status", ""), "FAIL");
    const qa::Json fix = checksFix(run, "one_shot_end");
    ASSERT_TRUE(fix.is_object());
    EXPECT_EQ(fix["op"]["op"], "set");
    EXPECT_NEAR(fix["op"]["values"].value("duration", 0.0), 1.5, 1e-6);

    // a looping emitter in a one-shot: the fix gives the layer a duration
    const ChecksRun stream = checksRun(checksInputs(checksParticlesDoc([]{
        vx::Json emitter = checksEmitter(20.0f, 0.5f, 1000, true);
        emitter["looping"] = true;
        return emitter;
    }())));
    EXPECT_EQ(checksRow(stream, "one_shot_end").value("status", ""), "FAIL");
    const qa::Json retime = checksFix(stream, "one_shot_end");
    ASSERT_TRUE(retime.is_object());
    EXPECT_EQ(retime["op"]["op"], "retime");
    EXPECT_EQ(retime["op"]["layer"], "s1");
    EXPECT_NEAR(retime["op"].value("duration", 0.0), 1.5, 1e-6);

    // R96 judges layers, not their particles' tails: an emitter that stops emitting by the
    // duration passes though its last particles live on (a one-shot plays the tail out)
    vx::Json stops = checksEmitter(20.0f, 1.0f, 1000, true);
    stops["duration"] = 1.5;
    const VfxRunInputs tail = checksInputs(checksParticlesDoc(stops));
    const ChecksRun tailRun = checksRun(tail);
    EXPECT_EQ(checksRow(tailRun, "one_shot_end").value("status", ""), "PASS") << checksRow(tailRun, "one_shot_end").dump();
    EXPECT_FALSE(checksFix(tailRun, "one_shot_end").is_object());
    // ... and a last frame that shows only that tail is no cut either, when the layers are measured
    VfxRunInputs tailEnd = tail;
    tailEnd.times = {1.0, 2.0};
    tailEnd.stats = {checksFrame(1.0, 20.0), checksFrame(2.0, 5.0)};
    VfxLayerStats sparks;
    sparks.layer = "s1";
    sparks.coveragePixels = 500;
    tailEnd.stats[1].layers.push_back(sparks);
    EXPECT_EQ(checksStatus(tailEnd, "one_shot_end"), "PASS");

    // the pixel half: the last sample, at the duration, still covers the view
    VfxRunInputs end = checksInputs(checksRingDoc());
    end.times = {0.5, 1.0};
    end.stats = {checksFrame(0.5, 20.0), checksFrame(1.0, 5.0)};
    EXPECT_EQ(checksStatus(end, "one_shot_end"), "FAIL");
    end.stats[1] = checksFrame(1.0, 0.0);
    EXPECT_EQ(checksStatus(end, "one_shot_end"), "PASS");

    // a loop skips it
    EXPECT_EQ(checksStatus(checksInputs(checksRingDoc(1.0f, true)), "one_shot_end"), "SKIP");
}

TEST(VfxChecks, LoopSeam){
    VfxRunInputs seam = checksInputs(checksRingDoc(1.0f, true));
    seam.times = {0.0, 0.5, 0.98};
    seam.stats = {checksFrame(0.0, 30.0), checksFrame(0.5, 30.0), checksFrame(0.98, 2.0)};
    EXPECT_EQ(checksStatus(seam, "loop_seam"), "WARN");
    seam.stats[2] = checksFrame(0.98, 29.0);
    EXPECT_EQ(checksStatus(seam, "loop_seam"), "PASS");

    VfxRunInputs oneShot = checksInputs(checksRingDoc());
    oneShot.times = seam.times;
    oneShot.stats = seam.stats;
    EXPECT_EQ(checksStatus(oneShot, "loop_seam"), "SKIP");
}

TEST(VfxChecks, DegeneratePath){
    vx::VfxDocument doc = checksRingDoc();
    vx::Path point;
    std::vector<jasperengine::spline::SplineKnot> knots(1);
    point.spline.setKnots(knots);
    doc.paths.set("p", point);
    vx::Layer& ring = *doc.layers.find("ring");
    ring.hasPlacement = true;
    ring.placement.path = "p";
    ring.placement.pinned = true;
    const ChecksRun run = checksRun(checksInputs(doc));
    EXPECT_EQ(checksRow(run, "degenerate_path").value("status", ""), "FAIL");
    const qa::Json fix = checksFix(run, "degenerate_path");
    ASSERT_TRUE(fix.is_object());
    EXPECT_EQ(fix["op"]["op"], "set_path");
    EXPECT_EQ(fix["op"]["id"], "p");
    EXPECT_EQ(fix["op"]["template"], "line");

    vx::VfxDocument fine = doc;
    vx::Path line;
    line.templateKey = "line";
    fine.paths.set("p", line);
    EXPECT_EQ(checksStatus(checksInputs(fine), "degenerate_path"), "PASS");
}

TEST(VfxChecks, MissingMarker){
    vx::VfxDocument doc = checksRingDoc();
    doc.layers.find("ring")->start.marker = "impact";
    const ChecksRun run = checksRun(checksInputs(doc));
    EXPECT_EQ(checksRow(run, "missing_marker").value("status", ""), "FAIL");
    const qa::Json fix = checksFix(run, "missing_marker");
    ASSERT_TRUE(fix.is_object());
    EXPECT_EQ(fix["op"]["op"], "set_marker");
    EXPECT_EQ(fix["op"]["id"], "impact");

    vx::Marker impact;
    impact.time = 0.1f;
    doc.markers.set("impact", impact);
    EXPECT_EQ(checksStatus(checksInputs(doc), "missing_marker"), "PASS");
}

TEST(VfxChecks, MissingAsset){
    VfxRunInputs in = checksInputs(checksRingDoc());
    EXPECT_EQ(checksStatus(in, "missing_asset"), "PASS");
    in.missingAssets.push_back({"ring", "patternTexture", "Textures/gone.png", ""});
    const qa::Json row = checksRow(checksRun(in), "missing_asset");
    EXPECT_EQ(row.value("status", ""), "FAIL");
    EXPECT_NE(row.value("limited_by", "").find("Textures/gone.png"), std::string::npos);

    // an emitter that does not read
    vx::VfxDocument doc = checksParticlesDoc(vx::Json());
    doc.layers.find("s1")->effect = "Effects/gone.particles";
    VfxRunInputs particles = checksInputs(doc);
    particles.resolve = [](const std::string&) -> const jasperengine::particles::ParticleEffectDocument* { return nullptr; };
    EXPECT_EQ(checksStatus(particles, "missing_asset"), "FAIL");
}

TEST(VfxChecks, SimulatedLayerAndCapacity){
    EXPECT_EQ(checksStatus(checksInputs(checksParticlesDoc(checksEmitter(20.0f, 1.0f, 1000, false))), "simulated_layer"), "WARN");
    EXPECT_EQ(checksStatus(checksInputs(checksParticlesDoc(checksEmitter(20.0f, 1.0f, 1000, true))), "simulated_layer"), "PASS");

    // 1,000 a second living 1 s need about 1,000 at once
    EXPECT_EQ(checksStatus(checksInputs(checksParticlesDoc(checksEmitter(1000.0f, 1.0f, 100, true))), "capacity_hit"), "FAIL");
    EXPECT_EQ(checksStatus(checksInputs(checksParticlesDoc(checksEmitter(1000.0f, 1.0f, 5000, true))), "capacity_hit"), "PASS");
}

TEST(VfxChecks, BlownOut){
    VfxRunInputs in = checksInputs(checksRingDoc());
    in.times = {0.5};
    in.stats = {checksFrame(0.5, 20.0, 60.0)};
    EXPECT_EQ(checksStatus(in, "blown_out"), "WARN");
    in.stats = {checksFrame(0.5, 20.0, 5.0)};
    EXPECT_EQ(checksStatus(in, "blown_out"), "PASS");
}

TEST(VfxChecks, OverdrawAndDrawCallBudgets){
    // twenty planes over one another, live together: twenty layers and twenty draws at once
    vx::VfxDocument stack = checksDoc(1.0f);
    for (int i = 0; i < 20; i++){
        vx::Layer plane = checksLayer("plane" + std::to_string(i), vx::LayerType::Mesh, i, 0.0f, 1.0f);
        checksSet(plane, "shape", vx::tokenValue("plane"));
        checksAdd(stack, plane);
    }
    const ChecksRun run = checksRun(checksInputs(stack));
    EXPECT_EQ(checksRow(run, "overdraw_budget").value("status", ""), "FAIL") << checksRow(run, "overdraw_budget").dump();
    EXPECT_EQ(checksRow(run, "draw_call_budget").value("status", ""), "WARN") << checksRow(run, "draw_call_budget").dump();

    const VfxRunInputs one = checksInputs(checksRingDoc());
    EXPECT_EQ(checksStatus(one, "overdraw_budget"), "PASS");
    EXPECT_EQ(checksStatus(one, "draw_call_budget"), "PASS");
}

TEST(VfxChecks, PlatformBudgetIsAnEstimate){
    VfxRunInputs in = checksInputs(checksRingDoc());
    const qa::Json pass = checksRow(checksRun(in), "platform_budget");
    EXPECT_EQ(pass.value("status", ""), "PASS");
    EXPECT_EQ(pass["measured"]["estimate"], true);
    EXPECT_NE(pass.value("method", "").find("not measured on a device"), std::string::npos);

    in.qa.cpuMsMobile = 0.001f;
    const qa::Json over = checksRow(checksRun(in), "platform_budget");
    EXPECT_NE(over.value("status", ""), "PASS");
    EXPECT_NE(over.value("limited_by", "").find("estimate, not measured on a device"), std::string::npos);
}

TEST(VfxChecks, OverlayBudgetFromWindows){
    auto overlays = [](int lines, int impacts){
        vx::VfxDocument doc = checksDoc(2.0f);
        int order = 0;
        for (int i = 0; i < lines; i++){
            vx::Layer layer = checksLayer("lines" + std::to_string(i), vx::LayerType::Overlay, order++, 0.1f * (float)i, 1.0f);
            checksAdd(doc, layer);
        }
        for (int i = 0; i < impacts; i++){
            vx::Layer layer = checksLayer("impact" + std::to_string(i), vx::LayerType::Overlay, order++, 1.0f + 0.1f * (float)i, 0.5f);
            checksSet(layer, "kind", vx::tokenValue("impactFrame"));
            checksAdd(doc, layer);
        }
        return doc;
    };
    // five line overlays live at 0.4 s: only four draw
    EXPECT_EQ(checksStatus(checksInputs(overlays(5, 0)), "overlay_budget"), "WARN");
    EXPECT_EQ(checksStatus(checksInputs(overlays(4, 0)), "overlay_budget"), "PASS");
    // two Impact Frames live at 1.1 s
    EXPECT_EQ(checksStatus(checksInputs(overlays(0, 2)), "overlay_budget"), "WARN");
    EXPECT_EQ(checksStatus(checksInputs(overlays(0, 1)), "overlay_budget"), "PASS");
}

TEST(VfxChecks, FlashRateCountsFlashesAndImpactFrames){
    auto flashes = [](int screens, int impacts){
        vx::VfxDocument doc = checksDoc(3.0f);
        // one every 0.2 s from 0.2 s
        int order = 0;
        for (int i = 0; i < screens; i++, order++)
            checksAdd(doc, checksLayer("flash" + std::to_string(i), vx::LayerType::Screen, order, 0.2f * (float)(order + 1), 0.1f));
        for (int i = 0; i < impacts; i++, order++){
            vx::Layer layer = checksLayer("impact" + std::to_string(i), vx::LayerType::Overlay, order, 0.2f * (float)(order + 1), 0.1f);
            checksSet(layer, "kind", vx::tokenValue("impactFrame"));
            checksAdd(doc, layer);
        }
        return doc;
    };
    EXPECT_EQ(checksStatus(checksInputs(flashes(4, 0)), "flash_rate"), "WARN");
    EXPECT_EQ(checksStatus(checksInputs(flashes(3, 0)), "flash_rate"), "PASS");
    // Impact Frames count as flashes
    EXPECT_EQ(checksStatus(checksInputs(flashes(2, 2)), "flash_rate"), "WARN");
    // a short loop repeats its one flash: four in a second at 0.25 s, three at 0.4 s
    vx::VfxDocument loop = checksDoc(0.25f, true);
    checksAdd(loop, checksLayer("flash", vx::LayerType::Screen, 0, 0.0f, 0.05f));
    EXPECT_EQ(checksStatus(checksInputs(loop), "flash_rate"), "WARN");
    loop.duration = 0.4f;
    EXPECT_EQ(checksStatus(checksInputs(loop), "flash_rate"), "PASS");
}

TEST(VfxChecks, ShakeAmplitude){
    vx::VfxDocument doc = checksDoc(1.0f);
    vx::Layer hit = checksLayer("hit", vx::LayerType::Screen, 0, 0.0f, 0.25f);
    checksAdd(doc, hit);
    EXPECT_EQ(checksStatus(checksInputs(doc), "shake_amplitude"), "PASS");
    checksSet(*doc.layers.find("hit"), "shakeAmplitude", vx::numberValue(2.0f));
    const ChecksRun run = checksRun(checksInputs(doc));
    EXPECT_EQ(checksRow(run, "shake_amplitude").value("status", ""), "WARN");
    const qa::Json fix = checksFix(run, "shake_amplitude");
    ASSERT_TRUE(fix.is_object());
    EXPECT_EQ(fix["op"]["op"], "set");
    EXPECT_EQ(fix["op"]["layer"], "hit");
    EXPECT_NEAR(fix["op"]["values"].value("shakeAmplitude", 0.0), 0.5, 1e-6);
}

TEST(VfxChecks, VideoNotExactOnTheWeb){
    // AC58
    vx::VfxDocument doc = checksDoc(1.0f);
    vx::Layer card = checksLayer("card", vx::LayerType::Media, 0, 0.0f, 1.0f);
    checksSet(card, "source", vx::tokenValue("Media/clip.webm"));
    checksAdd(doc, card);
    VfxRunInputs in = checksInputs(doc);
    in.platform = "web";
    EXPECT_EQ(checksStatus(in, "video_not_exact"), "WARN");
    in.platform = "mobile";
    EXPECT_EQ(checksStatus(in, "video_not_exact"), "PASS");
    checksSet(*doc.layers.find("card"), "source", vx::tokenValue("Media/still.png"));
    VfxRunInputs image = checksInputs(doc);
    image.platform = "web";
    EXPECT_EQ(checksStatus(image, "video_not_exact"), "PASS");
}

TEST(VfxChecks, ModuleOff){
    vx::VfxDocument doc = checksDoc(1.2f);
    vx::Layer word = checksLayer("word", vx::LayerType::Lettering, 0, 0.0f, 1.2f);
    checksSet(word, "title", vx::tokenValue("Titles/zan.titleart"));
    checksAdd(doc, word);
    VfxRunInputs in = checksInputs(doc);
    // no setting leaves a needed module out of an export: unknown modules pass, saying so
    const qa::Json unknown = checksRow(checksRun(in), "module_off");
    EXPECT_EQ(unknown.value("status", ""), "PASS");
    EXPECT_EQ(unknown["measured"]["needs"][0], "titleart");
    EXPECT_NE(unknown.value("limited_by", "").find("titleart"), std::string::npos) << unknown.dump();
    in.modulesKnown = true;
    in.modulesAvailable = {"video"};
    EXPECT_EQ(checksStatus(in, "module_off"), "FAIL");
    in.modulesAvailable = {"video", "titleart"};
    EXPECT_EQ(checksStatus(in, "module_off"), "PASS");
    EXPECT_EQ(checksStatus(checksInputs(checksRingDoc()), "module_off"), "PASS");
}

// R38, AC52: the export's module detection keeps what an effect's Lettering, video Media and marker
// sounds need, so module_off passes on the modules it picks (video, which the HTML UI decodes,
// stays only with htmlui)
TEST(VfxChecks, ModuleOffPassesOnTheDetectedModules){
    vx::VfxDocument doc = checksDoc(1.2f);
    vx::Layer word = checksLayer("word", vx::LayerType::Lettering, 0, 0.0f, 1.2f);
    checksSet(word, "title", vx::tokenValue("Titles/zan.titleart"));
    checksAdd(doc, word);
    vx::Layer card = checksLayer("card", vx::LayerType::Media, 1, 0.0f, 1.2f);
    checksSet(card, "source", vx::tokenValue("Media/clip.webm"));
    checksAdd(doc, card);
    vx::Marker hit;
    hit.time = 0.2f;
    hit.sound = "Sounds/hit.soundevent";
    doc.markers.set("hit", hit);

    VfxRunInputs in = checksInputs(doc);
    jasperengine::editor::ModuleScan scan;
    scan.visualEffects.push_back(in.path);
    scan.visualEffectNeeds = jasperengine::editor::ModuleUsageDetector::visualEffectNeeds(doc, in.path);
    const jasperengine::editor::ModuleUsage usage = jasperengine::editor::ModuleUsageDetector::analyze(scan);
    for (const char* module : {"vfx", "titleart", "htmlui", "video", "soundlayer"}) EXPECT_TRUE(usage.needs(module)) << module;
    in.modulesKnown = true;
    in.modulesAvailable = usage.list();
    const qa::Json row = checksRow(checksRun(in), "module_off");
    EXPECT_EQ(row.value("status", ""), "PASS") << row.dump();
    EXPECT_TRUE(row["measured"]["off"].empty()) << row.dump();
}

TEST(VfxChecks, SceneReaderOff){
    vx::VfxDocument doc = checksRingDoc();
    checksSet(*doc.layers.find("ring"), "softIntersection", vx::numberValue(0.5f));
    VfxRunInputs in = checksInputs(doc);
    EXPECT_EQ(checksStatus(in, "scene_reader_off"), "PASS");
    in.sceneDepth = false;
    const ChecksRun run = checksRun(in);
    EXPECT_EQ(checksRow(run, "scene_reader_off").value("status", ""), "WARN");
    const qa::Json fix = checksFix(run, "scene_reader_off");
    ASSERT_TRUE(fix.is_object());
    EXPECT_EQ(fix["op"]["values"].value("softIntersection", -1.0), 0.0);
}

TEST(VfxChecks, StaleBakeAndBakeSize){
    VfxRunInputs in = checksInputs(checksRingDoc());
    EXPECT_EQ(checksStatus(in, "stale_bake"), "PASS");
    EXPECT_EQ(checksStatus(in, "bake_size"), "PASS");
    in.bake.exists = true;
    in.bake.path = "Effects/test.vfxbake.json";
    in.bake.width = 256;
    in.bake.height = 256;
    in.bake.frames = 16;
    EXPECT_EQ(checksStatus(in, "stale_bake"), "PASS");
    EXPECT_EQ(checksStatus(in, "bake_size"), "PASS");
    in.bake.olderThanDocument = true;
    EXPECT_EQ(checksStatus(in, "stale_bake"), "WARN");
    in.bake.olderThanDocument = false;
    in.bake.recipe = "a";
    in.bake.currentRecipe = "b";
    EXPECT_EQ(checksStatus(in, "stale_bake"), "WARN");
    // past every target's 4,096 px
    in.bake.width = 8192;
    EXPECT_EQ(checksStatus(in, "bake_size"), "FAIL");
}

TEST(VfxChecks, Determinism){
    VfxRunInputs in = checksInputs(checksRingDoc());
    EXPECT_EQ(checksStatus(in, "determinism"), "SKIP");
    in.firstRunHash = "00000000000000aa";
    in.secondRunHash = "00000000000000aa";
    EXPECT_EQ(checksStatus(in, "determinism"), "PASS");
    in.secondRunHash = "00000000000000ab";
    EXPECT_EQ(checksStatus(in, "determinism"), "FAIL");
}

TEST(VfxChecks, FixesAreReadyEditOps){
    // an effect that trips every check with a single-edit fix
    vx::VfxDocument doc = checksDoc(1.0f);
    vx::Layer late = checksLayer("late", vx::LayerType::Mesh, 0, 3.0f, 0.4f);
    checksSet(late, "softIntersection", vx::numberValue(0.5f));
    checksAdd(doc, late);
    vx::Layer tagged = checksLayer("tagged", vx::LayerType::Mesh, 3, 0.0f, 0.5f);
    tagged.start.marker = "impact";
    checksAdd(doc, tagged);
    vx::Layer hit = checksLayer("hit", vx::LayerType::Screen, 1, 0.0f, 0.25f);
    checksSet(hit, "shakeAmplitude", vx::numberValue(2.0f));
    checksAdd(doc, hit);
    vx::Path point;
    std::vector<jasperengine::spline::SplineKnot> knots(1);
    point.spline.setKnots(knots);
    doc.paths.set("p", point);
    vx::Layer pinned = checksLayer("pinned", vx::LayerType::Mesh, 2, 0.5f, 1.0f);
    pinned.hasPlacement = true;
    pinned.placement.path = "p";
    pinned.placement.pinned = true;
    checksAdd(doc, pinned);
    VfxRunInputs in = checksInputs(doc);
    in.sceneDepth = false;
    const ChecksRun run = checksRun(in);

    const std::set<std::string> ops = {"set", "retime", "set_path", "set_marker"};
    std::set<std::string> checks;
    for (const qa::Json& fix : run.fixes){
        ASSERT_TRUE(fix.is_object()) << fix.dump();
        EXPECT_EQ(fix.value("path", ""), "Effects/test.vfx");
        const qa::Json& op = fix["op"];
        ASSERT_TRUE(op.is_object()) << fix.dump();
        const std::string name = op.value("op", "");
        EXPECT_TRUE(ops.count(name)) << fix.dump();
        if (name == "retime"){
            EXPECT_TRUE(op["layer"].is_string() && (op.contains("start") || op.contains("duration"))) << fix.dump();
        }
        if (name == "set"){
            EXPECT_TRUE(op["values"].is_object() && !op["values"].empty()) << fix.dump();
        }
        if (name == "set_path" || name == "set_marker"){
            EXPECT_TRUE(op["id"].is_string()) << fix.dump();
        }
        checks.insert(fix.value("check", ""));
        // the row it fixes failed or warned, and says how
        const qa::Json row = checksRow(run, fix.value("check", ""));
        EXPECT_NE(row.value("status", ""), "PASS") << fix.dump();
        EXPECT_TRUE(row["fix_hint"].is_string()) << fix.dump();
    }
    for (const char* id : {"layer_out_of_range", "one_shot_end", "degenerate_path", "missing_marker", "shake_amplitude", "scene_reader_off"})
        EXPECT_TRUE(checks.count(id)) << id;
}

TEST(VfxChecks, ThresholdsListWhatAProjectChanged){
    VfxQaSettings settings;
    EXPECT_TRUE(VfxChecks::thresholds(settings)["changed"].empty());
    EXPECT_EQ(VfxChecks::thresholds(settings)["values"].size(), vfxQaFields().size());
    settings.flashRate = 5.0f;
    const qa::Json changed = VfxChecks::thresholds(settings)["changed"];
    ASSERT_EQ(changed.size(), 1u);
    EXPECT_EQ(changed[0]["key"], "vfx.qa.flash_rate");
    EXPECT_EQ(VfxQaSettings().fixRounds, 2);
}

}  // namespace VfxChecksTest_cpp

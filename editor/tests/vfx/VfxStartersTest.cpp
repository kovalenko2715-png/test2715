// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R80, R82 (the loading half of AC33 and AC34 for Starters and Kits): every built-in Starter
// under editor/resources/vfx/starters/<family>/<slug>.vfx and every Kit under kits/<slug>.vfx is a
// whole, valid document. It reads through VfxCodec::read with no issue (no unknown key, the
// library's included: a Kit's slots are its first marker, path and role, no value of the wrong
// kind, none out of range), validate() finds nothing (markers, paths and roles it names exist, no
// ribbon over the vertex cap), its library member names it by its place on disk and carries both
// names and its provenance, no two share a guid, and every Particles layer carries its emitter
// inline (a Starter is one file, D17) and that emitter reads and compiles. The tests walk the
// folders, so an item added later is covered without editing them.

#include "particles/ParticleCompiler.h"
#include "particles/ParticleEffect.h"
#include "particles/ParticleEffectCodec.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxDocumentOps.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace VfxStartersTest_cpp {

namespace fs = std::filesystem;
namespace vx = jasperengine::vfx;
namespace px = jasperengine::particles;

namespace {

    fs::path vfxStartersDir(const char* folder = "starters"){
        return fs::path(JASPER_TEST_REPO_DIR) / "editor" / "resources" / "vfx" / folder;
    }

    // every .vfx below the folder, in path order
    std::vector<fs::path> vfxStarterFiles(const char* folder = "starters"){
        std::vector<fs::path> files;
        std::error_code error;
        for (fs::recursive_directory_iterator it(vfxStartersDir(folder), error), end; !error && it != end; it.increment(error)){
            if (it->is_regular_file() && it->path().extension() == vx::kVfxExtension)
                files.push_back(it->path());
        }
        std::sort(files.begin(), files.end());
        return files;
    }

    std::string vfxStarterText(const fs::path& path){
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    std::string vfxStarterDescribe(const std::vector<vx::Issue>& issues){
        std::string text;
        for (const vx::Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    std::string vfxStarterDescribe(const std::vector<px::Diagnostic>& diagnostics){
        std::string text;
        for (const px::Diagnostic& d : diagnostics)
            text += std::string(d.severity == px::Diagnostic::Severity::Error ? "error " : "warning ") + d.code + " at " + d.path + ": " +
                    d.message + "\n";
        return text;
    }

    void vfxStarterExpectEmitter(const vx::Layer& layer){
        SCOPED_TRACE(layer.id);
        EXPECT_TRUE(layer.effect.empty()) << "a Starter is one file: its emitters are inline";
        ASSERT_TRUE(layer.inlineEmitter.is_object()) << "a Particles layer of a Starter carries its emitter inline";

        px::ParticleEffectDocument document;
        std::vector<px::Diagnostic> read;
        EXPECT_TRUE(px::ParticleEffectCodec::fromJson(layer.inlineEmitter, document, read)) << vfxStarterDescribe(read);
        for (const px::Diagnostic& d : read){
            EXPECT_FALSE(d.unknownKey) << d.path;
            EXPECT_TRUE(d.severity != px::Diagnostic::Severity::Error) << d.path << ": " << d.message;
        }

        const std::shared_ptr<px::CompiledEffect> effect = px::ParticleCompiler::compile(document);
        ASSERT_TRUE(effect);
        EXPECT_TRUE(effect->valid) << vfxStarterDescribe(effect->diagnostics);
        for (const px::Diagnostic& d : effect->diagnostics)
            EXPECT_TRUE(d.severity != px::Diagnostic::Severity::Error) << d.path << ": " << d.message;
    }

    // a library document read clean and valid, named `id`, with a new guid; its Particles layers
    // counted into `particles`
    void vfxStarterExpectDocument(const fs::path& file, const std::string& id, vx::VfxDocument& doc,
                                  std::map<std::string, std::string>& guids, size_t& particles){
        std::vector<vx::Issue> issues;
        ASSERT_TRUE(vx::VfxCodec::read(vfxStarterText(file), doc, issues)) << vfxStarterDescribe(issues);
        EXPECT_TRUE(issues.empty()) << vfxStarterDescribe(issues);
        EXPECT_FALSE(doc.newerVersion);

        std::vector<vx::Issue> problems;
        EXPECT_TRUE(vx::validate(doc, problems)) << vfxStarterDescribe(problems);
        EXPECT_TRUE(problems.empty()) << vfxStarterDescribe(problems);

        // the library member names it by its place, in both languages, with its source
        ASSERT_TRUE(doc.hasLibrary);
        EXPECT_EQ(doc.library.id, id);
        EXPECT_FALSE(doc.library.nameEn.empty());
        EXPECT_FALSE(doc.library.nameJa.empty());
        EXPECT_FALSE(doc.library.tags.empty());
        EXPECT_TRUE(doc.library.unknown.empty()) << doc.library.unknown.dump();
        ASSERT_TRUE(doc.library.provenance.is_object()) << "every library entry carries provenance (AC34)";
        EXPECT_FALSE(doc.library.provenance.value("source", std::string()).empty());
        EXPECT_TRUE(doc.fromStarter.empty()) << "a library item is not copied from a Starter";

        ASSERT_FALSE(doc.guid.empty());
        const auto seen = guids.find(doc.guid);
        EXPECT_TRUE(seen == guids.end()) << "the guid of " << (seen != guids.end() ? seen->second : std::string());
        guids[doc.guid] = id;

        EXPECT_FALSE(doc.layers.empty());
        for (const auto& entry : doc.layers){
            if (entry.value.known() && entry.value.type == vx::LayerType::Particles){
                particles++;
                vfxStarterExpectEmitter(entry.value);
            }
        }
    }

}

TEST(VfxStarters, EveryStarterIsAValidDocument){
    const std::vector<fs::path> files = vfxStarterFiles();
    ASSERT_FALSE(files.empty()) << "no Starter under " << vfxStartersDir().string();

    std::map<std::string, std::string> guids;
    std::set<std::string> families;
    size_t particles = 0;
    for (const fs::path& file : files){
        const std::string family = file.parent_path().filename().string();
        const std::string slug = file.stem().string();
        SCOPED_TRACE(family + "/" + slug);

        // directly in a family folder: starters/<family>/<slug>.vfx (the editor embeds starters/*/*.vfx)
        EXPECT_EQ(file.parent_path().parent_path().lexically_normal().string(), vfxStartersDir().lexically_normal().string());
        families.insert(family);

        vx::VfxDocument doc;
        vfxStarterExpectDocument(file, family + "/" + slug, doc, guids, particles);
    }
    // R80: the 26 reference effects in eight families
    EXPECT_EQ(files.size(), 26u);
    EXPECT_EQ(families, (std::set<std::string>{"aura", "blast", "manga", "projectile", "shield", "slash", "status", "strike"}));
    EXPECT_GT(particles, 0u);
}

TEST(VfxStarters, EveryKitIsAValidDocument){
    const std::vector<fs::path> files = vfxStarterFiles("kits");
    std::map<std::string, std::string> guids;
    std::set<std::string> slugs;
    size_t particles = 0;
    for (const fs::path& file : files){
        const std::string slug = file.stem().string();
        SCOPED_TRACE("kit/" + slug);
        // directly in kits/ (the editor embeds kits/*.vfx)
        EXPECT_EQ(file.parent_path().lexically_normal().string(), vfxStartersDir("kits").lexically_normal().string());
        slugs.insert(slug);

        vx::VfxDocument doc;
        vfxStarterExpectDocument(file, "kit/" + slug, doc, guids, particles);
        // its slots are its first marker, path and role: a kit that hits names the impact first
        if (!doc.markers.empty()){
            EXPECT_EQ(doc.markers.begin()->id, "impact");
        }
        if (!doc.gradients.empty()){
            EXPECT_EQ(doc.gradients.begin()->id, "main");
        }
    }
    // R82
    EXPECT_EQ(slugs, (std::set<std::string>{"impact", "slash", "projectile", "aura", "manga_punch"}));
    EXPECT_GT(particles, 0u);
}

}

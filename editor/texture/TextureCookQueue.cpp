// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TextureCookQueue.h"
#include "export/ExportFiles.h"

#include "Out.h"
#include "Project.h"
#include "Scene.h"
#include "component/ReflectionProbeComponent.h"
#include "component/SkyboxComponent.h"
#include "component/TerrainComponent.h"
#include "command/type/SetAssetMetaCmd.h"
#include "pixelart/cleanup/CleanupImportCook.h"
#include "texsynth/SynthesisRecipe.h"
#include "pool/TextureDataPool.h"
#include "pool/TexturePool.h"
#include "texture/CookedTextures.h"
#include "util/AssetDatabase.h"

#include "stb_image.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <unordered_set>
#include <chrono>
#include <condition_variable>
#include <thread>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // a cook that failed on a file still being written (an scp, a copy) tries again once after this
    constexpr std::chrono::milliseconds kRereadDelay{500};
    constexpr const char* kChangedWhileRead = "changed while it was read (still being written?)";

    // The Console line of a Pixel Art Cleanup step that did not apply (S46 R33), once per
    // texture and guard
    void warnPixelCleanupStep(const std::string& assetPath, const TextureSourceAnalysis& analysis, std::set<std::string>& warned){
        if (analysis.stepState != "guarded" && analysis.stepState != "failed")
            return;
        if (!warned.insert(assetPath + "|" + analysis.stepGuard).second)
            return;
        if (analysis.stepState == "guarded")
            Out::warning("Pixel Art Cleanup of %s needs a person (guard %s): the raw source was cooked.", assetPath.c_str(), analysis.stepGuard.c_str());
        else
            Out::warning("Pixel Art Cleanup of %s did not run (%s): the raw source was cooked.", assetPath.c_str(), analysis.stepGuard.c_str());
    }

    // The .meta read once for the cook: the importer's settings (false: none stored, or `error`)
    // and the Pixel Art Cleanup step's recipe (S46 R33), so a texture without the step pays no
    // second read
    bool readStoredImport(const fs::path& absolute, TextureImportSettings& settings, std::string& recipe, std::string& error){
        const YAML::Node importMap = SetAssetMetaCmd::read(absolute, "import");
        recipe = jasperengine::editor::pixelart::cleanup::importStepRecipeText(absolute, importMap);
        settings = TextureImportSettings();
        if (!importMap.IsMap())
            return false;
        const YAML::Node stored = importMap["textureImporter"];
        if (!stored || stored.IsNull())
            return false;
        return TextureImportSettings::parse(stored, settings, &error);
    }

    // what a cook takes from two settings is the same (the inference's reason aside): a stored block
    // of no reference that its texture's use confirms stays as it is
    bool sameButTheReason(TextureImportSettings a, TextureImportSettings b){
        a.inferredFrom.clear();
        b.inferredFrom.clear();
        return YAML::Dump(a.serialize()) == YAML::Dump(b.serialize());
    }

    // fs::path::extension() of the bytes, without a fs::path: one made from a name that is not
    // UTF-8 throws on Windows, where narrow strings are converted with the UTF-8 code page
    std::string cookLowerExtension(const std::string& path){
#ifdef _WIN32
        const size_t slash = path.find_last_of("/\\");
#else
        const size_t slash = path.find_last_of('/');
#endif
        const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
        const size_t dot = name.rfind('.');
        std::string extension = dot == std::string::npos || dot == 0 || name == ".." ? std::string() : name.substr(dot);
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c){ return (char)std::tolower(c); });
        return extension;
    }

    std::vector<std::string> cookWarnings(const TextureImportSettings& settings, const TextureInference& inference,
                                          const TextureCookResult& result){
        std::vector<std::string> warnings = TextureTypeInference::conflicts(settings.resolvedType(), inference);
        for (const std::string& warning : result.plan.choice.warnings)
            warnings.push_back(warning);
        for (const std::string& warning : result.record.warnings)
            if (std::find(warnings.begin(), warnings.end(), warning) == warnings.end())
                warnings.push_back(warning);
        return warnings;
    }

}

const char* editor::textureCookStatusName(TextureCookStatus status){
    switch (status){
        case TextureCookStatus::Queued: return "queued";
        case TextureCookStatus::Cooking: return "cooking";
        case TextureCookStatus::Cooked: return "cooked";
        case TextureCookStatus::Failed: return "failed";
        case TextureCookStatus::Source: return "source";
        case TextureCookStatus::None: default: return "none";
    }
}

bool editor::isCookableTexture(const std::string& path){
    static const std::set<std::string> extensions = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".psd", ".psb", ".tif", ".tiff", ".gif", ".hdr", ".exr", ".pic", ".pnm"};
    // a name that is not UTF-8 (a Latin-1 file) cannot be a key of the cache's tables or of an
    // export's index.json: such a file loads from its source, as before cooks
    return extensions.count(cookLowerExtension(path)) > 0 && texsynth::isValidUtf8(path);
}

bool editor::isEditorDecodedTexture(const std::string& path){
    const std::string extension = cookLowerExtension(path);
    return extension == ".tif" || extension == ".tiff" || extension == ".psb";
}

bool editor::isTextureSource(const std::string& path){
    const std::string extension = cookLowerExtension(path);
    return isCookableTexture(path) || extension == ".svg" || extension == ".ktx2";
}

TextureProjectSettings editor::textureProjectSettingsOf(const Project& project){
    TextureProjectSettings settings = project.getTextureSettings();
    settings.strategy = project.getTextureStrategy() == TextureStrategy::FIT ? TextureSizeStrategy::Fit
                      : project.getTextureStrategy() == TextureStrategy::RESIZE ? TextureSizeStrategy::Resize
                                                                               : TextureSizeStrategy::None;
    return settings;
}

std::vector<std::string> editor::projectTextureSources(const Project& project, bool cookableOnly){
    std::vector<std::string> paths;
    const fs::path assets = project.getAssetsPath().lexically_normal();
    // an earlier export left in the project ships nothing, its cooks neither (Exporter: W-EXPORT-FOLDER-SKIPPED)
    exportfiles::ExportFolderFinder exports(project.getProjectPath(), project.getName().empty() ? "jasperengine-project"
                                                                                                 : project.getLibName());
    project.getAssetDatabase().forEachAsset([&](const AssetDatabase::AssetInfo& info){
        if (info.type != AssetType::Texture)
            return;
        if (exports.contains(project.getProjectPath() / info.path))
            return;
        // an .exr has an identity, but no export ever cooked one, and a file nothing loads must
        // not start costing an old project cook time, or stop its export when it cannot be read
        if (cookLowerExtension(info.path) == ".exr")
            return;
        const std::string relative = (project.getProjectPath() / info.path).lexically_normal().lexically_relative(assets).generic_string();
        if (relative.empty() || relative == "." || relative.rfind("..", 0) == 0)
            return;
        if (cookableOnly ? isCookableTexture(relative) : isTextureSource(relative))
            paths.push_back(relative);
    });
    std::sort(paths.begin(), paths.end());
    return paths;
}

bool editor::gatherTextureInputs(Project& project, const std::string& assetPath, TextureCookInputs& out){
    out = TextureCookInputs();
    out.assetPath = assetPath;
    out.absolute = (project.getAssetsPath() / fs::path(assetPath)).lexically_normal();
    out.projectRelative = project.normalizeToProjectRelative(out.absolute).generic_string();
    std::string error;
    out.hasSettings = readStoredImport(out.absolute, out.settings, out.pixelCleanupRecipe, error);
    if (!error.empty())
        return false;
    out.inference = TextureTypeInference::infer(project, out.projectRelative);
    // a block inferred from no reference, or by an earlier rule the current one reads otherwise
    // (#1127), gives way to what the texture's uses say now
    if (!out.hasSettings){
        out.settings = TextureTypeInference::inferredSettings(out.inference);
    }else if (TextureTypeInference::isProvisional(out.settings) || TextureTypeInference::isSuperseded(out.settings, out.inference, out.projectRelative)){
        TextureImportSettings inferred = TextureTypeInference::inferredSettings(out.inference);
        if (!sameButTheReason(inferred, out.settings))
            out.settings = std::move(inferred);
    }
    return true;
}

bool editor::looksLikePixelArt(const fs::path& absolute, const std::string& assetPath){
    static const std::set<std::string> folders = {"sprites", "sprite", "tiles", "tileset", "tilesets", "pixelart", "pixel-art", "pixel_art"};
    for (const fs::path& part : fs::path(assetPath).parent_path()){
        std::string name = part.generic_string();
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c){ return (char)std::tolower(c); });
        if (folders.count(name))
            return true;
    }
    int width = 0, height = 0, channels = 0;
    if (!stbi_info(absolute.string().c_str(), &width, &height, &channels) || width > 512 || height > 512)
        return false;
    unsigned char* pixels = stbi_load(absolute.string().c_str(), &width, &height, &channels, 4);
    if (!pixels)
        return false;
    std::unordered_set<uint32_t> colors;
    const size_t count = (size_t)width * (size_t)height;
    bool few = true;
    for (size_t i = 0; i < count && few; i++){
        const unsigned char* p = pixels + i * 4;
        if (p[3] == 0)
            continue;
        colors.insert((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
        few = colors.size() <= 256;
    }
    stbi_image_free(pixels);
    return few;
}

bool editor::writeImportSettingsNow(Project& project, const std::string& assetPath){
    if (!isCookableTexture(assetPath))
        return false;
    TextureCookInputs inputs;
    if (!gatherTextureInputs(project, assetPath, inputs) || inputs.hasSettings)
        return false;
    const bool evidence = TextureTypeInference::hasEvidence(inputs.inference);
    std::error_code ec;
    if (!fs::exists(SetAssetMetaCmd::metaPathOf(inputs.absolute), ec))
        return false;
    // Pixel Art Mode (S42 R1), written once with the type: turning the mode off later changes no file
    const TextureInference& inference = inputs.inference;
    if (project.getPixelArtSettings().enabled && inference.shape == TextureShape::Tex2D){
        const bool unreferenced = inference.type == TextureImportType::Default && inference.uses.empty() && !inference.linear;
        if (inference.type == TextureImportType::Sprite || inference.type == TextureImportType::UI){
            inputs.settings.pixelArt = true;
        }else if (unreferenced && looksLikePixelArt(inputs.absolute, assetPath)){
            inputs.settings.pixelArt = true;
            inputs.settings.type = TextureImportType::Sprite;
            inputs.settings.inferredFrom = inference.reason + " (Pixel Art Mode)";
        }
    }
    // nothing to go on (no reference, not pixel art): its first use decides
    if (!evidence && !inputs.settings.pixelArt)
        return false;
    // not a step of the history: the settings the texture always had, written down (R30)
    SetAssetMetaCmd command(&project, project.normalizeToProjectRelative(inputs.absolute), TextureImportSettings::metaKey,
                            inputs.settings.serialize());
    return command.execute();
}

TextureCookRequest editor::makeTextureCookRequest(const TextureCookInputs& inputs, const TextureProjectSettings& project, TextureFamily family){
    TextureCookRequest request;
    request.source = inputs.absolute;
    request.assetPath = inputs.assetPath;
    request.settings = inputs.settings;
    request.project = project;
    request.family = family;
    request.cpuReadable = inputs.inference.cpuReadable;
    request.cpuReason = inputs.inference.cpuReason;
    request.cpuCopy = inputs.inference.cpuCopy;
    request.step = pixelart::cleanup::importCookStep(inputs.pixelCleanupRecipe);
    return request;
}

// ---- jobs

struct TextureCookQueue::Job {
    std::string assetPath;
    TextureFamily family = TextureFamily::Desktop;
    uint64_t epoch = 0;
    // main thread's part of the inputs
    TextureCookInputs inputs;
    std::vector<DepEdge> edges;
    TextureProjectSettings project;
    std::atomic<bool> cancel{false};
    bool cooking = false;               // the second stage (the plan missed the cache)
    uint64_t workingBytes = 0;
    jobs::Task<void> task;
    // results
    TextureCookResult result;
    bool sourceOnly = false;
    bool inferred = false;              // settings were inferred: written by the main thread
    std::string replaces;               // YAML of the superseded inference they replace ("" none)
    bool cpuRead = false;               // read on the CPU (isReadOnCpu, requireCpuReadable)
    bool cpuCopy = false;               // a six-file cube's face (isCubeFaceInOpenScene, requireCpuCopy)
    bool uncompressedPreview = false;   // Preferences > Uncompressed Desktop Previews (desktop jobs)
    // the Pixel Art Cleanup run its plan and cook share with the texture's other families in
    // flight (S46 R33); dropped when the job is done (main thread)
    std::shared_ptr<TextureCookStep::Memo> stepMemo;
};

struct TextureCookQueue::SwapIn {
    std::string assetPath;
    jobs::Task<std::vector<std::pair<std::string, std::shared_ptr<std::array<TextureData, 6>>>>> task;
};

TextureCookQueue& TextureCookQueue::get(){
    static TextureCookQueue* queue = new TextureCookQueue();
    return *queue;
}

TextureCookQueue::TextureCookQueue() = default;
TextureCookQueue::~TextureCookQueue() = default;

void TextureCookQueue::attach(Project* newProject){
    if (newProject == project)
        return;
    if (project){
        cancelJobs(true);
        for (const std::shared_ptr<SwapIn>& swap : swaps)
            swap->task.wait();
        swaps.clear();
        CookedTextures::setProvider(nullptr, "");
        CookedTextures::setCpuReadHandler(nullptr);
        CookedTextures::setCpuCopyHandler(nullptr);
        TextureDataPool::setProcessingProvider(nullptr);
        TextureDataPool::setPendingReplacementCounter(nullptr);
        SetAssetMetaCmd::removeWriteListener(this);
        cache.saveSources();
        cache.close();
        std::lock_guard<std::mutex> lock(mutex);
        entries.clear();
        settingsMemo.clear();
        loaderInbox.clear();
        metaWrites.clear();
        cpuRequests.clear();
        rereads.clear();
        cpuRecooks.clear();
        copyRequests.clear();
        copyRecooks.clear();
        progressDone = progressTotal = 0;
        memoryInUse = 0;
        scanned = false;
        inferredWrites = InferredWrites();
    }
    project = newProject;
    if (!project)
        return;
    projectSettings = textureProjectSettingsOf(*project);
    cache.open(project->getProjectInternalPath() / "cache" / "textures" / "v1", projectSettings.globalCacheDir,
               (uint64_t)std::max(projectSettings.cacheSizeMB, 64) << 20);
    registerEditorTextureCodecs();
    CookedTextures::setProvider([this](const std::string& assetPath, CookedTextureEntry& out){
        return cookedEntry(assetPath, out);
    }, textureFamilyName(getViewFamily()));
    CookedTextures::setCpuReadHandler([this](const std::string& assetPath){
        requireCpuReadable(assetPath);
    });
    CookedTextures::setCpuCopyHandler([this](const std::string& assetPath){
        requireCpuCopy(assetPath);
    });
    TextureDataPool::setProcessingProvider([this](const std::string& path, TextureProcessing& out){
        return processingFor(CookedTextures::normalize(path), out);
    });
    TextureDataPool::setPendingReplacementCounter([this](std::string* describe){
        return pendingShownReplacements(describe);
    });
    SetAssetMetaCmd::addWriteListener(this, [this](Project* writer, const fs::path& asset, const std::string& key){
        if (writer != project || key.rfind("import", 0) != 0)
            return;
        const std::string assetPath = assetPathOf(writer->getProjectPath() / asset);
        if (assetPath.empty())
            return;
        // the Pixel Art Cleanup step (S46 R33) is not part of the importer's settings: its
        // edit always cooks again
        if (key.rfind("import.pixelCleanup", 0) == 0 && isCookableTexture(assetPath))
            invalidate(assetPath);
        else
            settingsChanged(assetPath);
    });
}

fs::path TextureCookQueue::absoluteOf(const std::string& assetPath) const{
    return project ? (project->getAssetsPath() / fs::path(assetPath)).lexically_normal() : fs::path();
}

std::string TextureCookQueue::assetPathOf(const fs::path& absolute) const{
    if (!project)
        return {};
    const fs::path relative = absolute.lexically_normal().lexically_relative(project->getAssetsPath().lexically_normal());
    const std::string text = relative.generic_string();
    if (text.empty() || text == "." || text.rfind("..", 0) == 0)
        return {};
    return text;
}

bool TextureCookQueue::isEditorDerived(const std::string& assetPath) const{
    if (!project)
        return false;
    const std::string relative = absoluteOf(assetPath).lexically_relative(project->getProjectInternalPath().lexically_normal()).generic_string();
    return !relative.empty() && relative != "." && relative.rfind("..", 0) != 0;
}

void TextureCookQueue::setViewFamily(TextureFamily family){
    if ((int)family == viewFamily.load())
        return;
    viewFamily = (int)family;
    if (!project)
        return;
    CookedTextures::setProvider([this](const std::string& assetPath, CookedTextureEntry& out){
        return cookedEntry(assetPath, out);
    }, textureFamilyName(family));
    // what renders now reloads with the new family's cooks (raw until they land)
    std::vector<std::string> paths;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [key, entry] : entries)
            if (key.second == (int)TextureFamily::Desktop)
                paths.push_back(key.first);
    }
    for (const std::string& path : paths)
        startSwap(path);
}

TextureFamily TextureCookQueue::getViewFamily() const{
    return (TextureFamily)viewFamily.load();
}

void TextureCookQueue::setUncompressedDesktopPreviews(bool uncompressed){
    if (uncompressedDesktopPreviews.exchange(uncompressed) == uncompressed || !project)
        return;
    // a key of every desktop cook: what renders reloads with the new cooks
    invalidateAll();
}

bool TextureCookQueue::getUncompressedDesktopPreviews() const{
    return uncompressedDesktopPreviews.load();
}

void TextureCookQueue::setMemoryBudget(uint64_t bytes){
    memoryBudget = std::max<uint64_t>(bytes, 64ull << 20);
}

uint64_t TextureCookQueue::getMemoryBudget() const{
    return memoryBudget;
}

TextureProjectSettings TextureCookQueue::getProjectSettings() const{
    std::lock_guard<std::mutex> lock(mutex);
    return projectSettings;
}

void TextureCookQueue::projectSettingsChanged(){
    if (!project)
        return;
    const TextureProjectSettings next = textureProjectSettingsOf(*project);
    TextureProjectSettings previous;
    {
        std::lock_guard<std::mutex> lock(mutex);
        previous = projectSettings;
        projectSettings = next;
    }
    if (previous.globalCacheDir != next.globalCacheDir){
        cancelJobs(true);
        cache.saveSources();
        cache.close();
        cache.open(project->getProjectInternalPath() / "cache" / "textures" / "v1", next.globalCacheDir,
                   (uint64_t)std::max(next.cacheSizeMB, 64) << 20);
    }else{
        cache.setCap((uint64_t)std::max(next.cacheSizeMB, 64) << 20);
    }
    // the per-family defaults and the strategy are inputs of every key
    if (previous.defaultQuality != next.defaultQuality || previous.defaultMaxSize != next.defaultMaxSize ||
        previous.strategy != next.strategy || previous.globalCacheDir != next.globalCacheDir)
        invalidateAll();
}

// ---- settings and inputs

bool TextureCookQueue::settingsOf(const std::string& assetPath, TextureImportSettings& out, std::string* pixelCleanupRecipe){
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = settingsMemo.find(assetPath);
        if (it != settingsMemo.end()){
            out = it->second.settings;
            if (pixelCleanupRecipe)
                *pixelCleanupRecipe = it->second.pixelCleanupRecipe;
            return it->second.has;
        }
    }
    StoredImport stored;
    std::string error;
    stored.has = readStoredImport(absoluteOf(assetPath), stored.settings, stored.pixelCleanupRecipe, error);
    if (!stored.has && !error.empty())
        Out::warning("%s: texture import settings: %s", assetPath.c_str(), error.c_str());
    out = stored.settings;
    if (pixelCleanupRecipe)
        *pixelCleanupRecipe = stored.pixelCleanupRecipe;
    const bool has = stored.has;
    std::lock_guard<std::mutex> lock(mutex);
    settingsMemo[assetPath] = std::move(stored);
    return has;
}

bool TextureCookQueue::processingFor(const std::string& assetPath, TextureProcessing& out){
    if (!project || !isCookableTexture(assetPath) || isEditorDerived(assetPath))
        return false;
    TextureImportSettings settings;
    if (!settingsOf(assetPath, settings))
        return false;
    TextureProjectSettings projectCopy;
    {
        std::lock_guard<std::mutex> lock(mutex);
        projectCopy = projectSettings;
    }
    out = settings.resolve(getViewFamily(), projectCopy).processing();
    return true;
}

bool TextureCookQueue::cookedEntry(const std::string& assetPath, CookedTextureEntry& out){
    if (!isCookableTexture(assetPath) || isEditorDerived(assetPath))
        return false;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find({assetPath, viewFamily.load()});
    if (it != entries.end() && it->second.state.status == TextureCookStatus::Cooked && !it->second.state.stale){
        const TextureCookRecord& record = it->second.state.record;
        out = CookedTextureEntry();
        out.file = cache.artifactPath(record.key).string();
        out.width = record.logicalWidth;
        out.height = record.logicalHeight;
        out.format = record.format;
        out.flags = record.flags;
        out.levels = record.levels;
        out.faces = record.faces;
        out.bytes = record.diskBytes;
        out.tailBytes = record.tailBytes;
        if (record.cpuBytes > 0)
            out.cpuFile = cache.artifactPath(record.key, ".cpu.ktx2").string();
        return true;
    }
    // loaded through the raw path: cook it soon
    if (it == entries.end() || it->second.state.status != TextureCookStatus::Source)
        loaderInbox.push_back(assetPath);
    return false;
}

// ---- requests

void TextureCookQueue::request(const std::string& assetPath, TextureFamily family, int priority){
    if (!project || !isCookableTexture(assetPath) || isEditorDerived(assetPath))
        return;
    // a reference to a file that is not there (a model's missing image) is the reference's
    // problem, reported where it resolves: nothing to cook
    std::error_code missing;
    if (!fs::is_regular_file(absoluteOf(assetPath), missing))
        return;
    std::lock_guard<std::mutex> lock(mutex);
    Entry& entry = entries[{assetPath, (int)family}];
    if (entry.queued || entry.job){
        entry.priority = std::max(entry.priority, priority);
        return;
    }
    const TextureCookStatus status = entry.state.status;
    if ((status == TextureCookStatus::Cooked && !entry.state.stale) || status == TextureCookStatus::Failed ||
        status == TextureCookStatus::Source){
        entry.priority = std::max(entry.priority, priority);
        return;
    }
    entry.queued = true;
    entry.priority = priority;
    entry.order = sequence++;
    entry.state.status = TextureCookStatus::Queued;
    progressTotal++;
}

void TextureCookQueue::requestAll(const std::vector<TextureFamily>& families, int priority){
    if (!project)
        return;
    for (const std::string& path : projectTextureSources(*project, true)){
        for (TextureFamily family : families){
            {
                // a reimport cooks again what failed, too
                std::lock_guard<std::mutex> lock(mutex);
                auto it = entries.find({path, (int)family});
                if (it != entries.end() && it->second.state.status == TextureCookStatus::Failed)
                    it->second.state.status = TextureCookStatus::None;
            }
            request(path, family, priority);
        }
    }
}

void TextureCookQueue::invalidate(const std::string& assetPath){
    std::vector<TextureFamily> families;
    {
        std::lock_guard<std::mutex> lock(mutex);
        settingsMemo.erase(assetPath);
        for (auto it = cleanupWarned.lower_bound(assetPath + "|"); it != cleanupWarned.end() && it->rfind(assetPath + "|", 0) == 0;)
            it = cleanupWarned.erase(it);
        for (auto& [key, entry] : entries){
            if (key.first != assetPath)
                continue;
            entry.epoch++;
            entry.reread = false;
            if (entry.job){
                entry.job->cancel = true;
                entry.job.reset();
            }
            if (entry.state.status == TextureCookStatus::Cooked)
                entry.state.stale = true;
            else if (entry.state.status != TextureCookStatus::Queued)
                entry.state.status = TextureCookStatus::None;
            if (entry.queued){
                entry.queued = false;
                progressTotal = std::max(0, progressTotal - 1);
            }
            families.push_back((TextureFamily)key.second);
        }
    }
    for (TextureFamily family : families){
        std::lock_guard<std::mutex> lock(mutex);
        Entry& entry = entries[{assetPath, (int)family}];
        entry.queued = true;
        entry.order = sequence++;
        if (entry.state.status != TextureCookStatus::Cooked)
            entry.state.status = TextureCookStatus::Queued;
        progressTotal++;
    }
    // what renders it now reloads (raw: the stale cook is no longer offered)
    startSwap(assetPath);
}

void TextureCookQueue::invalidateAll(){
    std::set<std::string> paths;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [key, entry] : entries)
            paths.insert(key.first);
    }
    for (const std::string& path : paths)
        invalidate(path);
}

void TextureCookQueue::sourceChanged(const std::string& assetPath){
    if (!project || !isCookableTexture(assetPath))
        return;
    invalidate(assetPath);
}

void TextureCookQueue::settingsChanged(const std::string& assetPath){
    if (!project || !isTextureSource(assetPath))
        return;
    StoredImport now;
    std::string error;
    now.has = readStoredImport(absoluteOf(assetPath), now.settings, now.pixelCleanupRecipe, error);
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = settingsMemo.find(assetPath);
        // our own write of inferred settings, or a write that changed nothing the cook reads
        // (the Pixel Art Cleanup recipe is one of its inputs, S46 R33)
        if (it != settingsMemo.end() && it->second.has == now.has && it->second.settings == now.settings &&
            it->second.pixelCleanupRecipe == now.pixelCleanupRecipe)
            return;
        settingsMemo[assetPath] = now;
    }
    if (!isCookableTexture(assetPath)){
        startSwap(assetPath);
        return;
    }
    {
        // a type change can make a source-only texture cookable again
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [key, entry] : entries)
            if (key.first == assetPath && entry.state.status == TextureCookStatus::Source)
                entry.state.status = TextureCookStatus::None;
    }
    invalidate(assetPath);
    // invalidate() dropped the memo: keep the settings just read
    std::lock_guard<std::mutex> lock(mutex);
    settingsMemo[assetPath] = std::move(now);
}

void TextureCookQueue::cancelJobs(bool wait){
    std::vector<std::shared_ptr<Job>> jobsToWait;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [key, entry] : entries){
            if (entry.queued){
                entry.queued = false;
                if (entry.state.status == TextureCookStatus::Queued)
                    entry.state.status = TextureCookStatus::None;
            }
            if (entry.job){
                entry.job->cancel = true;
                entry.job.reset();
                entry.epoch++;
                if (entry.state.status == TextureCookStatus::Cooking)
                    entry.state.status = TextureCookStatus::None;
            }
        }
        for (const std::shared_ptr<Job>& job : running){
            job->cancel = true;
            job->task.cancel();
        }
        jobsToWait = running;
        progressDone = progressTotal = 0;
    }
    if (!wait)
        return;
    for (const std::shared_ptr<Job>& job : jobsToWait)
        job->task.wait();
    std::lock_guard<std::mutex> lock(mutex);
    running.clear();
    memoryInUse = 0;
}

void TextureCookQueue::cancelAll(){
    cancelJobs(false);
}

// ---- the loop

bool TextureCookQueue::update(){
    if (!project)
        return false;
    // the loads that went raw since the last update: cook them first
    std::vector<std::string> inbox;
    {
        std::lock_guard<std::mutex> lock(mutex);
        inbox.swap(loaderInbox);
    }
    const TextureFamily view = getViewFamily();
    for (const std::string& path : inbox){
        request(path, view, Loaded);
        // shown raw until its cook swaps in: a capture waits for it (pendingShownReplacements)
        std::lock_guard<std::mutex> lock(mutex);
        auto it = entries.find({path, (int)view});
        if (it != entries.end() && (it->second.queued || it->second.job))
            it->second.shownRaw = true;
    }
    if (!scanned && project->getAssetIndex().isOpen() && project->getAssetIndex().isReady())
        scanProject();

    collectJobs();
    writeInferredSettings();
    applyCpuRequests();
    startRereads();
    startJobs();
    collectSwaps();
    reportInferredWrites();
    return isBusy();
}

void TextureCookQueue::scanProject(){
    scanned = true;
    requestAll({TextureFamily::Desktop}, Background);
}

size_t TextureCookQueue::pendingShownReplacements(std::string* describe) const{
    std::lock_guard<std::mutex> lock(mutex);
    // nothing queued, cooking, waiting to re-read or swapping: one compare
    if (loaderInbox.empty() && swaps.empty() && running.empty() && rereads.empty() && progressDone >= progressTotal)
        return 0;
    size_t count = 0;
    std::vector<std::string> names;
    auto add = [&](const std::string& assetPath, const char* what){
        count++;
        if (describe && names.size() < 8)
            names.push_back(assetPath + " (" + what + ")");
    };
    for (const std::string& assetPath : loaderInbox)
        add(assetPath, "loaded raw, its cook not queued yet");
    for (const auto& [key, entry] : entries){
        if (entry.shownRaw && (entry.queued || entry.job))
            add(key.first, entry.job ? "cooking" : "queued to cook");
    }
    for (const auto& [key, due] : rereads){
        auto it = entries.find(key);
        if (it != entries.end() && it->second.shownRaw)
            add(key.first, "cooking again in a moment");
    }
    for (const std::shared_ptr<SwapIn>& swap : swaps)
        add(swap->assetPath, "cooked, swapping in");
    if (describe && count > 0){
        *describe = std::to_string(count) + " texture cook(s) to show: ";
        for (size_t i = 0; i < names.size(); i++)
            *describe += (i ? ", " : "") + names[i];
        if (count > names.size())
            *describe += " and " + std::to_string(count - names.size()) + " more";
    }
    return count;
}

bool TextureCookQueue::isBusy() const{
    std::lock_guard<std::mutex> lock(mutex);
    if (!running.empty() || !swaps.empty() || !metaWrites.empty() || !rereads.empty())
        return true;
    for (const auto& [key, entry] : entries)
        if (entry.queued)
            return true;
    return false;
}

TextureCookQueue::Progress TextureCookQueue::getProgress() const{
    std::lock_guard<std::mutex> lock(mutex);
    Progress progress;
    progress.done = progressDone;
    progress.total = progressTotal;
    for (const std::shared_ptr<Job>& job : running){
        if (job->cooking && !job->cancel){
            progress.current = job->assetPath;
            break;
        }
    }
    return progress;
}

bool TextureCookQueue::getState(const std::string& assetPath, TextureFamily family, TextureCookState& out) const{
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find({assetPath, (int)family});
    if (it == entries.end())
        return false;
    out = it->second.state;
    return true;
}

bool TextureCookQueue::isPending(const std::string& assetPath, TextureFamily family) const{
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find({assetPath, (int)family});
    return it != entries.end() && (it->second.queued || it->second.job);
}

TextureCookStatus TextureCookQueue::badgeStatus(const std::string& assetPath) const{
    std::lock_guard<std::mutex> lock(mutex);
    TextureCookStatus worst = TextureCookStatus::None;
    auto rank = [](TextureCookStatus status){
        switch (status){
            case TextureCookStatus::Failed: return 3;
            case TextureCookStatus::Cooking: return 2;
            case TextureCookStatus::Queued: return 1;
            default: return 0;
        }
    };
    for (auto it = entries.lower_bound({assetPath, 0}); it != entries.end() && it->first.first == assetPath; ++it)
        if (rank(it->second.state.status) > rank(worst))
            worst = it->second.state.status;
    return worst;
}

void TextureCookQueue::startJobs(){
    // plans are light; cooks take working memory: at most the budget (one over-budget cook
    // runs alone)
    const int maxPlans = 4;
    std::vector<std::pair<std::string, int>> candidates;
    std::vector<std::shared_ptr<Job>> toCook;
    {
        std::lock_guard<std::mutex> lock(mutex);
        int plans = 0;
        for (const std::shared_ptr<Job>& job : running)
            plans += job->cooking ? 0 : 1;
        if (plans >= maxPlans)
            return;
        std::vector<std::pair<const std::pair<std::string, int>*, const Entry*>> queued;
        for (const auto& [key, entry] : entries)
            if (entry.queued && !entry.job)
                queued.push_back({&key, &entry});
        std::sort(queued.begin(), queued.end(), [](const auto& a, const auto& b){
            if (a.second->priority != b.second->priority)
                return a.second->priority > b.second->priority;
            return a.second->order < b.second->order;
        });
        for (size_t i = 0; i < queued.size() && plans + (int)candidates.size() < maxPlans; i++)
            candidates.push_back(*queued[i].first);
    }
    for (const auto& key : candidates){
        auto job = std::make_shared<Job>();
        job->assetPath = key.first;
        job->family = (TextureFamily)key.second;
        // the main thread's part: settings and the references from the index
        job->inputs.assetPath = key.first;
        job->inputs.absolute = absoluteOf(key.first);
        job->inputs.projectRelative = project->normalizeToProjectRelative(job->inputs.absolute).generic_string();
        job->inputs.hasSettings = settingsOf(key.first, job->inputs.settings, &job->inputs.pixelCleanupRecipe);
        job->edges = TextureTypeInference::referenceEdges(*project, job->inputs.projectRelative);
        const bool readOnCpu = isReadOnCpu(key.first);
        const bool cubeFace = isCubeFaceInOpenScene(key.first);
        {
            std::lock_guard<std::mutex> lock(mutex);
            job->project = projectSettings;
            job->uncompressedPreview = uncompressedDesktopPreviews.load() && job->family == TextureFamily::Desktop;
            auto it = entries.find(key);
            if (it == entries.end() || !it->second.queued || it->second.job)
                continue;
            Entry& entry = it->second;
            entry.queued = false;
            entry.job = job;
            job->epoch = entry.epoch;
            job->cpuRead = readOnCpu || cpuRecooks.erase(key.first) > 0;
            job->cpuCopy = cubeFace || copyRecooks.erase(key.first) > 0;
            // another family of this texture in flight shares its Pixel Art Cleanup run
            if (!job->inputs.pixelCleanupRecipe.empty()){
                for (const std::shared_ptr<Job>& other : running){
                    if (other->stepMemo && other->assetPath == job->assetPath && other->inputs.pixelCleanupRecipe == job->inputs.pixelCleanupRecipe){
                        job->stepMemo = other->stepMemo;
                        break;
                    }
                }
                if (!job->stepMemo)
                    job->stepMemo = std::make_shared<TextureCookStep::Memo>();
            }
            running.push_back(job);
        }
        jobs::SubmitOptions options;
        options.lane = jobs::Lane::Background;
        options.name = "texture-plan";
        Project* owner = project;
        TextureCookCache* cookCache = &cache;
        job->task = jobs::submit([job, owner, cookCache](){
            if (job->cancel)
                return;
            TextureCookInputs& inputs = job->inputs;
            inputs.inference = TextureTypeInference::fromEdges(*owner, inputs.projectRelative, job->edges);
            // read on the CPU by an open scene, which its saved references may not show yet
            if (job->cpuRead && !inputs.inference.cpuReadable){
                inputs.inference.cpuReadable = true;
                inputs.inference.cpuReason = "read on the CPU";
            }
            // a face of an open scene's six-file sky, which its saved references may not show yet
            if (job->cpuCopy && !inputs.inference.cpuCopy){
                inputs.inference.cpuCopy = true;
                inputs.inference.cpuCopyReason = "face of an open scene's six-file cube";
            }
            // written down once, from the texture's first use (R2): an inference of no reference
            // stays in memory, and a stored one of no reference is replaced only by a different result,
            // as is one an earlier rule wrote that the current rule reads otherwise (#1127)
            const bool superseded = inputs.hasSettings && TextureTypeInference::isSuperseded(inputs.settings, inputs.inference, inputs.projectRelative);
            const bool provisional = inputs.hasSettings && (superseded || TextureTypeInference::isProvisional(inputs.settings));
            if (!inputs.hasSettings || provisional){
                TextureImportSettings inferred = TextureTypeInference::inferredSettings(inputs.inference);
                if (!provisional || !sameButTheReason(inferred, inputs.settings)){
                    job->inferred = TextureTypeInference::hasEvidence(inputs.inference);
                    if (superseded)
                        job->replaces = YAML::Dump(inputs.settings.serialize());
                    inputs.settings = std::move(inferred);
                }
            }
            if (inputs.inference.sourceOnly){
                job->sourceOnly = true;
                job->result.ok = true;
                return;
            }
            TextureCookRequest request = makeTextureCookRequest(inputs, job->project, job->family);
            request.step.memo = job->stepMemo;
            request.uncompressedPreview = job->uncompressedPreview;
            if (!TextureCooker::plan(*cookCache, request, job->result.plan, job->result.error))
                return;
            if (cookCache->has(job->result.plan.key) && cookCache->load(job->result.plan.key, job->result.record)){
                job->result.record.sourceBytes = job->result.plan.analysis.bytes;
                job->result.ok = true;
                job->result.cacheHit = true;
                return;
            }
            job->workingBytes = TextureCooker::workingBytes(job->result.plan.analysis, job->result.plan.resolved);
        }, options);
    }

    // second stages whose plans missed the cache, within the memory budget
    std::lock_guard<std::mutex> lock(mutex);
    for (const std::shared_ptr<Job>& job : running){
        if (!job->cooking || job->task.isValid() || job->cancel)
            continue;
        if (memoryInUse > 0 && memoryInUse + job->workingBytes > memoryBudget)
            continue;
        memoryInUse += job->workingBytes;
        auto entry = entries.find({job->assetPath, (int)job->family});
        if (entry != entries.end() && entry->second.job == job)
            entry->second.state.status = TextureCookStatus::Cooking;
        toCook.push_back(job);
    }
    for (const std::shared_ptr<Job>& job : toCook){
        jobs::SubmitOptions options;
        options.lane = jobs::Lane::Background;
        options.gate = jobs::GateClass::Heavy;
        options.name = "texture-cook";
        TextureCookCache* cookCache = &cache;
        job->task = jobs::submit([job, cookCache](){
            TextureCookRequest request = makeTextureCookRequest(job->inputs, job->project, job->family);
            request.step.memo = job->stepMemo;
            request.uncompressedPreview = job->uncompressedPreview;
            job->result = TextureCooker::cook(*cookCache, request, [job](){ return job->cancel.load(); });
        }, options);
    }
}

void TextureCookQueue::collectJobs(){
    std::vector<std::shared_ptr<Job>> finished;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto it = running.begin(); it != running.end();){
            const std::shared_ptr<Job>& job = *it;
            // a cook stage cancelled before it started
            if (!job->task.isValid() && job->cancel){
                it = running.erase(it);
                continue;
            }
            if (!job->task.isValid() || !job->task.isReady()){
                ++it;
                continue;
            }
            finished.push_back(job);
            it = running.erase(it);
        }
    }
    for (const std::shared_ptr<Job>& job : finished){
        try{
            job->task.get();
        }catch (const std::exception& e){
            if (job->result.error.empty())
                job->result.error = e.what();
            job->result.ok = false;
        }
        bool swap = false;
        bool planned = false;
        // the source went away while it cooked (deleted, moved): no cook and no error
        std::error_code missing;
        const bool gone = !job->result.ok && !fs::is_regular_file(job->inputs.absolute, missing);
        // a failure on a file that is not the one the cook read (still being written when the
        // watcher delivered it): not a broken file. Stat'ed after a failure only.
        const bool changed = !job->result.ok && !job->result.error.empty() && !gone && !job->result.cancelled && !job->cancel &&
                             TextureSourceStamp::of(job->inputs.absolute).changedSince(job->result.plan.sourceStamp);
        bool reread = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (job->cooking)
                memoryInUse -= std::min(memoryInUse, job->workingBytes);
            auto it = entries.find({job->assetPath, (int)job->family});
            const bool current = it != entries.end() && it->second.job == job && it->second.epoch == job->epoch && !job->cancel;
            if (job->inferred && current){
                metaWrites.push_back({job->assetPath, YAML::Dump(job->inputs.settings.serialize()), job->replaces});
                job->inferred = false;
            }
            if (!current){
                job->stepMemo.reset();
                continue;
            }
            Entry& entry = it->second;
            TextureCookState& state = entry.state;
            if (!job->cooking && job->result.ok == false && job->result.error.empty() && job->workingBytes > 0){
                // the plan missed the cache: the cook stage starts within the budget
                job->cooking = true;
                job->task = jobs::Task<void>();
                running.push_back(job);
                state.status = TextureCookStatus::Queued;
                state.plan = job->result.plan;
                planned = true;
            }else{
                entry.job.reset();
                progressDone++;
                state.warnings = cookWarnings(job->inputs.settings, job->inputs.inference, job->result);
                state.problems = TextureTypeInference::conflicts(job->inputs.settings.resolvedType(), job->inputs.inference);
                state.problems.insert(state.problems.end(), job->result.plan.choice.problems.begin(), job->result.plan.choice.problems.end());
                if (job->sourceOnly){
                    state.status = TextureCookStatus::Source;
                    state.stale = false;
                }else if (job->result.ok){
                    state.status = TextureCookStatus::Cooked;
                    state.stale = false;
                    state.cacheHit = job->result.cacheHit;
                    state.error.clear();
                    state.plan = job->result.plan;
                    state.record = job->result.record;
                    swap = job->family == getViewFamily();
                }else if (job->result.cancelled || job->cancel || gone){
                    state.status = TextureCookStatus::None;
                }else if (changed){
                    // once more by itself, a little later; then the watcher's report of the
                    // finished file cooks it (sourceChanged)
                    state.status = TextureCookStatus::None;
                    state.error = kChangedWhileRead;
                    reread = !entry.reread;
                    entry.reread = true;
                    if (reread)
                        rereads.push_back({{job->assetPath, (int)job->family}, std::chrono::steady_clock::now() + kRereadDelay});
                }else{
                    state.status = TextureCookStatus::Failed;
                    state.error = job->result.error;
                    state.plan = job->result.plan;
                }
                // a shown texture's cook ended: its swap (started below) counts from now, and a
                // failed, cancelled or vanished cook leaves the raw image as it is; only a re-read
                // keeps it pending (pendingShownReplacements)
                entry.shownRaw = entry.shownRaw && reread;
            }
        }
        if (planned)
            continue;
        job->stepMemo.reset();
        if (job->result.ok && !job->sourceOnly && !job->result.cacheHit)
            Out::info("Cooked %s for %s: %s, %.0f ms", job->assetPath.c_str(), textureFamilyName(job->family),
                      job->result.record.label.c_str(), job->result.record.cookMs);
        // S46 R33: a Pixel Art Cleanup step that did not apply is said once per texture until it changes
        if (job->result.ok && !job->sourceOnly)
            warnPixelCleanupStep(job->assetPath, job->result.plan.analysis, cleanupWarned);
        else if (changed)
            Out::info("Texture %s %s: %s", job->assetPath.c_str(), kChangedWhileRead,
                      reread ? "cooking it again in a moment" : "it cooks when the file watcher reports it again");
        else if (!job->result.ok && !job->result.cancelled && !job->cancel && !gone)
            Out::error("Texture cook of %s for %s failed: %s", job->assetPath.c_str(), textureFamilyName(job->family),
                       job->result.error.c_str());
        // what a CPU reader waiting for it is told (CookedTextures::getCpuReadFailure)
        if (job->cpuRead && job->family == getViewFamily() && !job->result.cancelled && !job->cancel && !gone && !changed){
            CookedTextures::setCpuReadFailure(job->assetPath, job->result.ok ? std::string() :
                "its CPU-readable cook failed (" + job->result.error + "); fix the file, then reimport it (reimport_textures)");
        }
        if (swap)
            startSwap(job->assetPath);
    }
    if (!finished.empty())
        cache.saveSources();
    std::lock_guard<std::mutex> lock(mutex);
    bool idle = running.empty();
    for (const auto& [key, entry] : entries)
        idle = idle && !entry.queued;
    if (idle)
        progressDone = progressTotal = 0;
}

void TextureCookQueue::writeInferredSettings(){
    std::deque<MetaWrite> writes;
    {
        std::lock_guard<std::mutex> lock(mutex);
        writes.swap(metaWrites);
    }
    for (const MetaWrite& write : writes){
        const std::string& assetPath = write.assetPath;
        const std::string& yaml = write.yaml;
        const fs::path absolute = absoluteOf(assetPath);
        // the sidecar S04 made with the GUID; none yet: inferred again next time
        std::error_code ec;
        if (!fs::exists(SetAssetMetaCmd::metaPathOf(absolute), ec))
            continue;
        StoredImport stored;
        std::string error;
        stored.has = readStoredImport(absolute, stored.settings, stored.pixelCleanupRecipe, error);
        // settings stored meanwhile (an edit) are the user's: only a block of no reference, or the
        // superseded inference the plan read, gives way
        const bool replaced = stored.has && !write.replaces.empty() && YAML::Dump(stored.settings.serialize()) == write.replaces;
        if (!error.empty() || (stored.has && !replaced && !TextureTypeInference::isProvisional(stored.settings)))
            continue;
        TextureImportSettings settings;
        if (!TextureImportSettings::parse(YAML::Load(yaml), settings))
            continue;
        if (stored.has && sameButTheReason(stored.settings, settings))
            continue;
        {
            // the write's own listener call sees nothing new
            std::lock_guard<std::mutex> lock(mutex);
            settingsMemo[assetPath] = {true, settings, stored.pixelCleanupRecipe};
        }
        // not a step of the history: the settings a texture always had, written down (R30)
        SetAssetMetaCmd command(project, project->normalizeToProjectRelative(absolute), TextureImportSettings::metaKey,
                                settings.serialize());
        if (!command.execute())
            continue;
        if (replaced){
            // what its cook changes, file by file: a port's goldens move, and this says why
            auto typeOf = [](const TextureImportSettings& s){
                std::string text = textureImportTypeName(s.resolvedType());
                if (s.srgb == std::optional<bool>(false))
                    text += " (linear)";
                return text;
            };
            inferredWrites.corrections.push_back("assets/" + assetPath + ": " + typeOf(stored.settings) + " -> " + typeOf(settings));
            continue;
        }
        inferredWrites.count++;
        const size_t slash = assetPath.rfind('/');
        inferredWrites.folders.insert(slash == std::string::npos ? std::string() : assetPath.substr(0, slash));
    }
}

void TextureCookQueue::reportInferredWrites(){
    const bool corrected = inferredWrites.corrections.size() > inferredWrites.correctionsReported;
    if ((inferredWrites.count == inferredWrites.reported && !corrected) || isBusy())
        return;
    // once the queue settles: one line for the whole scan, not one per texture
    if (inferredWrites.count != inferredWrites.reported){
        const int count = inferredWrites.count - inferredWrites.reported;
        inferredWrites.reported = inferredWrites.count;
        Out::info("%s", inferredWritesMessage(count, inferredWrites.folders).c_str());
    }
    if (corrected){
        const std::vector<std::string> fresh(inferredWrites.corrections.begin() + (std::ptrdiff_t)inferredWrites.correctionsReported,
                                             inferredWrites.corrections.end());
        inferredWrites.correctionsReported = inferredWrites.corrections.size();
        Out::warning("%s", inferredCorrectionsMessage(fresh).c_str());
    }
}

std::string TextureCookQueue::inferredCorrectionsMessage(const std::vector<std::string>& corrections){
    std::string list;
    const size_t shown = std::min<size_t>(corrections.size(), 10);
    for (size_t i = 0; i < shown; i++)
        list += (i ? "; " : "") + corrections[i];
    if (corrections.size() > shown)
        list += "; +" + std::to_string(corrections.size() - shown) + " more (texture_metas_corrected lists them)";
    return "Texture import: " + std::to_string(corrections.size()) + " .meta file(s) held an inferred type the current rule reads "
           "otherwise and were inferred again, so their cooks change: " + list + ". Commit them; set_texture_import_settings "
           "keeps another type.";
}

std::string TextureCookQueue::inferredWritesMessage(int count, const std::set<std::string>& folders){
    std::string where;
    size_t listed = 0;
    for (const std::string& folder : folders){
        if (listed == 3){
            where += ", ...";
            break;
        }
        where += (listed++ ? ", " : "") + (folder.empty() ? std::string("assets") : "assets/" + folder);
    }
    return "Texture import: " + std::to_string(count) + " .meta file(s) gained the import settings inferred from their texture's first use (in " +
           where + "). This happens once per texture: commit these .meta files with your change; reverting them makes the editor infer and write them again.";
}

TextureCookQueue::InferredWrites TextureCookQueue::getInferredWrites() const{
    return inferredWrites;
}

void TextureCookQueue::requireCpuReadable(const std::string& assetPath){
    std::lock_guard<std::mutex> lock(mutex);
    cpuRequests.push_back(assetPath);
}

void TextureCookQueue::requireCpuCopy(const std::string& assetPath){
    std::lock_guard<std::mutex> lock(mutex);
    copyRequests.push_back(assetPath);
}

bool TextureCookQueue::isCubeFaceInOpenScene(const std::string& assetPath) const{
    if (!project)
        return false;
    auto isFace = [&assetPath](const Texture& texture){
        if (texture.getNumFaces() != 6 || texture.getPath(1).empty())
            return false;
        for (size_t f = 0; f < 6; f++)
            if (CookedTextures::normalize(texture.getPath(f)) == assetPath)
                return true;
        return false;
    };
    for (const SceneProject& sceneProject : project->getScenes()){
        if (!sceneProject.scene)
            continue;
        auto skies = sceneProject.scene->getComponentArray<SkyboxComponent>();
        for (size_t i = 0; i < skies->size(); i++)
            if (isFace(skies->getComponentFromIndex(i).texture))
                return true;
        auto probes = sceneProject.scene->getComponentArray<ReflectionProbeComponent>();
        for (size_t i = 0; i < probes->size(); i++)
            if (isFace(probes->getComponentFromIndex(i).texture))
                return true;
    }
    return false;
}

bool TextureCookQueue::isReadOnCpu(const std::string& assetPath) const{
    if (!project)
        return false;
    auto reads = [&assetPath](const Texture& texture){
        return !texture.empty() && CookedTextures::normalize(texture.getPath()) == assetPath;
    };
    for (const SceneProject& sceneProject : project->getScenes()){
        if (!sceneProject.scene)
            continue;
        auto terrains = sceneProject.scene->getComponentArray<TerrainComponent>();
        for (size_t i = 0; i < terrains->size(); i++){
            const TerrainComponent& terrain = terrains->getComponentFromIndex(i);
            if (reads(terrain.heightMap))
                return true;
            for (const TerrainFoliageLayer& layer : terrain.foliageLayers)
                if (reads(layer.densityMap))
                    return true;
        }
    }
    return false;
}

void TextureCookQueue::startRereads(){
    std::vector<std::pair<std::string, int>> due;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (rereads.empty())
            return;
        const auto now = std::chrono::steady_clock::now();
        for (auto it = rereads.begin(); it != rereads.end();){
            if (now < it->second){
                ++it;
                continue;
            }
            due.push_back(it->first);
            it = rereads.erase(it);
        }
    }
    for (const auto& [assetPath, family] : due){
        int priority = Background;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = entries.find({assetPath, family});
            // cooked meanwhile, or queued again by the watcher
            if (it == entries.end() || it->second.state.status != TextureCookStatus::None || it->second.queued || it->second.job)
                continue;
            priority = it->second.priority;
        }
        request(assetPath, (TextureFamily)family, priority);
    }
}

void TextureCookQueue::applyCpuRequests(){
    std::vector<std::string> requests;
    {
        std::lock_guard<std::mutex> lock(mutex);
        requests.swap(cpuRequests);
    }
    std::set<std::string> done;
    for (const std::string& assetPath : requests){
        if (!done.insert(assetPath).second)
            continue;
        if (!isCookableTexture(assetPath) || isEditorDerived(assetPath)){
            CookedTextures::setCpuReadFailure(assetPath, "the editor does not cook it (it is made from another file); "
                                                         "use an 8-bit, 16-bit or float image of its own");
            continue;
        }
        const TextureFamily view = getViewFamily();
        {
            std::lock_guard<std::mutex> lock(mutex);
            cpuRecooks.insert(assetPath);
        }
        // in memory (a cook on its way is cancelled): what renders it reloads raw now, then the
        // CPU-readable cook swaps in
        invalidate(assetPath);
        request(assetPath, view, Loaded);
        Out::info("Cooking %s again CPU-readable: a terrain or a detail layer reads its pixels", assetPath.c_str());
    }

    std::vector<std::string> copies;
    {
        std::lock_guard<std::mutex> lock(mutex);
        copies.swap(copyRequests);
    }
    done.clear();
    for (const std::string& assetPath : copies){
        if (!done.insert(assetPath).second || !isCookableTexture(assetPath) || isEditorDerived(assetPath))
            continue;
        {
            std::lock_guard<std::mutex> lock(mutex);
            copyRecooks.insert(assetPath);
        }
        // what renders it reloads raw now (IBL reads those pixels), then the cook with its copy swaps in
        invalidate(assetPath);
        request(assetPath, getViewFamily(), Loaded);
    }
}

void TextureCookQueue::startSwap(const std::string& assetPath){
    const fs::path absolute = absoluteOf(assetPath);
    std::vector<std::pair<std::string, TextureSource>> sources;
    for (const std::string& id : TextureDataPool::findIdsUsingFile(absolute.string())){
        TextureSource source;
        if (TextureDataPool::getSource(id, source))
            sources.emplace_back(id, source);
    }
    if (sources.empty())
        return;
    auto swap = std::make_shared<SwapIn>();
    swap->assetPath = assetPath;
    jobs::SubmitOptions options;
    options.lane = jobs::Lane::Background;
    options.name = "texture-swap";
    swap->task = jobs::submit([sources](){
        std::vector<std::pair<std::string, std::shared_ptr<std::array<TextureData, 6>>>> decoded;
        for (const auto& [id, source] : sources)
            decoded.emplace_back(id, std::make_shared<std::array<TextureData, 6>>(TextureDataPool::decode(id, source)));
        return decoded;
    }, options);
    std::lock_guard<std::mutex> lock(mutex);
    swaps.push_back(swap);
}

void TextureCookQueue::collectSwaps(){
    std::vector<std::shared_ptr<SwapIn>> done;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto it = swaps.begin(); it != swaps.end();){
            if ((*it)->task.isReady()){
                done.push_back(*it);
                it = swaps.erase(it);
            }else{
                ++it;
            }
        }
    }
    bool changed = false;
    for (const std::shared_ptr<SwapIn>& swap : done){
        try{
            for (const auto& [id, data] : swap->task.get()){
                TextureDataPool::replace(id, data);
                TexturePool::invalidate(id);
                TextureDataPool::noteLoadReplacedImage();
                changed = true;
            }
        }catch (const std::exception& e){
            // the texture keeps what it shows
            Out::warning("Could not reload %s: %s", swap->assetPath.c_str(), e.what());
        }
    }
    if (changed)
        for (SceneProject* sceneProject : project->getScenesAndPrefabStages())
            sceneProject->needUpdateRender = true;
}

bool TextureCookQueue::waitFor(const std::vector<std::string>& assetPaths, const std::vector<TextureFamily>& families, double timeoutSeconds){
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(std::max(0.0, timeoutSeconds));
    for (const std::string& path : assetPaths)
        for (TextureFamily family : families)
            request(path, family, Selected);
    while (true){
        update();
        jobs::drainMainQueue();
        bool pending = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (const std::string& path : assetPaths){
                for (TextureFamily family : families){
                    auto it = entries.find({path, (int)family});
                    if (it != entries.end() && (it->second.queued || it->second.job))
                        pending = true;
                }
            }
            for (const auto& reread : rereads)
                for (const std::string& path : assetPaths)
                    pending = pending || reread.first.first == path;
        }
        if (!pending)
            return true;
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

std::vector<TextureFamily> TextureCookQueue::familiesForExport(const std::vector<std::string>& platforms, bool androidEtc2Fallback){
    std::vector<TextureFamily> families;
    auto add = [&](TextureFamily family){
        if (std::find(families.begin(), families.end(), family) == families.end())
            families.push_back(family);
    };
    for (const std::string& platform : platforms){
        if (platform == "windows" || platform == "linux" || platform == "macos")
            add(TextureFamily::Desktop);
        else if (platform == "ios")
            add(TextureFamily::Mobile);
        else if (platform == "android"){
            add(TextureFamily::Mobile);
            if (androidEtc2Fallback)
                add(TextureFamily::AndroidEtc2);
        }else if (platform == "web")
            add(TextureFamily::Web);
    }
    return families;
}

// ---- batch

void TextureBatchCook::run(TextureCookCache& cache, const TextureProjectSettings& project,
                           const std::map<std::string, TextureCookInputs>& inputs, std::vector<TextureBatchItem>& items,
                           int threads, uint64_t memoryBudget, const std::function<void(int, int, const std::string&)>& progress,
                           const std::function<bool()>& cancelled){
    if (items.empty())
        return;
    if (threads <= 0)
        threads = std::max(1, jobs::hasSystem() ? jobs::system().getWorkerCount() : (int)std::thread::hardware_concurrency());
    threads = std::min<int>(threads, (int)items.size());
    std::mutex batchMutex;
    std::condition_variable memoryFreed;
    uint64_t inUse = 0;
    size_t next = 0;
    int done = 0;
    auto isCancelled = [&](){ return cancelled && cancelled(); };
    // S46 R33: a texture's families share one Pixel Art Cleanup run, kept until its last family is done
    struct SharedStep {
        std::shared_ptr<TextureCookStep::Memo> memo;
        int left = 0;
    };
    std::map<std::string, SharedStep> sharedSteps;
    for (const TextureBatchItem& item : items){
        auto found = inputs.find(item.assetPath);
        if (found != inputs.end() && !found->second.pixelCleanupRecipe.empty())
            sharedSteps[item.assetPath].left++;
    }
    for (auto& [path, shared] : sharedSteps)
        shared.memo = std::make_shared<TextureCookStep::Memo>();

    auto worker = [&](){
        while (true){
            size_t index;
            {
                std::lock_guard<std::mutex> lock(batchMutex);
                if (next >= items.size())
                    return;
                index = next++;
            }
            TextureBatchItem& item = items[index];
            auto found = inputs.find(item.assetPath);
            if (found == inputs.end()){
                item.result.error = "no inputs gathered for " + item.assetPath;
            }else if (found->second.inference.sourceOnly){
                item.sourceOnly = true;
                item.result.ok = true;
            }else if (isCancelled()){
                item.result.cancelled = true;
                item.result.error = "cancelled";
            }else{
                TextureCookRequest request = makeTextureCookRequest(found->second, project, item.family);
                {
                    std::lock_guard<std::mutex> lock(batchMutex);
                    auto shared = sharedSteps.find(item.assetPath);
                    if (shared != sharedSteps.end())
                        request.step.memo = shared->second.memo;
                }
                TextureCookPlan plan;
                std::string error;
                if (!TextureCooker::plan(cache, request, plan, error)){
                    item.result.error = error;
                    item.result.plan = plan;
                }else if (cache.has(plan.key) && cache.load(plan.key, item.result.record)){
                    item.result.record.sourceBytes = plan.analysis.bytes;
                    item.result.ok = true;
                    item.result.cacheHit = true;
                    item.result.plan = plan;
                }else{
                    const uint64_t need = TextureCooker::workingBytes(plan.analysis, plan.resolved);
                    {
                        std::unique_lock<std::mutex> lock(batchMutex);
                        memoryFreed.wait(lock, [&](){ return inUse == 0 || inUse + need <= memoryBudget || isCancelled(); });
                        inUse += need;
                    }
                    item.result = TextureCooker::cook(cache, request, cancelled ? cancelled : std::function<bool()>([](){ return false; }));
                    {
                        std::lock_guard<std::mutex> lock(batchMutex);
                        inUse -= std::min(inUse, need);
                    }
                    memoryFreed.notify_all();
                }
            }
            std::lock_guard<std::mutex> lock(batchMutex);
            auto shared = sharedSteps.find(item.assetPath);
            if (shared != sharedSteps.end() && --shared->second.left == 0)
                shared->second.memo.reset();
            done++;
            if (progress)
                progress(done, (int)items.size(), item.assetPath);
        }
    };
    std::vector<std::thread> pool;
    for (int t = 1; t < threads; t++)
        pool.emplace_back(worker);
    worker();
    for (std::thread& thread : pool)
        thread.join();
    cache.saveSources();
    // S46 R33: every family says the same, so one line per texture
    std::set<std::string> warned;
    for (const TextureBatchItem& item : items){
        if (item.result.ok && !item.sourceOnly)
            warnPixelCleanupStep(item.assetPath, item.result.plan.analysis, warned);
    }
}

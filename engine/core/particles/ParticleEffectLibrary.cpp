// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ParticleEffectLibrary.h"

#include "Log.h"
#include "io/Data.h"
#include "particles/AnalyticParticles.h"
#include "particles/ParticleEffectCodec.h"

#include <algorithm>
#include <map>

using namespace jasperengine;

namespace jasperengine::particles {

namespace {

    struct Library {
        std::map<std::string, EffectAsset> assets;
        uint64_t nextVersion = 1;
    };

    Library& library(){
        static Library* instance = new Library();
        return *instance;
    }

    void readInto(const std::string& path, EffectAsset& asset){
        asset.document.reset();
        asset.diagnostics.clear();
        asset.version = library().nextVersion++;
        Data data;
        if (data.open(path.c_str()) != FileErrors::FILEDATA_OK){
            asset.diagnostics.push_back({Diagnostic::Severity::Error, "$", "cannot read " + path});
            Log::error("[Particles] Cannot read the effect %s", path.c_str());
            return;
        }
        ParticleEffectDocument document;
        if (!ParticleEffectCodec::read(data.readString(), document, asset.diagnostics)){
            Log::error("[Particles] %s: %s", path.c_str(), ParticleEffectCodec::format(asset.diagnostics).c_str());
            return;
        }
        asset.document = std::make_shared<const ParticleEffectDocument>(std::move(document));
    }

}

const EffectAsset& ParticleEffectLibrary::get(const std::string& path){
    Library& lib = library();
    auto it = lib.assets.find(path);
    if (it != lib.assets.end())
        return it->second;
    EffectAsset& asset = lib.assets[path];
    readInto(path, asset);
    return asset;
}

void ParticleEffectLibrary::reload(const std::string& path){
    readInto(path, library().assets[path]);
}

void ParticleEffectLibrary::set(const std::string& path, const ParticleEffectDocument& document){
    Library& lib = library();
    EffectAsset& asset = lib.assets[path];
    asset.document = std::make_shared<const ParticleEffectDocument>(document);
    asset.diagnostics.clear();
    ParticleEffectCodec::validate(document, asset.diagnostics);
    asset.version = lib.nextVersion++;
}

void ParticleEffectLibrary::clear(){
    library().assets.clear();
    library().nextVersion++;
}

uint64_t ParticleEffectLibrary::generation(){
    return library().nextVersion;
}

uint64_t ParticleEffectLibrary::version(const std::string& path){
    const Library& lib = library();
    auto it = lib.assets.find(path);
    return it != lib.assets.end() ? it->second.version : 0;
}

std::vector<Diagnostic> ParticleEffectLibrary::fallbackDiagnostics(const std::string& path, const ParticleEffectDocument& document){
    std::vector<Diagnostic> out;
    std::vector<std::string> chain;
    if (!path.empty())
        chain.push_back(path);
    const ParticleEffectDocument* current = &document;
    std::string currentName = path.empty() ? std::string("this effect") : path;
    while (current && current->whenLimited == WhenLimited::UseFallback && !current->fallbackEffect.empty()){
        const std::string next = current->fallbackEffect;
        if (std::find(chain.begin(), chain.end(), next) != chain.end()){
            std::string route;
            for (const std::string& step : chain) route += step + " -> ";
            Diagnostic cycle{Diagnostic::Severity::Error, "fallbackEffect", "the fallback chain comes back: " + route + next};
            cycle.code = "fallback_cycle";
            cycle.fix = "set fallbackEffect of " + currentName + " to an effect that does not lead back, or its whenLimited to skip";
            out.push_back(std::move(cycle));
            break;
        }
        const EffectAsset& asset = get(next);
        if (!asset.document){
            Diagnostic missing{Diagnostic::Severity::Warning, "fallbackEffect",
                               "the Fallback Effect " + next + (current == &document ? std::string() : " (of " + currentName + ")") +
                               " cannot be read: a start past Max Instances is skipped"};
            missing.code = "fallback_missing";
            missing.fix = "set fallbackEffect of " + currentName + " to an existing .particles";
            out.push_back(std::move(missing));
            break;
        }
        // one that reads but would not compile (its errors, or Analytic's refusals) plays nothing
        std::vector<Diagnostic> problems;
        ParticleEffectCodec::validate(*asset.document, problems);
        if (asset.document->simulationMode == SimulationMode::Analytic) AnalyticParticles::validate(*asset.document, problems);
        if (ParticleEffectCodec::hasErrors(problems)){
            Diagnostic broken{Diagnostic::Severity::Warning, "fallbackEffect",
                              "the Fallback Effect " + next + " does not compile (" + ParticleEffectCodec::format(problems) + "): a start past Max Instances is skipped"};
            broken.code = "fallback_missing";
            broken.fix = "fix " + next + ", or set fallbackEffect of " + currentName + " to another .particles";
            out.push_back(std::move(broken));
            break;
        }
        chain.push_back(next);
        currentName = next;
        current = asset.document.get();
    }
    return out;
}

}  // namespace jasperengine::particles

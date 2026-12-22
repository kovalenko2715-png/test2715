// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "RenderCost.h"
#include "DrawSource.h"
#include "RenderStats.h"
#include "Scene.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace jasperengine {

namespace drawsource {
    bool recording = false;
    DrawSource current;
}

RenderPassKind renderPassKind(const char* label){
    if (!label)
        return RenderPassKind::Other;
    if (std::strcmp(label, "camera") == 0 || std::strcmp(label, "camera layer") == 0)
        return RenderPassKind::Main;
    if (std::strcmp(label, "shadow") == 0 || std::strcmp(label, "shadow static") == 0 ||
        std::strcmp(label, "point shadow") == 0 || std::strcmp(label, "point shadow static") == 0)
        return RenderPassKind::Shadow;
    if (std::strcmp(label, "depth pre-pass") == 0 || std::strcmp(label, "gbuffer") == 0)
        return RenderPassKind::Depth;
    return RenderPassKind::Other;
}

const char* renderCostMetricKey(RenderCostMetric metric){
    switch (metric){
        case RenderCostMetric::Triangles: return "triangles";
        case RenderCostMetric::ShadowDraws: return "shadow_draws";
        case RenderCostMetric::Draws: break;
    }
    return "draws";
}

const char* renderCostMetricLabel(RenderCostMetric metric){
    switch (metric){
        case RenderCostMetric::Triangles: return "Triangles";
        case RenderCostMetric::ShadowDraws: return "Shadow Draws";
        case RenderCostMetric::Draws: break;
    }
    return "Draw Calls";
}

bool renderCostMetricFromKey(const char* key, RenderCostMetric& metric){
    for (RenderCostMetric candidate : {RenderCostMetric::Draws, RenderCostMetric::Triangles, RenderCostMetric::ShadowDraws}){
        if (key && std::strcmp(key, renderCostMetricKey(candidate)) == 0){
            metric = candidate;
            return true;
        }
    }
    return false;
}

double renderCostValue(const RenderCostRow& row, RenderCostMetric metric){
    switch (metric){
        case RenderCostMetric::Triangles: return (double)row.triangles;
        case RenderCostMetric::ShadowDraws: return (double)row.shadowDraws;
        case RenderCostMetric::Draws: break;
    }
    return (double)(row.draws + row.depthDraws);
}

void renderCostColor(float t, float rgb[3]){
    static const float stops[4][3] = {
        {0.02f, 0.08f, 0.80f},
        {0.02f, 0.60f, 0.04f},
        {0.90f, 0.70f, 0.01f},
        {0.90f, 0.02f, 0.01f},
    };
    const float x = std::clamp(t, 0.0f, 1.0f) * 3.0f;
    const int i = std::min(2, (int)x);
    const float f = x - (float)i;
    for (int c = 0; c < 3; c++)
        rgb[c] = stops[i][c] + (stops[i + 1][c] - stops[i][c]) * f;
}

namespace RenderCost {

RenderCostFrame build(const PassList& list){
    RenderCostFrame frame;
    frame.frame = list.frame;
    frame.drawList = !list.draws.empty();
    struct Key {
        const void* scene;
        Entity entity;
        bool batch;
        bool operator==(const Key& other) const { return scene == other.scene && entity == other.entity && batch == other.batch; }
    };
    struct KeyHash {
        size_t operator()(const Key& key) const {
            return std::hash<const void*>()(key.scene) ^ ((size_t)key.entity * 0x9E3779B97F4A7C15ull) ^ (key.batch ? 0x5bd1e995u : 0u);
        }
    };
    std::unordered_map<Key, size_t, KeyHash> rowOf;
    auto charge = [](RenderCostRow& row, RenderPassKind kind, uint64_t triangles, bool batched){
        switch (kind){
            case RenderPassKind::Shadow: row.shadowDraws++; break;
            case RenderPassKind::Depth: row.depthDraws++; break;
            default: row.draws++; break;
        }
        row.triangles += triangles;
        if (batched)
            row.batchedDraws++;
    };
    for (const PassRecord& pass : list.passes){
        if (!pass.executed)
            continue;
        const RenderPassKind kind = renderPassKind(pass.label);
        frame.draws += pass.draws;
        frame.triangles += pass.triangles;
        // what the draw list did not keep (recorded before it was on) stays unattributed
        uint32_t listedDraws = 0;
        uint64_t listedTriangles = 0;
        for (uint32_t d = 0; d < pass.numDraws && pass.firstDraw + d < list.draws.size(); d++){
            const DrawRecord& draw = list.draws[pass.firstDraw + d];
            listedDraws++;
            listedTriangles += draw.triangles;
            // a Dynamic Batching draw, or automatic GPU instancing of several objects
            const uint16_t merged = std::max(draw.batchItems, draw.instanceItems);
            const bool batched = merged > 1;
            if (draw.entity == NULL_ENTITY){
                charge(frame.unattributed, kind, draw.triangles, batched);
                continue;
            }
            const Key key{draw.scene, draw.entity, batched};
            auto found = rowOf.find(key);
            if (found == rowOf.end()){
                found = rowOf.emplace(key, frame.rows.size()).first;
                RenderCostRow row;
                row.scene = draw.scene;
                row.entity = draw.entity;
                row.batch = batched;
                frame.rows.push_back(row);
            }
            RenderCostRow& row = frame.rows[found->second];
            charge(row, kind, draw.triangles, batched);
            if (batched)
                row.objects = std::max<uint32_t>(row.objects, merged);
        }
        for (uint32_t d = listedDraws; d < pass.draws; d++)
            charge(frame.unattributed, kind, 0, false);
        if (pass.triangles > listedTriangles)
            frame.unattributed.triangles += pass.triangles - listedTriangles;
    }
    return frame;
}

std::string modelPathOf(Scene* scene, Entity entity){
    Entity current = entity;
    for (int depth = 0; scene && depth < 32 && current != NULL_ENTITY; depth++){
        if (const ModelComponent* model = scene->findComponent<ModelComponent>(current))
            return model->filename.path;
        const Transform* transform = scene->findComponent<Transform>(current);
        current = transform ? transform->parent : NULL_ENTITY;
    }
    return std::string();
}

void sort(std::vector<RenderCostRow>& rows, RenderCostMetric metric){
    std::stable_sort(rows.begin(), rows.end(), [metric](const RenderCostRow& a, const RenderCostRow& b){
        const double va = renderCostValue(a, metric);
        const double vb = renderCostValue(b, metric);
        if (va != vb)
            return va > vb;
        return a.allDraws() > b.allDraws();
    });
}

}

}

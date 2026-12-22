// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VisibleList.h"

#include "component/CameraComponent.h"
#include "jobs/JobSystem.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>

using namespace jasperengine;

bool VisibleList::isInside(const VisibleFrustum& frustum, const AABB& box){
    if (box.isNull() || box.isInfinite())
        return false;

    const Vector3 centre = box.getCenter();
    const Vector3 halfSize = box.getHalfSize();
    for (int plane = 0; plane < 6; ++plane){
        if (plane == FRUSTUM_PLANE_FAR && frustum.farClip == 0)
            continue;
        if (frustum.planes[plane].getSide(centre, halfSize) == Plane::Side::NEGATIVE_SIDE)
            return false;
    }
    return true;
}

VisibleResult VisibleList::cull(const VisibleFrustum& frustum, const VisibleCandidate& candidate){
    VisibleResult result;
    if (candidate.cullBounds){
        if (!isInside(frustum, candidate.worldBounds))
            return result;
        result.distance2 = candidate.worldBounds.squaredDistance(frustum.eye);
        if (std::isfinite(candidate.maxDistance) && result.distance2 > candidate.maxDistance * candidate.maxDistance)
            return result;
    }else if (!candidate.worldBounds.isNull() && !candidate.worldBounds.isInfinite()){
        result.distance2 = candidate.worldBounds.squaredDistance(frustum.eye);
    }

    uint32_t mask = candidate.submeshMask;
    if (candidate.numSubmeshes < 32)
        mask &= (candidate.numSubmeshes == 0) ? 0u : ((1u << candidate.numSubmeshes) - 1u);
    // the submeshes one by one, when the mesh has more than one with bounds of their own
    if (candidate.cullBounds && candidate.submeshBounds && candidate.model && candidate.numSubmeshes > 1){
        for (uint32_t s = 0; s < candidate.numSubmeshes && s < 32; s++){
            if (!(mask & (1u << s)))
                continue;
            const AABB& local = *candidate.submeshBounds[s];
            if (local.isNull() || local.isInfinite())
                continue;
            AABB world = local;
            world.transform(*candidate.model);
            if (!isInside(frustum, world))
                mask &= ~(1u << s);
        }
    }
    result.submeshMask = mask;
    return result;
}

void VisibleList::cull(const VisibleFrustum& frustum, const VisibleCandidate* candidates, size_t count,
                       VisibleResult* results, bool parallel){
    // a body of ~0.2-1 µs: claimed 64 at a time
    if (parallel && count >= 128){
        jobs::ParallelForOptions options;
        options.grain = 64;
        jobs::parallelFor(count, [&](size_t i){
            results[i] = cull(frustum, candidates[i]);
        }, options);
        return;
    }
    for (size_t i = 0; i < count; i++)
        results[i] = cull(frustum, candidates[i]);
}

void VisibleList::groupBatches(const int* priorities, const uint64_t* keys, size_t count, std::vector<uint32_t>& order){
    order.resize(count);
    size_t begin = 0;
    while (begin < count){
        size_t end = begin;
        size_t keyed = 0;
        do {
            keyed += keys[end] != 0;
            end++;
        } while (end < count && priorities[end] == priorities[begin]);
        if (keyed < 2){
            std::iota(order.data() + begin, order.data() + end, (uint32_t)begin);
            begin = end;
            continue;
        }

        // Reuse the tail of the caller's vector for the previous draw in each batch and
        // a half-full table mapping the already mixed keys to groups in first-seen order.
        const size_t slots = std::bit_ceil(2 * keyed);
        order.resize(count + (end - begin) + slots, UINT32_MAX);
        uint32_t* previous = order.data() + count;
        uint32_t* table = previous + (end - begin);
        size_t groupsEnd = begin;
        for (size_t i = begin; i < end; i++){
            const uint64_t key = keys[i];
            if (key != 0){
                size_t slot = (key ^ (key >> 32)) & (slots - 1);
                while (table[slot] != UINT32_MAX && keys[order[table[slot]]] != key)
                    slot = (slot + 1) & (slots - 1);
                if (table[slot] != UINT32_MAX){
                    uint32_t& last = order[table[slot]];
                    previous[i - begin] = last;
                    last = (uint32_t)i;
                    continue;
                }
                table[slot] = (uint32_t)groupsEnd;
            }
            order[groupsEnd++] = (uint32_t)i;
        }

        // Expand from the back so the output never overwrites an unread group.
        size_t out = end;
        while (groupsEnd > begin){
            uint32_t draw = order[--groupsEnd];
            do {
                order[--out] = draw;
                draw = previous[draw - begin];
            } while (draw != UINT32_MAX);
        }
        order.resize(count);
        begin = end;
    }
}

uint32_t VisibleList::mixKey(uint32_t key, uint64_t value){
    // FNV-1a over the value's bytes, folded
    uint64_t h = 1469598103934665603ull ^ key;
    for (int b = 0; b < 8; b++){
        h ^= (value >> (b * 8)) & 0xFFu;
        h *= 1099511628211ull;
    }
    return (uint32_t)(h ^ (h >> 32));
}

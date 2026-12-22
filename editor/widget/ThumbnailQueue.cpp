// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ThumbnailQueue.h"

#include <algorithm>
#include <chrono>
#include <tuple>

using namespace jasperengine;
using namespace jasperengine::editor;

ThumbnailQueue::ThumbnailQueue(ThumbnailRenderer r, std::function<double()> clockMs) : renderer(std::move(r)), clock(std::move(clockMs)) {
    if (!clock) {
        clock = [] {
            using namespace std::chrono;
            return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
        };
    }
}

ThumbnailQueue::~ThumbnailQueue() {
    clear();
    if (renderer.release) {
        for (const ThumbnailImage& image : retired) renderer.release(image);
    }
    retired.clear();
}

void ThumbnailQueue::retire(ThumbnailImage& image) {
    if (image.texture || !image.rgba.empty()) retired.push_back(std::move(image));
    image = ThumbnailImage();
}

void ThumbnailQueue::dropRender(Entry& entry, const std::string& key) {
    if (!entry.rendering) return;
    if (entry.started && renderer.cancel) renderer.cancel(key, entry.wanted);
    entry.rendering = false;
    entry.started = false;
    counters.cancellations++;
}

ThumbnailLookup ThumbnailQueue::request(const std::string& key, const std::string& version, ThumbnailPriority priority) {
    Entry& e = entries[key];
    // the highest priority it was asked with this frame
    if (e.lastUsed != frame || priority < e.priority) e.priority = priority;
    e.lastUsed = frame;
    const bool current = e.hasImage && e.version == version;
    if (current) {
        // back to the version shown: a render of another one is not wanted any more
        if (e.rendering && e.wanted != version) dropRender(e, key);
        e.wanted = version;
    } else if (e.wanted != version || (!e.rendering && !e.failed)) {
        if (e.rendering) dropRender(e, key);
        e.wanted = version;
        e.failed = false;
        e.error.clear();
        e.rendering = true;
        e.started = false;
        e.order = nextOrder++;
    }
    ThumbnailLookup out;
    out.image = e.hasImage ? &e.image : nullptr;
    out.stale = e.hasImage && e.version != version;
    out.pending = e.rendering;
    out.failed = e.failed;
    out.error = e.error;
    return out;
}

void ThumbnailQueue::cancel(const std::string& key) {
    auto it = entries.find(key);
    if (it == entries.end()) return;
    dropRender(it->second, key);
    refreshCounts();
}

void ThumbnailQueue::invalidate(const std::string& key) {
    auto it = entries.find(key);
    if (it == entries.end()) return;
    dropRender(it->second, key);
    retire(it->second.image);
    entries.erase(it);
    refreshCounts();
}

void ThumbnailQueue::clear() {
    for (auto& [key, e] : entries) {
        dropRender(e, key);
        retire(e.image);
    }
    entries.clear();
    refreshCounts();
}

ThumbnailQueue::Entry* ThumbnailQueue::pick(const std::vector<std::string>& passed, std::string& key) {
    Entry* best = nullptr;
    for (auto& [k, e] : entries) {
        if (!e.rendering) continue;
        if (std::find(passed.begin(), passed.end(), k) != passed.end()) continue;
        if (!best || std::make_tuple((int)e.priority, e.order) < std::make_tuple((int)best->priority, best->order)) {
            best = &e;
            key = k;
        }
    }
    return best;
}

void ThumbnailQueue::evict() {
    size_t total = 0;
    for (const auto& [k, e] : entries) {
        if (e.hasImage) total += e.image.cost();
    }
    while (total > memoryCap) {
        // the least recently requested, never one requested this frame or the last (it may be on screen)
        auto victim = entries.end();
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            const Entry& e = it->second;
            if (!e.hasImage || e.lastUsed + 1 >= frame) continue;
            if (victim == entries.end() || e.lastUsed < victim->second.lastUsed) victim = it;
        }
        if (victim == entries.end()) break;
        Entry& e = victim->second;
        total -= e.image.cost();
        retire(e.image);
        e.hasImage = false;
        e.version.clear();
        counters.evictions++;
        if (!e.rendering) entries.erase(victim);
    }
}

void ThumbnailQueue::refreshCounts() {
    counters.waiting = 0;
    counters.ready = 0;
    counters.bytes = 0;
    for (const auto& [k, e] : entries) {
        if (e.rendering) counters.waiting++;
        if (e.hasImage) {
            counters.ready++;
            counters.bytes += e.image.cost();
        }
    }
}

void ThumbnailQueue::runFrame(double budgetMs) {
    // what last frame retired: no draw refers to it now
    if (renderer.release) {
        for (const ThumbnailImage& image : retired) renderer.release(image);
    }
    retired.clear();
    // renders whose key was not requested this frame or the last: it left the view
    for (auto& [key, e] : entries) {
        if (e.rendering && e.lastUsed + 1 < frame) dropRender(e, key);
    }

    const double start = clock();
    double spent = 0.0;
    bool ran = false;
    // a render that returned Pending waits for the next frame
    std::vector<std::string> passed;
    while (true) {
        std::string key;
        Entry* e = pick(passed, key);
        if (!e) break;
        const double left = budgetMs - spent;
        if (ran && (left <= 0.0 || counters.meanStepMs > left)) break;
        e->started = true;
        const double stepStart = clock();
        ThumbnailStep step;
        if (renderer.render) {
            step = renderer.render(key, e->wanted, std::max(0.0, left));
        } else {
            step.state = ThumbnailStepState::Failed;
            step.error = "No renderer";
        }
        const double stepMs = clock() - stepStart;
        ran = true;
        counters.steps++;
        stepMsTotal += stepMs;
        counters.meanStepMs = stepMsTotal / (double)counters.steps;
        switch (step.state) {
            case ThumbnailStepState::Pending:
                passed.push_back(key);
                break;
            case ThumbnailStepState::Failed:
                e->rendering = false;
                e->started = false;
                e->failed = true;
                e->error = step.error;
                break;
            case ThumbnailStepState::Done: {
                ThumbnailImage image = std::move(step.image);
                if (!image.texture && !image.rgba.empty() && renderer.upload) {
                    image.texture = renderer.upload(image.rgba, image.width, image.height);
                    if (!image.texture) {
                        e->rendering = false;
                        e->started = false;
                        e->failed = true;
                        e->error = "The thumbnail could not be uploaded";
                        break;
                    }
                    image.rgba.clear();
                    image.rgba.shrink_to_fit();
                }
                // the stale image the tile showed meanwhile goes after this frame
                retire(e->image);
                e->image = std::move(image);
                e->hasImage = true;
                e->version = e->wanted;
                e->rendering = false;
                e->started = false;
                e->failed = false;
                e->error.clear();
                break;
            }
        }
        spent = clock() - start;
    }
    counters.lastFrameMs = spent;
    evict();
    frame++;
    refreshCounts();
}

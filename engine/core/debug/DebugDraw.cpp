// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "debug/DebugDraw.h"

#include "Engine.h"
#include "log/Logger.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/LineRendererComponent.h"
#include "component/Transform.h"
#include "object/LineRenderer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

using namespace jasperengine;

// the ring's budget (docs/specs/script-debugging.md R32): CAPACITY shapes in at most 320 KB
static_assert(sizeof(DebugShape) * DebugDraw::CAPACITY <= 320 * 1024, "Debug Draw's ring outgrew its budget");

namespace {

    std::atomic<bool> debugDrawActive{false};
    std::atomic<bool> debugDrawVisible{true};
    uint64_t debugDrawSteps = 0;
    uint64_t debugDrawFrames = 0;
    bool debugDrawInStep = false;

    // scenes holding a DebugDrawState (main thread). Leaked: the first shape of a game's global
    // Scene makes it, and that scene's ~DebugDrawState leaves it in the exit handlers
    std::vector<Scene*>& debugDrawScenes() {
        static auto* scenes = new std::vector<Scene*>();
        return *scenes;
    }

    struct DebugDrawSourceTable {
        std::vector<std::string> names{std::string()};
        // looked up by string_view (heterogeneous): a known chunk name allocates nothing
        std::map<std::string, uint16_t, std::less<>> ids;
    };
    DebugDrawSourceTable& debugDrawSources() {
        static DebugDrawSourceTable table;
        return table;
    }

    // a fixed priority far above any authored one: the on-top lines draw after every transparent renderer
    constexpr int DEBUG_DRAW_ON_TOP_PRIORITY = 1000000;
    constexpr int DEBUG_DRAW_SPHERE_SEGMENTS = 24;

    // ---- the stroke font: printable ASCII on a 4 x 6 grid (x 0..4, y 0..6 up from the baseline),
    // each glyph polylines of two-digit points ("xy"), '|' between polylines; lowercase draws its
    // capital smaller
    const char* const DEBUG_DRAW_GLYPHS[95] = {
        "",                                                   // ' '
        "20 21|23 26",                                        // !
        "15 16|35 36",                                        // "
        "11 15|31 35|02 42|04 44",                            // #
        "45 36 16 05 04 13 33 42 41 30 10 01|26 20",          // $
        "00 46|05 06 16 15 05|30 31 41 40 30",                // %
        "40 04 05 16 26 25 03 01 10 20 42",                   // &
        "25 26",                                              // '
        "36 25 21 30",                                        // (
        "16 25 21 10",                                        // )
        "12 34|14 32|21 25",                                  // *
        "13 33|22 24",                                        // +
        "21 20 10",                                           // ,
        "13 33",                                              // -
        "20 21",                                              // .
        "00 46",                                              // /
        "10 01 05 16 36 45 41 30 10|41 05",                   // 0
        "15 26 20|10 30",                                     // 1
        "05 16 36 45 44 00 40",                               // 2
        "05 16 36 45 44 33 13|33 42 41 30 10 01",             // 3
        "30 36 02 42",                                        // 4
        "46 06 04 34 43 41 30 00",                            // 5
        "45 36 16 05 01 10 30 41 42 33 03",                   // 6
        "06 46 20",                                           // 7
        "13 04 05 16 36 45 44 33 13 02 01 10 30 41 42 33",    // 8
        "01 10 30 41 45 36 16 05 04 13 43",                   // 9
        "21 22|24 25",                                        // :
        "24 25|22 21 10",                                     // ;
        "45 03 41",                                           // <
        "02 42|04 44",                                        // =
        "05 43 01",                                           // >
        "05 16 36 45 44 23 22|20 21",                         // ?
        "42 22 24 44 41 30 10 01 05 16 36 45",                // @
        "00 04 26 44 40|03 43",                               // A
        "00 06 36 45 44 33 03|33 42 41 30 00",                // B
        "45 36 16 05 01 10 30 41",                            // C
        "00 06 26 44 42 20 00",                               // D
        "46 06 00 40|03 33",                                  // E
        "46 06 00|03 33",                                     // F
        "45 36 16 05 01 10 30 41 43 23",                      // G
        "00 06|40 46|03 43",                                  // H
        "10 30|20 26|16 36",                                  // I
        "46 41 30 10 01",                                     // J
        "00 06|46 03 40",                                     // K
        "06 00 40",                                           // L
        "00 06 23 46 40",                                     // M
        "00 06 40 46",                                        // N
        "10 01 05 16 36 45 41 30 10",                         // O
        "00 06 36 45 44 33 03",                               // P
        "10 01 05 16 36 45 41 30 10|22 40",                   // Q
        "00 06 36 45 44 33 03|23 40",                         // R
        "45 36 16 05 04 13 33 42 41 30 10 01",                // S
        "06 46|26 20",                                        // T
        "06 01 10 30 41 46",                                  // U
        "06 20 46",                                           // V
        "06 10 23 30 46",                                     // W
        "00 46|06 40",                                        // X
        "06 23 46|23 20",                                     // Y
        "06 46 00 40",                                        // Z
        "36 16 10 30",                                        // [
        "06 40",                                              // backslash
        "16 36 30 10",                                        // ]
        "14 26 34",                                           // ^
        "00 40",                                              // _
        "16 25",                                              // `
        "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",  // a-z: capitals
        "36 26 24 13 22 20 30",                               // {
        "20 26",                                              // |
        "16 26 24 33 22 20 10",                               // }
        "03 14 32 43",                                        // ~
    };

    const char* debugDrawGlyph(unsigned char c, bool& small) {
        small = false;
        if (c >= 'a' && c <= 'z') {
            small = true;
            c = static_cast<unsigned char>(c - 'a' + 'A');
        }
        if (c < 32 || c > 126) c = '?';
        return DEBUG_DRAW_GLYPHS[c - 32];
    }

    Scene* debugDrawScene(Scene* scene) {
        return scene ? scene : Engine::getMainScene();
    }

    DebugShape makeDebugShape(DebugShapeKind kind, const DebugDrawStyle& style) {
        DebugShape shape;
        shape.kind = kind;
        shape.depthTest = style.depthTest;
        shape.source = style.source;
        shape.line = style.line;
        shape.entity = style.entity;
        shape.color = style.color;
        if (style.duration > 0.0f) {
            shape.lifetime = DebugShapeLifetime::Timed;
            shape.expires = Engine::getUnscaledTime() + static_cast<double>(style.duration);
        } else if (style.duration < 0.0f) {
            shape.lifetime = DebugShapeLifetime::Scene;
        } else if (debugDrawInStep) {
            shape.lifetime = DebugShapeLifetime::Step;
            shape.step = debugDrawSteps;
        } else {
            // drawn in an update: replaced by the next frame's, never piled up while frames outrun
            // fixed steps or the time scale is 0 (no step starts then)
            shape.lifetime = DebugShapeLifetime::Frame;
            shape.step = debugDrawFrames;
        }
        return shape;
    }

    void recordDebugShape(Scene* scene, const DebugShape& shape) {
        if (Scene* target = debugDrawScene(scene)) target->getDebugDraw().add(shape);
    }

    // the camera's right and up, and the text height at `anchor`
    struct DebugDrawView {
        Vector3 eye = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 right = Vector3(1.0f, 0.0f, 0.0f);
        Vector3 up = Vector3(0.0f, 1.0f, 0.0f);
        Vector3 forward = Vector3(0.0f, 0.0f, -1.0f);
        bool perspective = false;
        float tanHalfFov = 0.4f;
        float orthoHeight = 10.0f;

        float textHeight(const Vector3& anchor) const {
            if (!perspective) return orthoHeight * DebugDraw::TEXT_VIEW_FRACTION;
            // the distance to the eye (the camera's direction vector may point either way)
            const float distance = std::max(0.05f, (anchor - eye).length());
            return 2.0f * distance * tanHalfFov * DebugDraw::TEXT_VIEW_FRACTION;
        }
    };

    DebugDrawView debugDrawViewOf(Scene* scene) {
        DebugDrawView basis;
        const Entity cameraEntity = scene->getCamera();
        if (cameraEntity == NULL_ENTITY) return basis;
        const CameraComponent* camera = scene->findComponent<CameraComponent>(cameraEntity);
        const Transform* transform = scene->findComponent<Transform>(cameraEntity);
        if (!camera || !transform) return basis;
        basis.eye = transform->worldPosition;
        if (camera->worldRight.length() > 0.0f) basis.right = camera->worldRight.normalized();
        if (camera->worldUp.length() > 0.0f) basis.up = camera->worldUp.normalized();
        if (camera->worldDirection.length() > 0.0f) basis.forward = camera->worldDirection.normalized();
        basis.perspective = camera->type == CameraType::CAMERA_PERSPECTIVE;
        basis.tanHalfFov = std::tan(camera->yfov * 0.5f);
        basis.orthoHeight = std::fabs(camera->topClip - camera->bottomClip);
        return basis;
    }

}

// ------------------------------------------------------------ DebugDrawState

DebugDrawState::DebugDrawState(Scene* scene): scene(scene) {
    debugDrawScenes().push_back(scene);
}

DebugDrawState::~DebugDrawState() {
    std::vector<Scene*>& scenes = debugDrawScenes();
    scenes.erase(std::remove(scenes.begin(), scenes.end(), scene), scenes.end());
}

void DebugDrawState::add(const DebugShape& shape) {
    if (!shapes) {
        shapes.reset(new DebugShape[DebugDraw::CAPACITY]);
        head = 0;
        count = 0;
    }
    emptySince = -1.0;
    if (count == DebugDraw::CAPACITY) {
        // the oldest goes
        shapes[head] = shape;
        head = (head + 1) % DebugDraw::CAPACITY;
        overflow++;
        return;
    }
    shapes[(head + count) % DebugDraw::CAPACITY] = shape;
    count++;
}

void DebugDrawState::forEach(const std::function<void(const DebugShape&)>& visit) const {
    for (size_t i = 0; i < count; i++) visit(shapes[(head + i) % DebugDraw::CAPACITY]);
}

void DebugDrawState::clear() {
    head = 0;
    count = 0;
}

void DebugDrawState::prune(uint64_t steps, uint64_t frames, double now) {
    if (count == 0) return;
    // compacted in place, in order
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        const DebugShape& shape = shapes[(head + i) % DebugDraw::CAPACITY];
        bool live = true;
        if (shape.lifetime == DebugShapeLifetime::Step) live = shape.step == steps;
        else if (shape.lifetime == DebugShapeLifetime::Frame) live = shape.step == frames;
        else if (shape.lifetime == DebugShapeLifetime::Timed) live = shape.expires > now;
        if (!live) continue;
        if (kept != i) shapes[(head + kept) % DebugDraw::CAPACITY] = shape;
        kept++;
    }
    count = kept;
}

void DebugDrawState::releaseIfIdle(double now) {
    if (!shapes || count > 0) {
        emptySince = -1.0;
        return;
    }
    if (emptySince < 0.0) {
        emptySince = now;
        return;
    }
    if (now - emptySince >= DebugDraw::RELEASE_AFTER) {
        shapes.reset();
        head = 0;
        emptySince = -1.0;
    }
}

Entity DebugDrawState::ensureLines(int which) {
    Entity& entity = linesEntity[which];
    if (entity != NULL_ENTITY && scene->isEntityCreated(entity) && scene->findComponent<LineRendererComponent>(entity)) {
        return entity;
    }
    entity = scene->createSystemEntity();
    if (entity == NULL_ENTITY) {
        JE_LOG_ONCE(Warn, logCategoryRender(), "Debug Draw: the scene has no system entity left for its lines; nothing is drawn");
        return NULL_ENTITY;
    }
    scene->addComponent<Transform>(entity, Transform());
    LineRendererComponent lines;
    if (which == 1) {
        // on top: drawn last, over everything, writing no depth
        lines.depthTest = MaterialDepthTest::ALWAYS;
        lines.depthWrite = MaterialDepthWrite::DISABLED;
        lines.sortPriority = DEBUG_DRAW_ON_TOP_PRIORITY;
    }
    lines.maxLines = 256;
    scene->addComponent<LineRendererComponent>(entity, lines);
    scene->setEntityName(entity, which == 1 ? "Debug Draw (On Top)" : "Debug Draw");
    return entity;
}

void DebugDrawState::hideLines(int which) {
    if (!linesShown[which]) return;
    linesShown[which] = false;
    const Entity entity = linesEntity[which];
    if (entity == NULL_ENTITY || !scene->isEntityCreated(entity)) return;
    if (LineRendererComponent* lines = scene->findComponent<LineRendererComponent>(entity)) {
        lines->lines.clear();
        lines->needUpdateRibbon = true;
        lines->needUpdateBuffer = true;
    }
    LineRenderer(scene, entity).setVisible(false);
}

void DebugDrawState::fill(bool visible) {
    lineOverflow = 0;
    linesFilled = 0;
    if (!visible || count == 0) {
        hideLines(0);
        hideLines(1);
        return;
    }
    const DebugDrawView view = debugDrawViewOf(scene);
    LineRendererComponent* targets[2] = {nullptr, nullptr};
    bool wanted[2] = {false, false};
    for (size_t i = 0; i < count; i++) wanted[shapes[(head + i) % DebugDraw::CAPACITY].depthTest ? 0 : 1] = true;
    for (int which = 0; which < 2; which++) {
        if (!wanted[which]) {
            hideLines(which);
            continue;
        }
        const Entity entity = ensureLines(which);
        if (entity == NULL_ENTITY) continue;
        targets[which] = scene->findComponent<LineRendererComponent>(entity);
        if (targets[which]) targets[which]->lines.clear();
    }
    size_t emitted = 0;
    for (size_t i = 0; i < count; i++) {
        const DebugShape& shape = shapes[(head + i) % DebugDraw::CAPACITY];
        LineRendererComponent* target = targets[shape.depthTest ? 0 : 1];
        if (!target) continue;
        bool cut = false;
        const float height = shape.kind == DebugShapeKind::Text ? view.textHeight(shape.a) : 0.0f;
        DebugDraw::emitLines(shape, view.right, view.up, height, [&](const Vector3& from, const Vector3& to) {
            if (emitted >= DebugDraw::MAX_LINES) {
                cut = true;
                return;
            }
            LineData data;
            data.pointA = from;
            data.pointB = to;
            data.colorA = shape.color;
            data.colorB = shape.color;
            target->lines.push_back(data);
            emitted++;
        });
        if (cut) lineOverflow++;
    }
    linesFilled = emitted;
    for (int which = 0; which < 2; which++) {
        LineRendererComponent* lines = targets[which];
        if (!lines) continue;
        const Entity entity = linesEntity[which];
        lines->mode = LineRendererMode::Segments;
        lines->needUpdateRibbon = true;
        if (lines->lines.size() > lines->maxLines) {
            while (lines->maxLines < lines->lines.size()) lines->maxLines *= 2;
            lines->needReload = true;
        } else {
            lines->needUpdateBuffer = true;
        }
        scene->markChanged<LineRendererComponent>(entity);
        if (!linesShown[which]) {
            LineRenderer(scene, entity).setVisible(true);
            linesShown[which] = true;
        }
    }
}

// ------------------------------------------------------------ DebugDraw

void DebugDraw::setActive(bool active) {
    debugDrawActive.store(active, std::memory_order_relaxed);
}

bool DebugDraw::isActive() {
    return debugDrawActive.load(std::memory_order_relaxed);
}

void DebugDraw::setVisible(bool visible) {
    debugDrawVisible.store(visible, std::memory_order_relaxed);
}

bool DebugDraw::isVisible() {
    return debugDrawVisible.load(std::memory_order_relaxed);
}

void DebugDraw::line(Scene* scene, const Vector3& from, const Vector3& to, const DebugDrawStyle& style) {
    if (!isActive()) return;
    DebugShape shape = makeDebugShape(DebugShapeKind::Line, style);
    shape.a = from;
    shape.b = to;
    recordDebugShape(scene, shape);
}

void DebugDraw::ray(Scene* scene, const Vector3& origin, const Vector3& direction, const DebugDrawStyle& style) {
    if (!isActive()) return;
    DebugShape shape = makeDebugShape(DebugShapeKind::Ray, style);
    shape.a = origin;
    shape.b = origin + direction;
    recordDebugShape(scene, shape);
}

void DebugDraw::wireBox(Scene* scene, const Vector3& center, const Vector3& size, const Quaternion& rotation, const DebugDrawStyle& style) {
    if (!isActive()) return;
    DebugShape shape = makeDebugShape(DebugShapeKind::WireBox, style);
    shape.a = center;
    shape.b = size;
    shape.rotation = rotation;
    recordDebugShape(scene, shape);
}

void DebugDraw::wireSphere(Scene* scene, const Vector3& center, float radius, const DebugDrawStyle& style) {
    if (!isActive()) return;
    DebugShape shape = makeDebugShape(DebugShapeKind::WireSphere, style);
    shape.a = center;
    shape.b = Vector3(radius, 0.0f, 0.0f);
    recordDebugShape(scene, shape);
}

void DebugDraw::text(Scene* scene, const Vector3& position, std::string_view text, const DebugDrawStyle& style) {
    if (!isActive()) return;
    DebugShape shape = makeDebugShape(DebugShapeKind::Text, style);
    shape.a = position;
    const size_t length = std::min(text.size(), MAX_TEXT);
    std::memcpy(shape.text, text.data(), length);
    shape.text[length] = '\0';
    recordDebugShape(scene, shape);
}

void DebugDraw::clear() {
    for (Scene* scene : debugDrawScenes()) {
        if (DebugDrawState* state = scene->findDebugDraw()) state->clear();
    }
}

void DebugDraw::clear(Scene* scene) {
    if (scene) {
        if (DebugDrawState* state = scene->findDebugDraw()) state->clear();
    }
}

void DebugDraw::beginFrame() {
    debugDrawFrames++;
}

uint64_t DebugDraw::frames() {
    return debugDrawFrames;
}

void DebugDraw::beginFixedStep() {
    debugDrawSteps++;
    debugDrawInStep = true;
}

void DebugDraw::endFixedStep() {
    debugDrawInStep = false;
}

uint64_t DebugDraw::fixedSteps() {
    return debugDrawSteps;
}

void DebugDraw::prepare(Scene* scene) {
    DebugDrawState* state = scene ? scene->findDebugDraw() : nullptr;
    if (!state) return;
    const double now = Engine::getUnscaledTime();
    state->prune(debugDrawSteps, debugDrawFrames, now);
    state->fill(isVisible());
    state->releaseIfIdle(now);
}

size_t DebugDraw::shapeCount(const Scene* scene) {
    const DebugDrawState* state = scene ? scene->findDebugDraw() : nullptr;
    return state ? state->size() : 0;
}

size_t DebugDraw::lineCount(const Scene* scene) {
    const DebugDrawState* state = scene ? scene->findDebugDraw() : nullptr;
    return state ? state->getLinesFilled() : 0;
}

uint64_t DebugDraw::overflow(const Scene* scene) {
    const DebugDrawState* state = scene ? scene->findDebugDraw() : nullptr;
    return state ? state->getOverflow() : 0;
}

void DebugDraw::forEachShape(const Scene* scene, const std::function<void(const DebugShape&)>& visit) {
    if (const DebugDrawState* state = scene ? scene->findDebugDraw() : nullptr) state->forEach(visit);
}

double DebugDraw::remaining(const DebugShape& shape) {
    if (shape.lifetime != DebugShapeLifetime::Timed) return 0.0;
    return std::max(0.0, shape.expires - Engine::getUnscaledTime());
}

uint16_t DebugDraw::internSource(std::string_view name) {
    if (name.empty()) return 0;
    DebugDrawSourceTable& table = debugDrawSources();
    if (auto found = table.ids.find(name); found != table.ids.end()) return found->second;
    if (table.names.size() >= 0xFFFF) return 0;
    const uint16_t id = static_cast<uint16_t>(table.names.size());
    table.names.emplace_back(name);
    table.ids.emplace(std::string(name), id);
    return id;
}

std::string DebugDraw::sourceName(uint16_t id) {
    const DebugDrawSourceTable& table = debugDrawSources();
    return id < table.names.size() ? table.names[id] : std::string();
}

void DebugDraw::emitLines(const DebugShape& shape, const Vector3& right, const Vector3& up, float height, const Emit& emit) {
    switch (shape.kind) {
        case DebugShapeKind::Line:
        case DebugShapeKind::Ray:
            emit(shape.a, shape.b);
            break;
        case DebugShapeKind::WireBox: {
            const Vector3 half = shape.b * 0.5f;
            Vector3 corners[8];
            for (int i = 0; i < 8; i++) {
                const Vector3 local((i & 1) ? half.x : -half.x, (i & 2) ? half.y : -half.y, (i & 4) ? half.z : -half.z);
                corners[i] = shape.a + shape.rotation * local;
            }
            static const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            for (const auto& edge : edges) emit(corners[edge[0]], corners[edge[1]]);
            break;
        }
        case DebugShapeKind::WireSphere: {
            const float radius = shape.b.x;
            const float step = 2.0f * 3.14159265358979f / DEBUG_DRAW_SPHERE_SEGMENTS;
            for (int plane = 0; plane < 3; plane++) {
                auto point = [&](int i) {
                    const float c = std::cos(step * i) * radius;
                    const float s = std::sin(step * i) * radius;
                    if (plane == 0) return shape.a + Vector3(c, s, 0.0f);
                    if (plane == 1) return shape.a + Vector3(c, 0.0f, s);
                    return shape.a + Vector3(0.0f, c, s);
                };
                for (int i = 0; i < DEBUG_DRAW_SPHERE_SEGMENTS; i++) emit(point(i), point(i + 1));
            }
            break;
        }
        case DebugShapeKind::Text:
            emitText(std::string_view(shape.text), shape.a, right, up, height, emit);
            break;
    }
}

void DebugDraw::emitText(std::string_view text, const Vector3& origin, const Vector3& right, const Vector3& up, float height,
                         const Emit& emit) {
    if (text.empty() || height <= 0.0f) return;
    const float unit = height / 6.0f;
    const float advance = 6.0f * unit;
    // the baseline centred on the anchor
    const Vector3 start = origin - right * (advance * static_cast<float>(text.size()) - 2.0f * unit) * 0.5f;
    for (size_t index = 0; index < text.size(); index++) {
        bool small = false;
        const char* glyph = debugDrawGlyph(static_cast<unsigned char>(text[index]), small);
        const float sx = small ? 0.8f : 1.0f;
        const float sy = small ? 0.7f : 1.0f;
        const Vector3 cell = start + right * (advance * static_cast<float>(index));
        bool hasPrevious = false;
        Vector3 previous;
        for (const char* p = glyph; *p;) {
            if (*p == '|') {
                hasPrevious = false;
                p++;
                continue;
            }
            if (*p == ' ') {
                p++;
                continue;
            }
            if (!p[1]) break;
            const float x = static_cast<float>(p[0] - '0') * sx;
            const float y = static_cast<float>(p[1] - '0') * sy;
            p += 2;
            const Vector3 point = cell + right * (x * unit) + up * (y * unit);
            if (hasPrevious) emit(previous, point);
            previous = point;
            hasPrevious = true;
        }
    }
}

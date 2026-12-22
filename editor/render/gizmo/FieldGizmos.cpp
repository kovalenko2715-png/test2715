// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "FieldGizmos.h"

#include "Scene.h"
#include "component/GridComponent.h"
#include "component/ScriptComponent.h"
#include "component/Transform.h"
#include "math/Matrix4.h"
#include "tilemap/TileGridLayout.h"
#include "util/Color.h"
#include "util/ScriptFieldInfo.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <variant>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    // the hints' colours (sRGB, alpha); a tint replaces the colour, keeping the alpha
    const Vector4 kFieldGizmoRadiusColor(0.35f, 0.80f, 1.00f, 0.90f);
    const Vector4 kFieldGizmoAreaColor(0.45f, 0.95f, 0.55f, 0.90f);
    const Vector4 kFieldGizmoPointsColor(1.00f, 0.70f, 0.25f, 0.95f);
    const Vector4 kFieldGizmoLinkColor(0.95f, 0.45f, 0.95f, 0.95f);
    const Vector4 kFieldGizmoLabelColor(1.00f, 1.00f, 1.00f, 0.95f);

    // What the scripts of one gather declare, looked up once per script file and property: a gather
    // of 500 GameObjects sharing a few scripts asks the lookup a handful of times (R92)
    class FieldGizmoAttributeCache {
    public:
        struct Declared {
            std::string name;
            ScriptPropertyAttributes attributes;
        };
        struct Script {
            ScriptType type = ScriptType::LUA;
            std::string path;
            std::deque<Declared> properties;    // a deque: references given out stay valid
        };
        // The nearest Grid of the GameObjects under one parent: the objects of an Object Layer share
        // it, so a gather walks the parent chain once per layer instead of once per object
        struct NearestGrid {
            bool known = false;
            Entity parent = NULL_ENTITY;
            const GridComponent* grid = nullptr;
            Entity gridEntity = NULL_ENTITY;
        };

        explicit FieldGizmoAttributeCache(const FieldAttributesLookup& lookup): lookup(lookup) {}

        NearestGrid nearest;

        // an entry's script, asked once per entry: its properties then compare one name each
        Script& scriptOf(const ScriptEntry& entry) {
            if (last && last->type == entry.type && last->path == entry.path.path) return *last;
            const std::string key = std::string(entry.type == ScriptType::LUA ? "l:" : "c:") + entry.path.path + "|" + entry.className;
            auto found = scripts.find(key);
            if (found == scripts.end()) {
                Script script;
                script.type = entry.type;
                script.path = entry.path.path;
                found = scripts.emplace(key, std::move(script)).first;
                for (const ScriptProperty& property : entry.properties) {
                    found->second.properties.push_back(Declared{property.name, lookup ? lookup(entry, property) : ScriptPropertyAttributes()});
                }
            }
            last = &found->second;
            return *last;
        }

        const ScriptPropertyAttributes& get(Script& script, const ScriptEntry& entry, size_t index) {
            const ScriptProperty& property = entry.properties[index];
            // entries of one script list its properties in the same order
            if (index < script.properties.size() && script.properties[index].name == property.name) {
                return script.properties[index].attributes;
            }
            for (const Declared& declared : script.properties) {
                if (declared.name == property.name) return declared.attributes;
            }
            script.properties.push_back(Declared{property.name, lookup ? lookup(entry, property) : ScriptPropertyAttributes()});
            return script.properties.back().attributes;
        }

    private:
        const FieldAttributesLookup& lookup;
        std::unordered_map<std::string, Script> scripts;
        Script* last = nullptr;
    };

    bool fieldGizmoNumber(const ScriptPropertyValue& value, float& out) {
        if (const int* i = std::get_if<int>(&value)) {
            out = static_cast<float>(*i);
            return true;
        }
        if (const float* f = std::get_if<float>(&value)) {
            out = *f;
            return true;
        }
        return false;
    }

    // a label's text; false for a value that has none (a vector, a reference)
    bool fieldGizmoText(const ScriptProperty& property, std::string& out) {
        char buffer[64];
        if (const bool* b = std::get_if<bool>(&property.value)) {
            out = *b ? "true" : "false";
            return true;
        }
        if (const int* i = std::get_if<int>(&property.value)) {
            // a label per object and frame: no format parsing for the common whole number
            out.assign(buffer, std::to_chars(buffer, buffer + sizeof(buffer), *i).ptr);
            return true;
        }
        if (const float* f = std::get_if<float>(&property.value)) {
            std::snprintf(buffer, sizeof(buffer), "%.4g", static_cast<double>(*f));
            out = buffer;
            return true;
        }
        if (const std::string* s = std::get_if<std::string>(&property.value)) {
            if (s->empty()) return false;
            out = *s;
            return true;
        }
        return false;
    }

    // a tint's colour as the Inspector's swatch shows it: script colours are stored linear
    bool fieldGizmoColor(const ScriptProperty& property, Vector4& out) {
        if (property.type == ScriptPropertyType::Color3) {
            if (const Vector3* c = std::get_if<Vector3>(&property.value)) {
                const Vector3 shown = Color::linearTosRGB(*c);
                out = Vector4(shown.x, shown.y, shown.z, 1.0f);
                return true;
            }
        }
        if (property.type == ScriptPropertyType::Color4) {
            if (const Vector4* c = std::get_if<Vector4>(&property.value)) {
                out = Color::linearTosRGB(*c);
                return true;
            }
        }
        return false;
    }

    bool fieldGizmoChecked(const ScriptProperty& property, const ScriptPropertyAttributes& a) {
        return a.required || a.hasRange() || property.type == ScriptPropertyType::Enum ||
               (property.type == ScriptPropertyType::List && property.elementType == ScriptPropertyType::Enum);
    }

    // a tint replaces a gizmo's colour and keeps its alpha
    template <typename Gizmo>
    void fieldGizmoTint(std::vector<Gizmo>& gizmos, size_t first, const Vector4& tint) {
        for (size_t i = first; i < gizmos.size(); i++) gizmos[i].color = Vector4(tint.x, tint.y, tint.z, gizmos[i].color.w);
    }

    // one GameObject's gizmos
    void fieldGizmoGatherObject(Scene* scene, Entity entity, const ScriptComponent& component, FieldGizmoAttributeCache& cache,
                                FieldGizmoSet& out) {
        out.objects++;
        const Transform* transform = scene->findComponent<Transform>(entity);
        const Vector3 origin = transform ? transform->worldPosition : Vector3(0.0f, 0.0f, 0.0f);

        // the nearest Grid, looked up once and only for a hint that needs it
        bool gridKnown = false;
        const GridComponent* grid = nullptr;
        Vector3 gridScale(1.0f, 1.0f, 1.0f);
        FieldGizmoPlane plane;
        auto needGrid = [&]() {
            if (gridKnown) return;
            gridKnown = true;
            Entity gridEntity = NULL_ENTITY;
            const Entity parent = transform ? transform->parent : NULL_ENTITY;
            FieldGizmoAttributeCache::NearestGrid& nearest = cache.nearest;
            if (parent != NULL_ENTITY && !scene->findComponent<GridComponent>(entity)) {
                // the parent's nearest Grid is this object's
                if (!nearest.known || nearest.parent != parent) {
                    nearest.known = true;
                    nearest.parent = parent;
                    nearest.gridEntity = NULL_ENTITY;
                    nearest.grid = FieldGizmos::nearestGrid(scene, parent, &nearest.gridEntity);
                }
                grid = nearest.grid;
                gridEntity = nearest.gridEntity;
            } else {
                grid = FieldGizmos::nearestGrid(scene, entity, &gridEntity);
            }
            plane = FieldGizmos::planeOf(grid);
            if (const Transform* gridTransform = grid ? scene->findComponent<Transform>(gridEntity) : nullptr) {
                gridScale = gridTransform->worldScale;
            }
        };
        // a cell's size in world units along u and v (1 without a Grid: world units)
        auto cellSize = [&]() {
            needGrid();
            if (!grid) return Vector2(1.0f, 1.0f);
            const float scaleV = grid->plane == TileGridPlane::XZ ? gridScale.z : gridScale.y;
            return Vector2(grid->cellSize.x * std::fabs(gridScale.x), grid->cellSize.y * std::fabs(scaleV));
        };

        // the object's first Tint colours every gizmo of the object: the properties are read once,
        // and the tint goes onto what the object added (the ranges from these counts on)
        bool tinted = false;
        Vector4 tint;
        const size_t firstCircle = out.circles.size(), firstRect = out.rects.size(), firstPolyline = out.polylines.size();
        const size_t firstArrow = out.arrows.size(), firstLabel = out.labels.size();

        int labelLine = 0;
        std::vector<ScriptPropertyIssue> issues;
        for (size_t s = 0; s < component.scripts.size(); s++) {
            const ScriptEntry& entry = component.scripts[s];
            if (entry.properties.empty()) continue;
            FieldGizmoAttributeCache::Script& script = cache.scriptOf(entry);
            for (size_t p = 0; p < entry.properties.size(); p++) {
                const ScriptProperty& property = entry.properties[p];
                const ScriptPropertyAttributes& a = cache.get(script, entry, p);
                if (fieldGizmoChecked(property, a)) {
                    std::vector<ScriptPropertyIssue> found = scriptPropertyIssues(property.name, property.type, property.elementType, a, property.value);
                    for (ScriptPropertyIssue& issue : found) issues.push_back(std::move(issue));
                }
                if (a.gizmo == ScriptPropertyGizmo::Tint) {
                    if (!tinted) tinted = fieldGizmoColor(property, tint);
                    continue;
                }
                if (a.gizmo == ScriptPropertyGizmo::None) continue;
                const FieldGizmoSource source{entity, static_cast<uint32_t>(s), static_cast<uint32_t>(p)};
                switch (a.gizmo) {
                    case ScriptPropertyGizmo::Radius: {
                        float radius = 0.0f;
                        if (!fieldGizmoNumber(property.value, radius) || !(radius > 0.0f) || !std::isfinite(radius)) break;
                        needGrid();
                        if (a.unit == ScriptPropertyUnit::Cells) radius *= cellSize().x;
                        FieldGizmoCircle circle;
                        circle.source = source;
                        circle.center = origin;
                        circle.plane = plane;
                        circle.radius = radius;
                        circle.color = kFieldGizmoRadiusColor;
                        out.circles.push_back(circle);
                        break;
                    }
                    case ScriptPropertyGizmo::Area: {
                        const Vector2* size = std::get_if<Vector2>(&property.value);
                        if (!size || !(size->x > 0.0f) || !(size->y > 0.0f)) break;
                        needGrid();
                        Vector2 world = *size;
                        if (a.unit == ScriptPropertyUnit::Cells) {
                            const Vector2 cell = cellSize();
                            world = Vector2(size->x * cell.x, size->y * cell.y);
                        }
                        FieldGizmoRect rect;
                        rect.source = source;
                        rect.center = origin;
                        rect.plane = plane;
                        rect.size = world;
                        rect.color = kFieldGizmoAreaColor;
                        out.rects.push_back(rect);
                        break;
                    }
                    case ScriptPropertyGizmo::Points:
                    case ScriptPropertyGizmo::Path:
                    case ScriptPropertyGizmo::Loop: {
                        const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&property.value);
                        if (!list || property.type != ScriptPropertyType::List ||
                            (property.elementType != ScriptPropertyType::Vector2 && property.elementType != ScriptPropertyType::Vector3)) {
                            break;
                        }
                        needGrid();
                        FieldGizmoPolyline line;
                        line.source = source;
                        line.kind = a.gizmo;
                        line.first = static_cast<uint32_t>(out.points.size());
                        line.vec3 = property.elementType == ScriptPropertyType::Vector3;
                        line.origin = origin;
                        line.plane = plane;
                        line.color = kFieldGizmoPointsColor;
                        for (const ScriptPropertyElement& element : list->items) {
                            out.points.push_back(FieldGizmos::pointToWorld(origin, plane, element));
                        }
                        line.count = static_cast<uint32_t>(out.points.size()) - line.first;
                        out.polylines.push_back(line);
                        break;
                    }
                    case ScriptPropertyGizmo::Link: {
                        auto arrowTo = [&](const EntityReference* ref, int element) {
                            // the same scene only; a target destroyed since is check_level's finding
                            if (!ref || ref->sceneId != 0 || ref->entity == NULL_ENTITY || ref->entity == entity ||
                                !scene->isEntityCreated(ref->entity)) {
                                return;
                            }
                            const Transform* target = scene->findComponent<Transform>(ref->entity);
                            if (!target) return;
                            FieldGizmoArrow arrow;
                            arrow.source = source;
                            arrow.element = element;
                            arrow.from = origin;
                            arrow.to = target->worldPosition;
                            arrow.target = ref->entity;
                            arrow.color = kFieldGizmoLinkColor;
                            out.arrows.push_back(arrow);
                        };
                        if (property.type == ScriptPropertyType::EntityReference) {
                            arrowTo(std::get_if<EntityReference>(&property.value), -1);
                        } else if (const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&property.value)) {
                            for (size_t e = 0; e < list->items.size(); e++) {
                                arrowTo(std::get_if<EntityReference>(&list->items[e]), static_cast<int>(e));
                            }
                        }
                        break;
                    }
                    case ScriptPropertyGizmo::Label: {
                        FieldGizmoLabel label;
                        if (!fieldGizmoText(property, label.text)) break;
                        label.source = source;
                        label.at = origin;
                        label.line = labelLine++;
                        label.color = kFieldGizmoLabelColor;
                        out.labels.push_back(std::move(label));
                        break;
                    }
                    case ScriptPropertyGizmo::None:
                    case ScriptPropertyGizmo::Tint:
                        break;
                }
            }
        }
        if (tinted) {
            fieldGizmoTint(out.circles, firstCircle, tint);
            fieldGizmoTint(out.rects, firstRect, tint);
            fieldGizmoTint(out.polylines, firstPolyline, tint);
            fieldGizmoTint(out.arrows, firstArrow, tint);
            fieldGizmoTint(out.labels, firstLabel, tint);
            out.frames.push_back(FieldGizmoFrame{entity, origin, Vector4(tint.x, tint.y, tint.z, 1.0f)});
        }
        if (!issues.empty()) out.errors.push_back(FieldGizmoError{entity, origin, std::move(issues)});
    }

    // a world polyline of `count` points in view pixels, as one stroke; false when any point is behind the camera
    bool fieldGizmoStroke(const Vector3* world, size_t count, bool closed, const Vector4& color, const FieldGizmoProjector& toScreen,
                          FieldGizmoScreen& out) {
        const size_t first = out.points.size();
        out.points.resize(first + count);
        Vector2* screen = out.points.data() + first;
        for (size_t i = 0; i < count; i++) {
            if (!toScreen(world[i], screen[i])) {
                out.points.resize(first);
                return false;
            }
        }
        out.strokes.push_back(FieldGizmoScreen::Stroke{static_cast<uint32_t>(first), static_cast<uint32_t>(count), closed, color});
        return true;
    }

}

void FieldGizmoSet::clear() {
    circles.clear();
    rects.clear();
    polylines.clear();
    points.clear();
    arrows.clear();
    labels.clear();
    errors.clear();
    frames.clear();
    objects = 0;
}

bool FieldGizmoSet::empty() const {
    return circles.empty() && rects.empty() && polylines.empty() && arrows.empty() && labels.empty() && errors.empty() && frames.empty();
}

void FieldGizmoScreen::clear() {
    points.clear();
    strokes.clear();
    arrows.clear();
    dots.clear();
    texts.clear();
    marks.clear();
}

void FieldGizmos::gather(Scene* scene, const std::vector<Entity>& selected, bool all, const FieldAttributesLookup& attributes,
                         FieldGizmoSet& out) {
    out.clear();
    if (!scene || (!all && selected.empty())) return;
    FieldGizmoAttributeCache cache(attributes);
    if (all) {
        auto scripts = scene->getComponentArray<ScriptComponent>();
        for (size_t i = 0; i < scripts->size(); i++) {
            const Entity entity = scripts->getEntity(i);
            if (entity == NULL_ENTITY) continue;
            fieldGizmoGatherObject(scene, entity, scripts->getComponentFromIndex(i), cache, out);
        }
        return;
    }
    std::unordered_set<Entity> seen;
    for (Entity entity : selected) {
        if (entity == NULL_ENTITY || !scene->isEntityCreated(entity) || !seen.insert(entity).second) continue;
        if (const ScriptComponent* component = scene->findComponent<ScriptComponent>(entity)) {
            fieldGizmoGatherObject(scene, entity, *component, cache, out);
        }
    }
}

void FieldGizmos::project(const FieldGizmoSet& set, const FieldGizmoProjector& toScreen, FieldGizmoScreen& out) {
    out.clear();
    // the unit circle once: a sine and a cosine per segment of every circle were most of a frame of
    // 500 objects (R92's 0.5 ms)
    struct UnitRing {
        float c[CIRCLE_SEGMENTS];
        float s[CIRCLE_SEGMENTS];
        UnitRing() {
            for (int i = 0; i < CIRCLE_SEGMENTS; i++) {
                const float angle = 6.2831853f * static_cast<float>(i) / static_cast<float>(CIRCLE_SEGMENTS);
                c[i] = std::cos(angle);
                s[i] = std::sin(angle);
            }
        }
    };
    static const UnitRing unit;
    out.points.reserve(set.circles.size() * CIRCLE_SEGMENTS + set.rects.size() * 4 + set.points.size());
    out.strokes.reserve(set.circles.size() + set.rects.size() + set.polylines.size());
    out.dots.reserve(set.points.size());
    out.arrows.reserve(set.arrows.size());
    out.texts.reserve(set.labels.size());
    Vector3 ring[CIRCLE_SEGMENTS];
    for (const FieldGizmoCircle& circle : set.circles) {
        const Vector3 u = circle.plane.u * circle.radius;
        const Vector3 v = circle.plane.v * circle.radius;
        for (int i = 0; i < CIRCLE_SEGMENTS; i++) ring[i] = circle.center + u * unit.c[i] + v * unit.s[i];
        fieldGizmoStroke(ring, CIRCLE_SEGMENTS, true, circle.color, toScreen, out);
    }
    for (const FieldGizmoRect& rect : set.rects) {
        const Vector3 hu = rect.plane.u * (rect.size.x * 0.5f);
        const Vector3 hv = rect.plane.v * (rect.size.y * 0.5f);
        const Vector3 corners[4] = {rect.center - hu - hv, rect.center + hu - hv, rect.center + hu + hv, rect.center - hu + hv};
        fieldGizmoStroke(corners, 4, true, rect.color, toScreen, out);
    }
    for (const FieldGizmoPolyline& line : set.polylines) {
        const Vector3* world = set.points.data() + line.first;
        if (line.kind != ScriptPropertyGizmo::Points && line.count >= 2) {
            fieldGizmoStroke(world, line.count, line.kind == ScriptPropertyGizmo::Loop && line.count >= 3, line.color, toScreen, out);
        }
        for (uint32_t i = 0; i < line.count; i++) {
            Vector2 screen;
            if (toScreen(world[i], screen)) out.dots.push_back(FieldGizmoScreen::Dot{screen, line.color});
        }
    }
    for (const FieldGizmoArrow& arrow : set.arrows) {
        Vector2 from, to;
        if (toScreen(arrow.from, from) && toScreen(arrow.to, to)) out.arrows.push_back(FieldGizmoScreen::Arrow{from, to, arrow.color});
    }
    for (size_t i = 0; i < set.labels.size(); i++) {
        Vector2 at;
        if (toScreen(set.labels[i].at, at)) out.texts.push_back(FieldGizmoScreen::Text{at, static_cast<uint32_t>(i)});
    }
    for (size_t i = 0; i < set.errors.size(); i++) {
        Vector2 at;
        if (toScreen(set.errors[i].at, at)) out.marks.push_back(FieldGizmoScreen::Mark{at, static_cast<uint32_t>(i)});
    }
}

FieldAttributesLookup FieldGizmos::projectAttributes(Project* project) {
    return [project](const ScriptEntry& entry, const ScriptProperty& property) {
        return ScriptFieldInfo::attributes(project, entry, property.name);
    };
}

const GridComponent* FieldGizmos::nearestGrid(Scene* scene, Entity entity, Entity* gridEntity) {
    if (!scene) return nullptr;
    // a parent chain is short; the bound only guards against a cycle in a damaged scene
    for (int depth = 0; entity != NULL_ENTITY && depth < 256; depth++) {
        if (const GridComponent* grid = scene->findComponent<GridComponent>(entity)) {
            if (gridEntity) *gridEntity = entity;
            return grid;
        }
        const Transform* transform = scene->findComponent<Transform>(entity);
        entity = transform ? transform->parent : NULL_ENTITY;
    }
    return nullptr;
}

FieldGizmoPlane FieldGizmos::planeOf(const GridComponent* grid) {
    FieldGizmoPlane plane;
    if (grid && grid->plane == TileGridPlane::XZ) plane.v = Vector3(0.0f, 0.0f, -1.0f);
    return plane;
}

Vector3 FieldGizmos::pointToWorld(const Vector3& origin, const FieldGizmoPlane& plane, const ScriptPropertyElement& element) {
    if (const Vector2* p = std::get_if<Vector2>(&element)) return origin + plane.u * p->x + plane.v * p->y;
    if (const Vector3* p = std::get_if<Vector3>(&element)) return origin + *p;
    return origin;
}

ScriptPropertyElement FieldGizmos::worldToPoint(const Vector3& origin, const FieldGizmoPlane& plane, bool vec3, const Vector3& world) {
    const Vector3 offset = world - origin;
    if (vec3) return offset;
    return Vector2(offset.dotProduct(plane.u), offset.dotProduct(plane.v));
}

Vector3 FieldGizmos::snapToCellCenter(Scene* scene, Entity gridEntity, const GridComponent& grid, const Vector3& world) {
    const Transform* transform = scene ? scene->findComponent<Transform>(gridEntity) : nullptr;
    const Matrix4 model = transform ? transform->modelMatrix : Matrix4();
    const Vector3 local = model.inverse() * world;
    const TileGridSpec spec = gridSpecOf(grid);
    const float point[3] = {local.x, local.y, local.z};
    const TilePoint centre = tilegrid::cellCenter(spec, tilegrid::localToCell(spec, tilegrid::localToPlane(spec, point)));
    float snapped[3];
    tilegrid::planeToLocal(spec, centre, snapped);
    Vector3 out(snapped[0], snapped[1], snapped[2]);
    // the height above the Grid's plane stays the point's
    if (grid.plane == TileGridPlane::XZ) out.y = local.y;
    else out.z = local.z;
    return model * out;
}

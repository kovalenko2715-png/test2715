// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "window/HierarchyKeys.h"

namespace jasperengine::editor {

HierarchyKeyStep hierarchyKeyStep(const std::vector<HierarchyKeyRow>& rows, int current, HierarchyKey key) {
    HierarchyKeyStep step;
    const int count = static_cast<int>(rows.size());
    if (count == 0) return step;
    if (current < 0 || current >= count) {
        // nothing selected: the first key picks an end of the list
        step.select = (key == HierarchyKey::Up || key == HierarchyKey::End) ? count - 1 : 0;
        return step;
    }
    const HierarchyKeyRow& row = rows[static_cast<size_t>(current)];
    switch (key) {
        case HierarchyKey::Up:
            if (current > 0) step.select = current - 1;
            break;
        case HierarchyKey::Down:
            if (current + 1 < count) step.select = current + 1;
            break;
        case HierarchyKey::Home:
            step.select = 0;
            break;
        case HierarchyKey::End:
            step.select = count - 1;
            break;
        case HierarchyKey::Left:
            if (row.hasChildren && row.open) {
                step.toggle = current;
                step.open = false;
            } else if (row.parent >= 0) {
                step.select = row.parent;
            }
            break;
        case HierarchyKey::Right:
            if (row.hasChildren && !row.open) {
                step.toggle = current;
                step.open = true;
            } else if (row.hasChildren && current + 1 < count && rows[static_cast<size_t>(current + 1)].parent == current) {
                step.select = current + 1;
            }
            break;
    }
    return step;
}

}

void jasperengine::editor::HierarchyKeyParents::clear() {
    open.clear();
    rows = 0;
    sceneStart = 0;
    scene = 0;
}

int jasperengine::editor::HierarchyKeyParents::add(unsigned int sceneId, int depth) {
    if (rows == 0 || sceneId != scene) {
        sceneStart = rows;
        scene = sceneId;
    }
    // the rows at its depth or deeper are closed by it
    while (!open.empty() && open.back().depth >= depth)
        open.pop_back();
    // the nearest shallower row, unless a row of another scene lies between (or is it)
    const int parent = (!open.empty() && open.back().row >= sceneStart) ? open.back().row : -1;
    open.push_back({rows, depth});
    rows++;
    return parent;
}

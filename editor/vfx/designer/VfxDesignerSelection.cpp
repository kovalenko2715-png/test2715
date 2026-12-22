// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxDesignerParts.h"

#include <algorithm>

using namespace jasperengine;
using namespace jasperengine::editor;

bool vfxedit::VfxDesignerSelection::hasLayer(const std::string& id) const {
    return std::find(layers.begin(), layers.end(), id) != layers.end();
}

const std::string& vfxedit::VfxDesignerSelection::primaryLayer() const {
    static const std::string none;
    return layers.empty() ? none : layers.back();
}

void vfxedit::VfxDesignerSelection::selectLayer(const std::string& id, bool additive) {
    if (additive) {
        // already selected: it becomes the primary one
        layers.erase(std::remove(layers.begin(), layers.end(), id), layers.end());
    } else {
        layers.clear();
    }
    if (!id.empty()) layers.push_back(id);
    // the selected layer's path is the active one now
    path.clear();
    knot = -1;
    serial++;
}

void vfxedit::VfxDesignerSelection::selectPath(const std::string& id) {
    layers.clear();
    path = id;
    knot = -1;
    serial++;
}

void vfxedit::VfxDesignerSelection::clear() {
    layers.clear();
    path.clear();
    knot = -1;
    serial++;
}

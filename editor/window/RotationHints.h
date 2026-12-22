// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The Euler angles last typed or dragged into a rotation field (Unity's m_LocalEulerAnglesHint),
// kept by the Inspector while the stored quaternion is still the one they made. Decomposing the
// quaternion again each frame picks one of the equivalent angle triples, so editing one axis made
// the other two jump (#108); with the hint they keep the values they had. Editor memory only: a
// rotation changed elsewhere (undo, a gizmo, a script) no longer matches, and is decomposed again.

#include "math/Quaternion.h"
#include "math/Vector3.h"

#include <cmath>
#include <map>
#include <string>

namespace jasperengine::editor {

    class RotationHints {
    public:
        // what the field shows for `rotation`: the hint when it still makes it, else `derived`
        Vector3 display(const std::string& key, const Quaternion& rotation, const Vector3& derived) const {
            auto it = hints.find(key);
            if (it == hints.end() || !same(it->second.rotation, rotation)) return derived;
            return it->second.euler;
        }

        // the field set `euler`, which made `rotation`
        void remember(const std::string& key, const Quaternion& rotation, const Vector3& euler) {
            // a bound on what a long session of editing different objects keeps
            if (hints.size() >= 1024 && hints.find(key) == hints.end()) hints.clear();
            hints[key] = {rotation, euler};
        }

        void clear() { hints.clear(); }

    private:
        struct Hint {
            Quaternion rotation;
            Vector3 euler;
        };

        // q and -q are the same rotation; a stored copy may have been normalized since (about 0.005 degrees)
        static bool same(const Quaternion& a, const Quaternion& b) {
            const double dot = double(a.w) * b.w + double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z;
            const double lengths = std::sqrt((double(a.w) * a.w + double(a.x) * a.x + double(a.y) * a.y + double(a.z) * a.z) *
                                             (double(b.w) * b.w + double(b.x) * b.x + double(b.y) * b.y + double(b.z) * b.z));
            return lengths > 0.0 && std::fabs(dot) / lengths > 1.0 - 1e-9;
        }

        std::map<std::string, Hint> hints;
    };

}

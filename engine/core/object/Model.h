// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MODEL_H
#define MODEL_H

#include "Mesh.h"
#include "Bone.h"
#include "action/Animation.h"
#include "PoseAnimator.h"

#include <string>
#include <vector>

namespace jasperengine{
    // Model:getHumanoidInfo() (anim-retarget 8): the model's Avatar as its rig sees it
    struct JASPERENGINE_API ModelHumanoidInfo{
        bool valid = false;                 // the model has bones (else getHumanoidInfo is nil in Lua)
        bool humanoid = false;              // a valid humanoid rig (the 22-slot map validates)
        std::string animationType = "generic";  // the sidecar's: "generic" or "humanoid"
        float humanScale = 0.0f;            // neutral hips height / 0.95 (0 without a rig)
        std::vector<std::string> missing;   // unmapped slots (required ones make it no humanoid)
        int extraMapped = 0;                // fingers, eyes and jaw mapped (of 33)
        std::string error;                  // why it is no humanoid
    };

    class JASPERENGINE_API Model: public Mesh{
    public:

        // component checkbox (Unity Behaviour.enabled): a disabled Model is skipped by its system,
        // and its meshes (the parts') are hidden with it, as Mesh::setEnabled does
        void setEnabled(bool enabled);
        bool isEnabled() const;
        Model(Scene* scene);
        Model(Scene* scene, Entity entity);
        virtual ~Model();

        Model(const Model& rhs);
        Model& operator=(const Model& rhs);
        Model(Model&& rhs) noexcept;
        Model& operator=(Model&& rhs) noexcept;

        bool loadModel(const std::string& filename);

        bool loadOBJ(const std::string& filename);
        bool loadGLTF(const std::string& filename);

        // the file it loaded ("" before a load)
        std::string getFilename() const;
        // Unity's Preserve Hierarchy: the next load gives every glTF node an entity of its own
        void setPreserveHierarchy(bool preserve);
        bool isPreserveHierarchy() const;
        // Removed Parts (#1061): paths of the file's nodes (relative to the model, or a name the file
        // has once) the next load or reload leaves out with everything under them: no GameObject, no
        // mesh built. A path no node matches is kept and logged once by the load
        void setRemovedParts(const std::vector<std::string>& parts);
        std::vector<std::string> getRemovedParts() const;

        // Wear on Skeleton (Unity's Root Bone): the GameObject whose Model's bones this model's
        // skins use (NULL_ENTITY: its own). A refused source (no Model, itself, a cycle) logs an
        // error and changes nothing; the skins follow at the next update
        void setRootBoneSource(Entity source);
        Entity getRootBoneSource() const;
        // the skins' joints that found no bone of the source (they keep the model's own)
        std::vector<std::string> getUnmatchedBones() const;
        // the entity animations getAnimation(index) reaches
        int getAnimationCount() const;
        Animation getAnimation(int index);
        Animation findAnimation(const std::string& name);

        // Crossfade to an animation: fades out any currently running animations of
        // this model and fades the target in. Overloads without a fade time use the
        // target animation's authored defaultFadeTime.
        void playAnimation(int index);
        void playAnimation(int index, float fadeTime);
        void playAnimation(const std::string& name);
        void playAnimation(const std::string& name, float fadeTime);

        void stopAnimations(float fadeTime);

        Bone getBone(const std::string& name);
        Bone getBone(int id);

        float getMorphWeight(const std::string& name);
        float getMorphWeight(int id);
        void setMorphWeight(const std::string& name, float value);
        void setMorphWeight(int id, float value);

        void resetToBindPose();

        // the Pose Animator of this model (added when missing)
        PoseAnimator getPoseAnimator();

        ModelHumanoidInfo getHumanoidInfo() const;
    };
}

#endif //MODEL_H

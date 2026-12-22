// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PoolLeftovers.h"

#include "TextureLoadTestAccess.h"
#include "pool/SoundPool.h"

#include <set>
#include <string>
#include <vector>

namespace {

    struct PoolLeftoverState {
        std::set<std::string> textures;
        size_t basisJobs = 0;
        size_t sounds = 0;
    };

    PoolLeftoverState& leftoversAtTestStart(){
        static PoolLeftoverState state;
        return state;
    }

}

void jasperengine::test::PoolLeftoversCheck::OnTestStart(const ::testing::TestInfo&){
    // what an earlier test left (and failed for) is not this one's
    PoolLeftoverState& state = leftoversAtTestStart();
    state.textures.clear();
    for (const TextureLoadTestAccess::Leftover& left : TextureLoadTestAccess::leftovers(state.basisJobs))
        state.textures.insert(left.key);
    state.sounds = SoundPool::getLoadingCount();
}

void jasperengine::test::PoolLeftoversCheck::OnTestEnd(const ::testing::TestInfo&){
    const PoolLeftoverState& state = leftoversAtTestStart();
    std::string list;
    size_t basisJobs = 0;
    for (const TextureLoadTestAccess::Leftover& left : TextureLoadTestAccess::leftovers(basisJobs)){
        if (!state.textures.count(left.key))
            list += "\n  " + left.text;
    }
    if (basisJobs > state.basisJobs)
        list += "\n  TextureDataPool: " + std::to_string(basisJobs - state.basisJobs) + " more Basis transcode(s) waiting for the main thread";
    const size_t sounds = SoundPool::getLoadingCount();
    if (sounds > state.sounds)
        list += "\n  SoundPool: " + std::to_string(sounds - state.sounds) + " more load(s) on their way";
    if (list.empty())
        return;
    // (OnTestEnd runs before googletest stops counting results as this test's)
    ADD_FAILURE() << "the test ends with loads left in the engine's pools, which a later test would take as its own:" << list
                  << "\nwait for them and claim or remove them (a frame that adopts them, TextureDataPool::remove of "
                     "the ids the test made)";
}

// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef JASPER_TEST_TEXTURE_LOAD_TEST_ACCESS_H
#define JASPER_TEST_TEXTURE_LOAD_TEST_ACCESS_H

#include "jobs/JobSystem.h"
#include "pool/TextureDataPool.h"

#include <gtest/gtest.h>
#include <mutex>
#include <string>
#include <vector>

namespace jasperengine {

    struct TextureLoadTestAccess {
        static size_t stoppingCount(){
            std::lock_guard<std::mutex> lock(TextureDataPool::cacheMutex);
            return TextureDataPool::stoppedBuilds.size();
        }

        static jobs::TaskRef pending(const std::string& id, bool replacement = false){
            std::lock_guard<std::mutex> lock(TextureDataPool::cacheMutex);
            const auto& builds = replacement ? TextureDataPool::backgroundBuilds : TextureDataPool::pendingBuilds;
            const auto it = builds.find(id);
            if (it == builds.end()) return {};
            return it->second.task;
        }

        // What the pool still holds of loads: first loads (a finished one is unclaimed), replacements
        // and stopped loads by id, and how many Basis transcodes wait (PoolLeftovers)
        struct Leftover {
            std::string key;
            std::string text;
        };
        static std::vector<Leftover> leftovers(size_t& basisJobs){
            std::vector<Leftover> out;
            std::lock_guard<std::mutex> lock(TextureDataPool::cacheMutex);
            const auto add = [&out](const char* kind, const std::string& id, const TextureDataPool::PendingTexture& pending){
                const std::string state = std::string(pending.generated ? "generated" : "file") + (pending.task.isReady() ? ", finished, unclaimed" : ", loading");
                out.push_back({std::string(kind) + ":" + id, std::string("TextureDataPool ") + kind + " " + id + " (" + state + ")"});
            };
            for (const auto& [id, pending] : TextureDataPool::pendingBuilds)
                add("load", id, pending);
            for (const auto& [id, pending] : TextureDataPool::backgroundBuilds)
                add("replacement", id, pending);
            for (const auto& [id, pending] : TextureDataPool::stoppedBuilds)
                add("stopped load", id, pending);
            basisJobs = TextureDataPool::basisJobs.size();
            return out;
        }

        // Waiting on the handle leaves the pixels unclaimed. A second load or a frame would adopt them.
        static void wait(const std::string& id, bool replacement = false){
            const auto task = pending(id, replacement);
            ASSERT_TRUE(task) << id;
            task.wait();
            EXPECT_EQ(task.status(), jobs::TaskStatus::Completed);
        }
    };

}

#endif

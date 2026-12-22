// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "jobs/JobSystem.h"
#include "pool/ShaderPool.h"
#include "shader/ShaderLibraryMatrix.h"
#include "shader/ShaderVariantCompiler.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine::editor::test {

    struct Gles3Budget {
        using Variant = ShaderLibraryMatrix::Variant;
        using Inspect = std::function<void(const Variant&, const std::string&, ShaderData&, const std::string&)>;

        size_t compiled = 0;
        size_t worstFragment = 0;
        std::string worstName;

        static size_t vectors(const ShaderData& data, ShaderStageType type, std::string& blocks){
            size_t count = 0;
            for (const ShaderStage& stage : data.stages){
                if (stage.type != type) continue;
                for (const ShaderUniformBlock& block : stage.uniformblocks){
                    const size_t size = (block.sizeBytes + 15) / 16;
                    count += size;
                    blocks += (blocks.empty() ? "" : ", ") + block.name + " " + std::to_string(size);
                }
            }
            return count;
        }

        void check(const std::vector<Variant>& variants, const Inspect& inspect = Inspect()){
            struct Build {
                ShaderKey key;
                CustomShaderSources sources;
                ShaderData data;
                std::string name, error, log;
                bool ok = false;
            };
            // Only compile on workers. Register in matrix order, bound live compiler data and
            // report failures on the calling thread in the same order on every machine.
            constexpr size_t batchSize = 6;
            for (size_t first = 0; first < variants.size(); first += batchSize){
                std::vector<Build> batch(std::min(batchSize, variants.size() - first));
                for (size_t i = 0; i < batch.size(); ++i){
                    const Variant& v = variants[first + i];
                    Build& b = batch[i];
                    const uint16_t id = v.reference.empty() ? 0 : ShaderPool::registerCustomShader(v.reference);
                    b.key = ShaderPool::getShaderKey(v.type, v.properties, id);
                    if (!v.reference.empty()) b.sources = ShaderVariantCompiler::resolveCustomShaderSources(v.reference, nullptr, v.type);
                    b.name = v.label + " (" + ShaderPool::getShaderStr(v.type, v.properties, id) + ")";
                }
                jobs::parallelFor(batch.size(), [&](size_t i){
                    Build& b = batch[i];
                    const CustomShaderSources* sources = variants[first + i].reference.empty() ? nullptr : &b.sources;
                    b.ok = ShaderVariantCompiler::compile(b.key, ShaderBackend::GLES3, sources, b.data, &b.error, &b.log);
                });
                for (size_t i = 0; i < batch.size(); ++i){
                    Build& b = batch[i];
                    ASSERT_TRUE(b.ok) << b.name << ": " << b.error << "\n" << b.log;
                    compiled++;
                    std::string fragmentBlocks, vertexBlocks;
                    const size_t fragment = vectors(b.data, ShaderStageType::FRAGMENT, fragmentBlocks);
                    const size_t vertex = vectors(b.data, ShaderStageType::VERTEX, vertexBlocks);
                    EXPECT_EQ(ShaderVariantCompiler::checkResourceBudget(b.data), "") << b.name << "; fragment blocks: " << fragmentBlocks;
                    EXPECT_LE(fragment, 224u) << b.name << "; fragment blocks: " << fragmentBlocks;
                    EXPECT_LE(vertex, 256u) << b.name << "; vertex blocks: " << vertexBlocks;
                    if (fragment > worstFragment){
                        worstFragment = fragment;
                        worstName = b.name;
                    }
                    if (inspect) inspect(variants[first + i], b.name, b.data, b.log);
                }
            }
        }
    };

}

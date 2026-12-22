// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Lua classes of meshes, models, terrain, tilemaps, particles, points, lines, trails and sprites:
// LuaBinding::registerGameObjectMeshClasses, a part of registerGameObjectClasses (GameObjectClassesLua.cpp)

#include "GameObjectClassesLua.h"

using namespace jasperengine;

// The Lua SpriteSheet (docs/specs/S44-aseprite-import.md R38, R51): a shared immutable sheet and
// the path it was loaded from; frames, tags and slices as plain tables (0-based frame indices)
namespace {

    struct LuaSpriteSheet {
        std::string path;
        std::shared_ptr<const SpriteSheetData> data;
    };

    luabridge::LuaRef luaSpriteSheetJson(lua_State* L, const nlohmann::json& value){
        if (value.is_null()){
            return luabridge::LuaRef(L);
        }
        LuaJson::push(L, value);
        return luabridge::LuaRef::fromStack(L);
    }

    luabridge::LuaRef luaSpriteSheetFrame(lua_State* L, const SpriteSheetData& sheet, int index){
        if (index < 0 || index >= sheet.frameCount()){
            return luabridge::LuaRef(L);
        }
        const SpriteFrame& f = sheet.frames[(size_t)index];
        luabridge::LuaRef t = luabridge::newTable(L);
        t["name"] = f.name;
        t["index"] = index;
        t["page"] = (int)f.page;
        t["rect"] = f.rect;
        t["sourceSize"] = f.sourceSize;
        t["offset"] = f.offset;
        t["pivot"] = f.pivot;
        t["border"] = f.border;
        t["durationMs"] = (int)f.durationMs;
        return t;
    }

    luabridge::LuaRef luaSpriteSheetTag(lua_State* L, const SpriteSheetData& sheet, const SpriteTag& tag){
        luabridge::LuaRef t = luabridge::newTable(L);
        t["name"] = tag.name;
        t["from"] = tag.from;
        t["to"] = tag.to;
        t["direction"] = std::string(spriteTagDirectionName(tag.direction));
        t["repeat"] = tag.repeat;
        // one pass (repeat 0) or the whole playback
        int ms = 0;
        for (int f : tag.playback()){
            if (f >= 0 && f < sheet.frameCount()) ms += (int)sheet.frames[(size_t)f].durationMs;
        }
        t["durationMs"] = ms;
        t["color"] = tag.color;
        t["userData"] = luaSpriteSheetJson(L, tag.userData);
        return t;
    }

    // a slice on a frame in the sheet's pixels (y down)
    luabridge::LuaRef luaSpriteSheetSlicePixels(lua_State* L, const SpriteSlice& slice, int frame){
        luabridge::LuaRef t = luabridge::newTable(L);
        t["name"] = slice.name;
        const SpriteSliceKey* key = slice.keyAt(frame);
        t["visible"] = key != nullptr;
        if (key){
            t["rect"] = key->bounds;
            if (key->hasCenter) t["center"] = key->center;
            if (key->hasPivot) t["pivot"] = key->pivot;
        }
        t["userData"] = luaSpriteSheetJson(L, slice.userData);
        return t;
    }

    // a slice on the sprite's shown frame in its local units
    luabridge::LuaRef luaSpriteSlice(lua_State* L, const Sprite& sprite, const SpriteSheetData& sheet, const SpriteSlice& slice){
        luabridge::LuaRef t = luabridge::newTable(L);
        t["name"] = slice.name;
        Rect bounds, center;
        Vector2 pivot;
        const bool visible = sprite.getSliceRect(slice.name, bounds, &center, &pivot);
        t["visible"] = visible;
        if (visible){
            t["rect"] = bounds;
            const int frame = std::clamp(sprite.getFrameIndex(), 0, std::max(0, sheet.frameCount() - 1));
            const SpriteSliceKey* key = slice.keyAt(frame);
            if (key && key->hasCenter) t["center"] = center;
            t["pivot"] = pivot;
        }
        t["userData"] = luaSpriteSheetJson(L, slice.userData);
        return t;
    }

    luabridge::LuaRef luaSpriteSheetList(lua_State* L, const std::vector<std::string>& names){
        luabridge::LuaRef t = luabridge::newTable(L);
        for (size_t i = 0; i < names.size(); i++) t[(int)i + 1] = names[i];
        return t;
    }

}

namespace {

// GameObject.instantiate(original [, ...]): original is a PrefabAsset, a prefab path or
// name, a prefab id, a GameObject or a script (self). Then:
//   (parent [, instantiateInWorldSpace])     parent: a GameObject or a script
//   (position, rotation [, parent])          world values
//   (scene [, position, rotation])           a prefab in that scene
// Returns the new GameObject (for a script, the copy's script of the same class), or nil.
// LineRenderer / TrailRenderer :setPosition(index, position) and :getPosition(index): 0-based
// like Unity; an index out of range raises an error naming the count
template<typename T>
int luaRendererSetPosition(lua_State* L, const char* className){
    auto self = luabridge::get<T*>(L, 1);
    if (!self || !*self){
        return luaL_error(L, "%s.setPosition: call it on a %s (renderer:setPosition(index, position))", className, className);
    }
    if (!luabridge::isInstance<Vector3>(L, 3)){
        // GameObject's setPosition(x, y[, z]) (the object's own position) keeps working
        if (lua_isnumber(L, 2) && lua_isnumber(L, 3)){
            if (lua_isnumber(L, 4)){
                (*self)->GameObject::setPosition((float)lua_tonumber(L, 2), (float)lua_tonumber(L, 3), (float)lua_tonumber(L, 4));
            }else{
                (*self)->GameObject::setPosition((float)lua_tonumber(L, 2), (float)lua_tonumber(L, 3));
            }
            return 0;
        }
        return luaL_error(L, "%s.setPosition: expected (index, Vector3), or the GameObject's (x, y[, z])", className);
    }
    if (!lua_isinteger(L, 2)){
        return luaL_error(L, "%s.setPosition: the index must be an integer (0-based)", className);
    }
    const lua_Integer index = lua_tointeger(L, 2);
    auto position = luabridge::get<Vector3>(L, 3);
    const int count = (*self)->getPositionCount();
    if (index < 0 || index >= count || !position){
        return luaL_error(L, "%s.setPosition: index %d is out of range: positionCount is %d (indices 0..%d)",
                          className, (int)index, count, count - 1);
    }
    (*self)->setPosition((int)index, *position);
    return 0;
}

template<typename T>
int luaRendererGetPosition(lua_State* L, const char* className){
    auto self = luabridge::get<T*>(L, 1);
    if (!self || !*self){
        return luaL_error(L, "%s.getPosition: call it on a %s (renderer:getPosition(index))", className, className);
    }
    if (!lua_isinteger(L, 2)){
        return luaL_error(L, "%s.getPosition: expected (index)", className);
    }
    const lua_Integer index = lua_tointeger(L, 2);
    const int count = (*self)->getPositionCount();
    if (index < 0 || index >= count){
        return luaL_error(L, "%s.getPosition: index %d is out of range: positionCount is %d (indices 0..%d)",
                          className, (int)index, count, count - 1);
    }
    if (!luabridge::push(L, (*self)->getPosition((int)index))){
        return luaL_error(L, "%s.getPosition: out of Lua stack", className);
    }
    return 1;
}

int luaLineSetPosition(lua_State* L){ return luaRendererSetPosition<LineRenderer>(L, "LineRenderer"); }

int luaLineGetPosition(lua_State* L){ return luaRendererGetPosition<LineRenderer>(L, "LineRenderer"); }

int luaTrailSetPosition(lua_State* L){ return luaRendererSetPosition<TrailRenderer>(L, "TrailRenderer"); }

int luaTrailGetPosition(lua_State* L){ return luaRendererGetPosition<TrailRenderer>(L, "TrailRenderer"); }

}

#ifndef DISABLE_LUA_BINDINGS
namespace {

    // Mesh:setGeometry's array `field` of the options table at `table`: VectorN values or a flat
    // list of numbers, `components` a vertex; nil leaves `out` empty. Raw reads only: nothing
    // here raises a Lua error while C++ values are alive
    void meshGeometryFloats(lua_State* L, int table, const char* field, int components, std::vector<float>& out){
        lua_getfield(L, table, field);
        const int list = lua_gettop(L);
        if (lua_isnil(L, list)){
            lua_pop(L, 1);
            return;
        }
        if (!lua_istable(L, list)){
            lua_pop(L, 1);
            throw std::runtime_error(std::string("Mesh:setGeometry: ") + field + " must be a list (Vector" + std::to_string(components) +
                                     " values or numbers)");
        }
        const lua_Integer count = (lua_Integer)lua_rawlen(L, list);
        out.reserve((size_t)count * (size_t)components);
        for (lua_Integer i = 1; i <= count; i++){
            lua_rawgeti(L, list, i);
            bool ok = true;
            if (lua_type(L, -1) == LUA_TNUMBER){
                out.push_back((float)lua_tonumber(L, -1));
            }else if (components == 2 && luabridge::isInstance<Vector2>(L, -1)){
                const Vector2 v = luabridge::Stack<Vector2>::get(L, -1).value();
                out.insert(out.end(), {v.x, v.y});
            }else if (components == 3 && luabridge::isInstance<Vector3>(L, -1)){
                const Vector3 v = luabridge::Stack<Vector3>::get(L, -1).value();
                out.insert(out.end(), {v.x, v.y, v.z});
            }else if (components == 4 && luabridge::isInstance<Vector4>(L, -1)){
                const Vector4 v = luabridge::Stack<Vector4>::get(L, -1).value();
                out.insert(out.end(), {v.x, v.y, v.z, v.w});
            }else{
                ok = false;
            }
            lua_pop(L, 1);
            if (!ok){
                lua_pop(L, 1);
                throw std::runtime_error(std::string("Mesh:setGeometry: ") + field + "[" + std::to_string((long long)i) + "] must be a Vector" +
                                         std::to_string(components) + " or a number");
            }
        }
        lua_pop(L, 1);
        if (out.size() % (size_t)components != 0){
            throw std::runtime_error(std::string("Mesh:setGeometry: ") + field + " has " + std::to_string(out.size()) + " numbers: " +
                                     std::to_string(components) + " a vertex");
        }
    }

    // Mesh:setGeometry{positions =, normals =, uvs =, colors =, indices =, dynamic =, reserve = {vertices =, indices =}}
    void luaMeshSetGeometry(Mesh* self, const luabridge::LuaRef& options, lua_State* L){
        if (!options.isTable()){
            throw std::runtime_error("Mesh:setGeometry: call it with a table, mesh:setGeometry{positions = {...}, indices = {...}}");
        }
        options.push(L);
        const int table = lua_gettop(L);
        std::vector<float> positionValues, normalValues, uvValues, colorValues;
        try{
            meshGeometryFloats(L, table, "positions", 3, positionValues);
            meshGeometryFloats(L, table, "normals", 3, normalValues);
            meshGeometryFloats(L, table, "uvs", 2, uvValues);
            meshGeometryFloats(L, table, "colors", 4, colorValues);
        }catch (...){
            lua_settop(L, table - 1);
            throw;
        }
        std::vector<uint32_t> indices;
        lua_getfield(L, table, "indices");
        if (lua_istable(L, -1)){
            const lua_Integer count = (lua_Integer)lua_rawlen(L, -1);
            indices.reserve((size_t)count);
            for (lua_Integer i = 1; i <= count; i++){
                lua_rawgeti(L, -1, i);
                const bool integer = lua_isinteger(L, -1) != 0;
                const lua_Integer value = integer ? lua_tointeger(L, -1) : -1;
                lua_pop(L, 1);
                if (value < 0 || value > (lua_Integer)std::numeric_limits<uint32_t>::max()){
                    lua_settop(L, table - 1);
                    throw std::runtime_error("Mesh:setGeometry: indices[" + std::to_string((long long)i) +
                                             "] must be an integer of 0 or more (indices are 0-based)");
                }
                indices.push_back((uint32_t)value);
            }
        }else if (!lua_isnil(L, -1)){
            lua_settop(L, table - 1);
            throw std::runtime_error("Mesh:setGeometry: indices must be a list of integers (0-based, three a triangle)");
        }
        lua_pop(L, 1);
        lua_getfield(L, table, "dynamic");
        const bool dynamic = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        unsigned int reserve[2] = {0, 0};
        lua_getfield(L, table, "reserve");
        if (lua_istable(L, -1)){
            const char* fields[2] = {"vertices", "indices"};
            for (int f = 0; f < 2; f++){
                lua_getfield(L, -1, fields[f]);
                const bool absent = lua_isnil(L, -1);
                const lua_Integer value = lua_isinteger(L, -1) ? lua_tointeger(L, -1) : -1;
                lua_pop(L, 1);
                if (!absent && (value < 0 || value > (lua_Integer)std::numeric_limits<uint32_t>::max())){
                    lua_settop(L, table - 1);
                    throw std::runtime_error(std::string("Mesh:setGeometry: reserve.") + fields[f] + " must be an integer of 0 or more");
                }
                reserve[f] = absent ? 0u : (unsigned int)value;
            }
        }else if (!lua_isnil(L, -1)){
            lua_settop(L, table - 1);
            throw std::runtime_error("Mesh:setGeometry: reserve must be a table, reserve = {vertices = 4096, indices = 8192}");
        }
        lua_settop(L, table - 1);

        std::vector<Vector3> positions(positionValues.size() / 3);
        for (size_t i = 0; i < positions.size(); i++) positions[i] = Vector3(positionValues[i * 3], positionValues[i * 3 + 1], positionValues[i * 3 + 2]);
        std::vector<Vector3> normals(normalValues.size() / 3);
        for (size_t i = 0; i < normals.size(); i++) normals[i] = Vector3(normalValues[i * 3], normalValues[i * 3 + 1], normalValues[i * 3 + 2]);
        std::vector<Vector2> uvs(uvValues.size() / 2);
        for (size_t i = 0; i < uvs.size(); i++) uvs[i] = Vector2(uvValues[i * 2], uvValues[i * 2 + 1]);
        std::vector<Vector4> colors(colorValues.size() / 4);
        for (size_t i = 0; i < colors.size(); i++)
            colors[i] = Vector4(colorValues[i * 4], colorValues[i * 4 + 1], colorValues[i * 4 + 2], colorValues[i * 4 + 3]);

        std::string error;
        if (!self->setGeometry(positions, normals, uvs, colors, indices, dynamic, error, reserve[0], reserve[1])){
            throw std::runtime_error("Mesh:setGeometry: " + error);
        }
    }

    // an Analytic effect raises no particle events (S49 R19): said once a system, when a script
    // first listens to one of them
    void warnAnalyticEvents(ParticleSystem& system){
        if (system.getEffectDocument().simulationMode != particles::SimulationMode::Analytic)
            return;
        static std::set<std::pair<const void*, Entity>> warned;
        if (!warned.insert({system.getScene(), system.getEntity()}).second)
            return;
        Log::warn("analytic_no_events: %s is Analytic: its particles raise no onParticleDeath, onCollision or sub-emitter events",
                  system.getName().c_str());
    }
}
#endif

void LuaBinding::registerGameObjectMeshClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS

    // Mesh:getMaterial: the submesh's material, a copy that knows the shader the submesh draws
    // with when the material names none (the mesh's customShader, else the scene default)
    static luabridge::LuaRef (*meshMaterial)(const Mesh*, unsigned int, lua_State*) =
        +[](const Mesh* self, unsigned int submesh, lua_State* L) -> luabridge::LuaRef {
            luabridge::LuaRef ref(L, self->getMaterial(submesh));
            // the mesh holding it (a part of a model made of parts)
            unsigned int local = submesh;
            const Mesh::MeshTarget target = self->findSubmesh(local, nullptr);
            if (target.mesh && local < target.mesh->numSubmeshes && target.mesh->submeshes[local].material.shader.empty() && self->getScene()) {
                const MeshComponent& mesh = *target.mesh;
                const std::string drawn = RenderSystem::getSubmeshShader(mesh, mesh.submeshes[local],
                    self->getScene()->getDefaultCustomShader(ShaderType::MESH));
                ref.push(L);
                LuaBinding::setMaterialDrawnShader(L, -1, drawn);
                lua_pop(L, 1);
            }
            return ref;
        };

    luabridge::getGlobalNamespace(L)
        .deriveClass<Mesh, GameObject>("Mesh")
        .addConstructor(sceneconstructors::ofScene<Mesh>(), sceneconstructors::ofEntity<Mesh>())
        .addProperty("enabled", &Mesh::isEnabled, &Mesh::setEnabled)
        .addFunction("setTexture", 
            luabridge::overload<const std::string&>(&Mesh::setTexture),
            luabridge::overload<const std::string&,TextureData>(&Mesh::setTexture),
            luabridge::overload<Framebuffer*>(&Mesh::setTexture),
            luabridge::overload<const Texture&>(&Mesh::setTexture))
        .addFunction("getTexture", &Mesh::getTexture)
        // the normal map (tangent-space, OpenGL green up; answers Light 2Ds with height > 0) of
        // submesh 0 or of a submesh; "" removes it
        .addFunction("setNormalTexture",
            luabridge::overload<const std::string&>(&Mesh::setNormalTexture),
            luabridge::overload<unsigned int, const std::string&>(&Mesh::setNormalTexture),
            luabridge::overload<const std::string&, TextureData>(&Mesh::setNormalTexture))
        .addFunction("getNormalTexture",
            luabridge::overload<>(&Mesh::getNormalTexture),
            luabridge::overload<unsigned int>(&Mesh::getNormalTexture))
        .addProperty("normalTexture", (std::string(Mesh::*)()const)&Mesh::getNormalTexture,
                     (void(Mesh::*)(const std::string&))&Mesh::setNormalTexture)
        .addProperty("color", &Mesh::getColor, (void(Mesh::*)(Vector4))&Mesh::setColor)
        .addFunction("setColor", 
            luabridge::overload<const float, const float, const float>(&Mesh::setColor),
            luabridge::overload<const float, const float, const float, const float>(&Mesh::setColor),
            luabridge::overload<Vector4>(&Mesh::setColor))
        .addProperty("alpha", &Mesh::getAlpha, &Mesh::setAlpha)
        // submesh 0's material, a copy whose shader values follow the shader the submesh draws with
        .addProperty("material", +[](const Mesh* self, lua_State* L) -> luabridge::LuaRef { return meshMaterial(self, 0, L); },
                     (void(Mesh::*)(const Material&))&Mesh::setMaterial)
        .addFunction("setMaterial", 
            luabridge::overload<const Material&>(&Mesh::setMaterial),
            luabridge::overload<unsigned int, const Material&>(&Mesh::setMaterial))
        .addFunction("getMaterial", 
            luabridge::overload<const Mesh*, lua_State*>(+[](const Mesh* self, lua_State* L) -> luabridge::LuaRef {
                return meshMaterial(self, 0, L);
            }),
            luabridge::overload<const Mesh*, unsigned int, lua_State*>(+[](const Mesh* self, unsigned int submesh, lua_State* L) -> luabridge::LuaRef {
                return meshMaterial(self, submesh, L);
            }))
        .addProperty("primitiveType", (PrimitiveType(Mesh::*)()const)&Mesh::getPrimitiveType, (void(Mesh::*)(PrimitiveType))&Mesh::setPrimitiveType)
        .addFunction("setPrimitiveType", 
            luabridge::overload<PrimitiveType>(&Mesh::setPrimitiveType),
            luabridge::overload<unsigned int, PrimitiveType>(&Mesh::setPrimitiveType))
        .addFunction("getPrimitiveType", 
            luabridge::overload<>(&Mesh::getPrimitiveType),
            luabridge::overload<unsigned int>(&Mesh::getPrimitiveType))
        .addProperty("faceCulling", (bool(Mesh::*)()const)&Mesh::isFaceCulling, (void(Mesh::*)(bool))&Mesh::setFaceCulling)
        .addFunction("setFaceCulling", 
            luabridge::overload<bool>(&Mesh::setFaceCulling),
            luabridge::overload<unsigned int, bool>(&Mesh::setFaceCulling))
        .addFunction("isFaceCulling", 
            luabridge::overload<>(&Mesh::isFaceCulling),
            luabridge::overload<unsigned int>(&Mesh::isFaceCulling))
        .addProperty("castShadowsWithTexture", (bool(Mesh::*)()const)&Mesh::isCastShadowsWithTexture, (void(Mesh::*)(bool))&Mesh::setCastShadowsWithTexture)
        .addFunction("setCastShadowsWithTexture", 
            luabridge::overload<bool>(&Mesh::setCastShadowsWithTexture),
            luabridge::overload<unsigned int, bool>(&Mesh::setCastShadowsWithTexture))
        .addFunction("isCastShadowsWithTexture", 
            luabridge::overload<>(&Mesh::isCastShadowsWithTexture),
            luabridge::overload<unsigned int>(&Mesh::isCastShadowsWithTexture))
        .addProperty("cullingMode", &Mesh::getCullingMode, &Mesh::setCullingMode)
        .addProperty("windingOrder", &Mesh::getWindingOrder, &Mesh::setWindingOrder)
        .addFunction("getAABB", &Mesh::getAABB)
        .addFunction("getVerticesAABB", &Mesh::getVerticesAABB)
        .addFunction("getWorldAABB", &Mesh::getWorldAABB)
        .addFunction("getNumSubmeshes", &Mesh::getNumSubmeshes)
        .addProperty("vertexCount", &Mesh::getVertexCount)
        .addFunction("setGeometry", &luaMeshSetGeometry)
        .addProperty("receiveLights", &Mesh::isReceiveLights, &Mesh::setReceiveLights)
        .addProperty("receiveIBL", &Mesh::isReceiveIBL, &Mesh::setReceiveIBL)
        .addProperty("castShadows", &Mesh::isCastShadows, &Mesh::setCastShadows)
        .addProperty("staticShadowCaster", &Mesh::isStaticShadowCaster, &Mesh::setStaticShadowCaster)
        .addProperty("receiveShadows", &Mesh::isReceiveShadows, &Mesh::setReceiveShadows)
        // baked dynamic lighting (S105 R14), set in the editor
        .addProperty("contributeBakedLighting", &Mesh::isContributeBakedLighting)
        .addProperty("lightmapScale", &Mesh::getLightmapScale)
        // docs/specs/baked-probes-and-indirect.md R57
        .addProperty("lightProbeUsage", &Mesh::getLightProbeUsage, &Mesh::setLightProbeUsage)
        .addProperty("lodEnabled", &Mesh::isLodEnabled, &Mesh::setLodEnabled)
        .addProperty("lodBias", &Mesh::getLodBias, &Mesh::setLodBias)
        .addProperty("allowGpuInstancing", &Mesh::isAllowGpuInstancing, &Mesh::setAllowGpuInstancing)
        .addProperty("renderOnTop", &Mesh::isRenderOnTop, &Mesh::setRenderOnTop)
        .addProperty("fadeMode", &Mesh::getLodFadeMode, &Mesh::setLodFadeMode)
        .addProperty("animateCrossFade", &Mesh::isLodAnimateCrossFading, &Mesh::setLodAnimateCrossFading)
        .addProperty("fadeTransitionWidth", &Mesh::getLodFadeTransitionWidth, &Mesh::setLodFadeTransitionWidth)
        .addProperty("cullBelow", &Mesh::getLodCullBelow, &Mesh::setLodCullBelow)
        .addFunction("forceLod", &Mesh::forceLod)
        .addProperty("forcedLod", &Mesh::getForcedLod)
        .addProperty("currentLod", &Mesh::getCurrentLod)
        .addProperty("renderInReflectionProbes", &Mesh::isRenderInReflectionProbes, &Mesh::setRenderInReflectionProbes)
        .addProperty("shadowsBillboard", &Mesh::isShadowsBillboard, &Mesh::setShadowsBillboard)
        .addProperty("transparent", &Mesh::isTransparent, &Mesh::setTransparent)
        .addProperty("autoTransparency", &Mesh::isAutoTransparency, &Mesh::setAutoTransparency)
        .addProperty("customShader", &Mesh::getCustomShader, &Mesh::setCustomShader)
        .addProperty("customDepthShader", &Mesh::getCustomDepthShader, &Mesh::setCustomDepthShader)
        // the .mesh asset its geometry comes from ("meshes/rock.mesh"), read at once; "" keeps the
        // geometry as the mesh's own
        .addProperty("meshAsset", &Mesh::getMeshAsset, &Mesh::setMeshAsset)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&Mesh::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&Mesh::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&Mesh::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Mesh::setShaderUniform))
        .addFunction("getShaderUniform", &Mesh::getShaderUniform)
        .addFunction("removeShaderUniform", &Mesh::removeShaderUniform)
        .addFunction("setAsMirror",
            luabridge::overload<>(&Mesh::setAsMirror),
            luabridge::overload<Vector3>(&Mesh::setAsMirror))
        .addFunction("removeMirror", &Mesh::removeMirror)
        .addFunction("isMirror", &Mesh::isMirror)
        .addFunction("createInstancedMesh", &Mesh::createInstancedMesh)
        .addFunction("removeInstancedMesh", &Mesh::removeInstancedMesh)
        .addFunction("hasInstancedMesh", &Mesh::hasInstancedMesh)
        .addFunction("setInstancedBillboard", (void(Mesh::*)(bool, bool))&Mesh::setInstancedBillboard)
        .addProperty("instancedBillboard", &Mesh::isInstancedBillboard, (void(Mesh::*)(bool))&Mesh::setInstancedBillboard)
        .addProperty("instancedCylindricalBillboard", &Mesh::isInstancedCylindricalBillboard, &Mesh::setInstancedCylindricalBillboard)
        .addProperty("maxInstances", &Mesh::getMaxInstances, &Mesh::setMaxInstances)
        .addProperty("distanceFade", &Mesh::isDistanceFade, &Mesh::setDistanceFade)
        .addFunction("setFadeRange", &Mesh::setFadeRange)
        .addProperty("fadeStart", &Mesh::getFadeStart, &Mesh::setFadeStart)
        .addProperty("fadeEnd", &Mesh::getFadeEnd, &Mesh::setFadeEnd)
        .addFunction("setNearFadeRange", &Mesh::setNearFadeRange)
        .addProperty("nearFadeStart", &Mesh::getNearFadeStart, &Mesh::setNearFadeStart)
        .addProperty("nearFadeEnd", &Mesh::getNearFadeEnd, &Mesh::setNearFadeEnd)
        .addProperty("cullDistance", &Mesh::getCullDistance, &Mesh::setCullDistance)
        .addProperty("cullInstances", &Mesh::isCullInstances, &Mesh::setCullInstances)
        .addFunction("addInstance",
            luabridge::overload<InstanceData>(&Mesh::addInstance),
            luabridge::overload<Vector3>(&Mesh::addInstance),
            luabridge::overload<float, float, float>(&Mesh::addInstance),
            luabridge::overload<Vector3, Quaternion, Vector3>(&Mesh::addInstance),
            luabridge::overload<Vector3, Quaternion, Vector3, Vector4>(&Mesh::addInstance),
            luabridge::overload<Vector3, Quaternion, Vector3, Vector4, Rect>(&Mesh::addInstance))
        .addFunction("getInstance", &Mesh::getInstance)
        .addFunction("updateInstance",
            luabridge::overload<size_t, InstanceData>(&Mesh::updateInstance),
            luabridge::overload<size_t, Vector3>(&Mesh::updateInstance),
            luabridge::overload<size_t, float, float, float>(&Mesh::updateInstance),
            luabridge::overload<size_t, Vector3, Quaternion, Vector3>(&Mesh::updateInstance),
            luabridge::overload<size_t, Vector3, Quaternion, Vector3, Vector4>(&Mesh::updateInstance),
            luabridge::overload<size_t, Vector3, Quaternion, Vector3, Vector4, Rect>(&Mesh::updateInstance))
        .addFunction("removeInstance", &Mesh::removeInstance)
        .addFunction("isInstanceVisible", &Mesh::isInstanceVisible)
        .addFunction("setInstanceVisible", &Mesh::setInstanceVisible)
        .addFunction("updateInstances", &Mesh::updateInstances)
        .addFunction("getNumInstances", &Mesh::getNumInstances)
        .addFunction("clearInstances", &Mesh::clearInstances)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Primitive, Mesh>("Primitive")
        .addConstructor(sceneconstructors::ofScene<Primitive>(), sceneconstructors::ofEntity<Primitive>())
        .addFunction("createPlane", 
            luabridge::overload<float, float>(&Primitive::createPlane),
            luabridge::overload<float, float, unsigned int>(&Primitive::createPlane))
        .addFunction("createGrid",
            luabridge::overload<float, float, unsigned int>(&Primitive::createGrid),
            luabridge::overload<float, float, unsigned int, unsigned int>(&Primitive::createGrid))
        .addFunction("createWall", 
            luabridge::overload<float, float>(&Primitive::createWall),
            luabridge::overload<float, float, unsigned int>(&Primitive::createWall))
        .addFunction("createBox", 
            luabridge::overload<float, float, float>(&Primitive::createBox),
            luabridge::overload<float, float, float, unsigned int>(&Primitive::createBox))
        .addFunction("createSphere", 
            luabridge::overload<float>(&Primitive::createSphere),
            luabridge::overload<float, unsigned int, unsigned int>(&Primitive::createSphere))
        .addFunction("createCylinder", 
            luabridge::overload<float, float>(&Primitive::createCylinder),
            luabridge::overload<float, float, float>(&Primitive::createCylinder),
            luabridge::overload<float, float, unsigned int, unsigned int>(&Primitive::createCylinder),
            luabridge::overload<float, float, float, unsigned int, unsigned int>(&Primitive::createCylinder))
        .addFunction("createCapsule", 
            luabridge::overload<float, float>(&Primitive::createCapsule),
            luabridge::overload<float, float, float>(&Primitive::createCapsule),
            luabridge::overload<float, float, unsigned int, unsigned int>(&Primitive::createCapsule),
            luabridge::overload<float, float, float, unsigned int, unsigned int>(&Primitive::createCapsule))
        .addFunction("createTorus", 
            luabridge::overload<float, float>(&Primitive::createTorus),
            luabridge::overload<float, float, unsigned int, unsigned int>(&Primitive::createTorus))
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Mirror, Primitive>("Mirror")
        .addConstructor(sceneconstructors::ofScene<Mirror>(), sceneconstructors::ofEntity<Mirror>())
        .addProperty("normal", &Mirror::getNormal, (void(Mirror::*)(Vector3))&Mirror::setNormal)
        .addFunction("setNormal", (void(Mirror::*)(const float, const float, const float))&Mirror::setNormal)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Lattice, GameObject>("Lattice")
        .addConstructor(sceneconstructors::ofScene<Lattice>(), sceneconstructors::ofEntity<Lattice>())
        .addProperty("enabled", &Lattice::isEnabled, &Lattice::setEnabled)
        .addFunction("getLatticeComponent", &Lattice::getLatticeComponent)
        .addFunction("setResolution", &Lattice::setResolution)
        .addFunction("getResolution", &Lattice::getResolution)
        .addFunction("getResolutionX", &Lattice::getResolutionX)
        .addFunction("getResolutionY", &Lattice::getResolutionY)
        .addFunction("getResolutionZ", &Lattice::getResolutionZ)
        .addFunction("getPointCount", &Lattice::getPointCount)
        .addFunction("getPointIndex", &Lattice::getPointIndex)
        .addFunction("getOffset", &Lattice::getOffset)
        .addFunction("setOffset", &Lattice::setOffset)
        .addFunction("getOffsetAt", &Lattice::getOffsetAt)
        .addFunction("setOffsetAt", &Lattice::setOffsetAt)
        .addFunction("getRestPosition", &Lattice::getRestPosition)
        .addFunction("getPointPosition", &Lattice::getPointPosition)
        .addFunction("setPointPosition", &Lattice::setPointPosition)
        .addFunction("getPointWorldPosition", &Lattice::getPointWorldPosition)
        .addFunction("setPointWorldPosition", &Lattice::setPointWorldPosition)
        .addFunction("resetOffsets", &Lattice::resetOffsets)
        .addProperty("interpolation", &Lattice::getInterpolation, &Lattice::setInterpolation)
        .addFunction("setInterpolation", &Lattice::setInterpolation)
        .addProperty("outside", &Lattice::getOutside, &Lattice::setOutside)
        .addFunction("setOutside", &Lattice::setOutside)
        .addProperty("fadeDistance", &Lattice::getFadeDistance, &Lattice::setFadeDistance)
        .addFunction("setFadeDistance", &Lattice::setFadeDistance)
        .addFunction("applyPreset",
            luabridge::overload<Lattice*, const std::string&, const std::string&, float>(+[](Lattice* self, const std::string& name, const std::string& axis, float amount) -> bool {
                return self->applyPreset(name, axis, amount);
            }),
            luabridge::overload<const std::string&, const std::string&, float, const std::string&>(&Lattice::applyPreset))
        .addFunction("savePose", &Lattice::savePose)
        .addFunction("hasPose", &Lattice::hasPose)
        .addFunction("removePose", &Lattice::removePose)
        .addFunction("applyPose",
            luabridge::overload<Lattice*, const std::string&>(+[](Lattice* self, const std::string& name) -> bool {
                return self->applyPose(name);
            }),
            luabridge::overload<const std::string&, float>(&Lattice::applyPose))
        .addFunction("tweenToPose",
            luabridge::overload<Lattice*, const std::string&, float>(+[](Lattice* self, const std::string& name, float duration) -> bool {
                return self->tweenToPose(name, duration);
            }),
            luabridge::overload<const std::string&, float, EaseType>(&Lattice::tweenToPose))
        .addFunction("tweenToRest",
            luabridge::overload<Lattice*, float>(+[](Lattice* self, float duration) {
                self->tweenToRest(duration);
            }),
            luabridge::overload<float, EaseType>(&Lattice::tweenToRest))
        .addFunction("isTweening", &Lattice::isTweening)
        .addFunction("stopTween", &Lattice::stopTween)
        .addProperty("jiggle", &Lattice::isJiggle, &Lattice::setJiggle)
        .addFunction("setJiggle", &Lattice::setJiggle)
        .addProperty("jiggleStiffness", &Lattice::getJiggleStiffness, &Lattice::setJiggleStiffness)
        .addFunction("setJiggleStiffness", &Lattice::setJiggleStiffness)
        .addProperty("jiggleDamping", &Lattice::getJiggleDamping, &Lattice::setJiggleDamping)
        .addFunction("setJiggleDamping", &Lattice::setJiggleDamping)
        .addProperty("jiggleInertia", &Lattice::getJiggleInertia, &Lattice::setJiggleInertia)
        .addFunction("setJiggleInertia", &Lattice::setJiggleInertia)
        .addProperty("jiggleAnchor", &Lattice::getJiggleAnchor, &Lattice::setJiggleAnchor)
        .addFunction("setJiggleAnchor", &Lattice::setJiggleAnchor)
        .addProperty("jiggleMaxOffset", &Lattice::getJiggleMaxOffset, &Lattice::setJiggleMaxOffset)
        .addFunction("setJiggleMaxOffset", &Lattice::setJiggleMaxOffset)
        .addFunction("isJiggleSleeping", &Lattice::isJiggleSleeping)
        .addFunction("getJiggleOffset", &Lattice::getJiggleOffset)
        .addFunction("resetJiggle", &Lattice::resetJiggle)
        .addFunction("poke", &Lattice::poke)
        .addFunction("pokeAt", &Lattice::pokeAt)
        .addFunction("deformPoint", &Lattice::deformPoint)
        // a GameObject (any wrapper) or an entity
        .addFunction("bind",
            luabridge::overload<Lattice*, Entity>(+[](Lattice* self, Entity target) -> bool {
                return self->bind(target);
            }),
            luabridge::overload<Entity, float>(&Lattice::bind),
            luabridge::overload<Lattice*, EntityHandle*>(+[](Lattice* self, EntityHandle* target) -> bool {
                return self->bind(target);
            }),
            luabridge::overload<EntityHandle*, float>(&Lattice::bind))
        .addFunction("unbind",
            luabridge::overload<Entity>(&Lattice::unbind),
            luabridge::overload<EntityHandle*>(&Lattice::unbind))
        // every arity of addFollower(follower, rest [, applyPosition, applyRotation, applyScale,
        // weight]): LuaBridge picks an overload by its exact argument count
        .addFunction("addFollower",
            luabridge::overload<Lattice*, Entity, Entity>(+[](Lattice* self, Entity follower, Entity rest) -> bool {
                return self->addFollower(follower, rest);
            }),
            luabridge::overload<Lattice*, Entity, Entity, bool>(+[](Lattice* self, Entity follower, Entity rest, bool position) -> bool {
                return self->addFollower(follower, rest, position);
            }),
            luabridge::overload<Lattice*, Entity, Entity, bool, bool>(+[](Lattice* self, Entity follower, Entity rest, bool position, bool rotation) -> bool {
                return self->addFollower(follower, rest, position, rotation);
            }),
            luabridge::overload<Lattice*, Entity, Entity, bool, bool, bool>(+[](Lattice* self, Entity follower, Entity rest, bool position, bool rotation, bool scale) -> bool {
                return self->addFollower(follower, rest, position, rotation, scale);
            }),
            luabridge::overload<Entity, Entity, bool, bool, bool, float>(&Lattice::addFollower),
            luabridge::overload<Lattice*, EntityHandle*, EntityHandle*>(+[](Lattice* self, EntityHandle* follower, EntityHandle* rest) -> bool {
                return self->addFollower(follower, rest);
            }),
            luabridge::overload<Lattice*, EntityHandle*, EntityHandle*, bool>(+[](Lattice* self, EntityHandle* follower, EntityHandle* rest, bool position) -> bool {
                return self->addFollower(follower, rest, position);
            }),
            luabridge::overload<Lattice*, EntityHandle*, EntityHandle*, bool, bool>(+[](Lattice* self, EntityHandle* follower, EntityHandle* rest, bool position, bool rotation) -> bool {
                return self->addFollower(follower, rest, position, rotation);
            }),
            luabridge::overload<Lattice*, EntityHandle*, EntityHandle*, bool, bool, bool>(+[](Lattice* self, EntityHandle* follower, EntityHandle* rest, bool position, bool rotation, bool scale) -> bool {
                return self->addFollower(follower, rest, position, rotation, scale);
            }),
            luabridge::overload<EntityHandle*, EntityHandle*, bool, bool, bool, float>(&Lattice::addFollower))
        .addFunction("removeFollower",
            luabridge::overload<Entity>(&Lattice::removeFollower),
            luabridge::overload<EntityHandle*>(&Lattice::removeFollower))
        .addFunction("getModifierComponent", &Lattice::getModifierComponent)
        .addFunction("getFollowerComponent", &Lattice::getFollowerComponent)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<TerrainSurfaceLayer>("TerrainSurfaceLayer")
        .addConstructor <void (*) (void)> ()
        .addProperty("pbr", &TerrainSurfaceLayer::pbr, &TerrainSurfaceLayer::pbr)
        .addProperty("colorTexture", &TerrainSurfaceLayer::colorTexture, &TerrainSurfaceLayer::colorTexture)
        .addProperty("normalTexture", &TerrainSurfaceLayer::normalTexture, &TerrainSurfaceLayer::normalTexture)
        .addProperty("roughnessTexture", &TerrainSurfaceLayer::roughnessTexture, &TerrainSurfaceLayer::roughnessTexture)
        .addProperty("metallicTexture", &TerrainSurfaceLayer::metallicTexture, &TerrainSurfaceLayer::metallicTexture)
        .addProperty("occlusionTexture", &TerrainSurfaceLayer::occlusionTexture, &TerrainSurfaceLayer::occlusionTexture)
        .addProperty("heightTexture", &TerrainSurfaceLayer::heightTexture, &TerrainSurfaceLayer::heightTexture)
        .addProperty("colorFactor", &TerrainSurfaceLayer::colorFactor, &TerrainSurfaceLayer::colorFactor)
        .addProperty("normalStrength", &TerrainSurfaceLayer::normalStrength, &TerrainSurfaceLayer::normalStrength)
        .addProperty("roughnessFactor", &TerrainSurfaceLayer::roughnessFactor, &TerrainSurfaceLayer::roughnessFactor)
        .addProperty("metallicFactor", &TerrainSurfaceLayer::metallicFactor, &TerrainSurfaceLayer::metallicFactor)
        .addProperty("occlusionStrength", &TerrainSurfaceLayer::occlusionStrength, &TerrainSurfaceLayer::occlusionStrength)
        .addProperty("uvScale", &TerrainSurfaceLayer::uvScale, &TerrainSurfaceLayer::uvScale)
        .addProperty("uvOffset", &TerrainSurfaceLayer::uvOffset, &TerrainSurfaceLayer::uvOffset)
        .addProperty("stochasticTiling", &TerrainSurfaceLayer::stochasticTiling, &TerrainSurfaceLayer::stochasticTiling)
        .addProperty("stochasticCellSize", &TerrainSurfaceLayer::stochasticCellSize, &TerrainSurfaceLayer::stochasticCellSize)
        .addProperty("stochasticBlendSharpness", &TerrainSurfaceLayer::stochasticBlendSharpness, &TerrainSurfaceLayer::stochasticBlendSharpness)
        .addProperty("stochasticContrast", &TerrainSurfaceLayer::stochasticContrast, &TerrainSurfaceLayer::stochasticContrast)
        .addProperty("stochasticRotation", &TerrainSurfaceLayer::stochasticRotation, &TerrainSurfaceLayer::stochasticRotation)
        // hex tiling of the flat projection (anti-repetition), and how far a tile may turn (0..1)
        .addProperty("hexTiling", &TerrainSurfaceLayer::hexTiling, &TerrainSurfaceLayer::hexTiling)
        .addProperty("hexRotation", &TerrainSurfaceLayer::hexRotation, &TerrainSurfaceLayer::hexRotation)
        // Auto is the Quality tier's projection, Flat Only never reads a side plane (T3 R11)
        .addProperty("cliffProjection", &TerrainSurfaceLayer::cliffProjection, &TerrainSurfaceLayer::cliffProjection)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Terrain, Mesh>("Terrain")
        .addConstructor(sceneconstructors::ofScene<Terrain>(), sceneconstructors::ofEntity<Terrain>())
        .addProperty("enabled", &Terrain::isEnabled, &Terrain::setEnabled)
        // T3 R48: the material's Quality and features
        .addProperty("terrainQuality", &Terrain::getTerrainQuality, &Terrain::setTerrainQuality)
        .addProperty("effectiveQuality", &Terrain::getEffectiveQuality)
        .addProperty("limitLayersPerPixel", &Terrain::isLimitLayersPerPixel, &Terrain::setLimitLayersPerPixel)
        .addProperty("offscreenShadows", &Terrain::getOffscreenShadows, &Terrain::setOffscreenShadows)
        .addProperty("macroMode", &Terrain::getMacroMode, &Terrain::setMacroMode)
        .addProperty("macroScale", &Terrain::getMacroScale, &Terrain::setMacroScale)
        .addProperty("macroStrength", &Terrain::getMacroStrength, &Terrain::setMacroStrength)
        .addProperty("resampleEnabled", &Terrain::isResampleEnabled, &Terrain::setResampleEnabled)
        .addProperty("resampleNear", &Terrain::getResampleNear, &Terrain::setResampleNear)
        .addProperty("resampleFar", &Terrain::getResampleFar, &Terrain::setResampleFar)
        .addProperty("heightBlendSharpness", &Terrain::getHeightBlendSharpness, &Terrain::setHeightBlendSharpness)
        .addProperty("macroNormal", &Terrain::isMacroNormal, &Terrain::setMacroNormal)
        .addFunction("setHoleMap", &Terrain::setHoleMap)
        .addFunction("getHoleMapPath", &Terrain::getHoleMapPath)
        .addFunction("setHeightMap", (void(Terrain::*)(const std::string&))&Terrain::setHeightMap)
        .addFunction("setBlendMap", (void(Terrain::*)(const std::string&))&Terrain::setBlendMap)
        .addFunction("setBlendMapIndex", (void(Terrain::*)(unsigned int, const std::string&))&Terrain::setBlendMap)
        .addFunction("setTextureLayer", &Terrain::setTextureLayer)
        .addFunction("setTextureDetailRed", (void(Terrain::*)(const std::string&))&Terrain::setTextureDetailRed)
        .addFunction("setTextureDetailGreen", (void(Terrain::*)(const std::string&))&Terrain::setTextureDetailGreen)
        .addFunction("setTextureDetailBlue", (void(Terrain::*)(const std::string&))&Terrain::setTextureDetailBlue)
        .addFunction("setSurfaceLayer", &Terrain::setSurfaceLayer)
        .addFunction("getSurfaceLayer", &Terrain::getSurfaceLayer)
        .addFunction("setLayerFromMaterial", &Terrain::setLayerFromMaterial)
        .addFunction("removeSurfaceLayer", &Terrain::removeSurfaceLayer)
        .addFunction("getNumLayers", &Terrain::getNumLayers)
        .addProperty("size", &Terrain::getSize, &Terrain::setSize)
        .addProperty("maxHeight", &Terrain::getMaxHeight, &Terrain::setMaxHeight)
        .addProperty("resolution", &Terrain::getResolution, &Terrain::setResolution)
        .addProperty("textureBaseTiles", &Terrain::getTextureBaseTiles, &Terrain::setTextureBaseTiles)
        .addProperty("textureDetailTiles", &Terrain::getTextureDetailTiles, &Terrain::setTextureDetailTiles)
        .addProperty("rootGridSize", &Terrain::getRootGridSize, &Terrain::setRootGridSize)
        .addProperty("levels", &Terrain::getLevels, &Terrain::setLevels)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Bone, GameObject>("Bone")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Tilemap, Mesh>("Tilemap")
        .addConstructor(sceneconstructors::ofScene<Tilemap>(), sceneconstructors::ofEntity<Tilemap>())
        .addProperty("enabled", &Tilemap::isEnabled, &Tilemap::setEnabled)
        .addFunction("findRectByString", &Tilemap::findRectByString)
        .addFunction("findTileByString", &Tilemap::findTileByString)
        .addProperty("textureScaleFactor", &Tilemap::getTextureScaleFactor, &Tilemap::setTextureScaleFactor)
        .addProperty("pixelsPerUnit", &Tilemap::getPixelsPerUnit, &Tilemap::setPixelsPerUnit)
        .addFunction("addRect", 
            luabridge::overload<int, const std::string&, const std::string&, TextureFilter, Rect>(&Tilemap::addRect),
            luabridge::overload<int, const std::string&, const std::string&, Rect>(&Tilemap::addRect),
            luabridge::overload<int, const std::string&, Rect>(&Tilemap::addRect),
            luabridge::overload<const std::string&, float, float, float, float>(&Tilemap::addRect),
            luabridge::overload<float, float, float, float>(&Tilemap::addRect),
            luabridge::overload<Rect>(&Tilemap::addRect))
        .addFunction("removeRect", 
            luabridge::overload<int>(&Tilemap::removeRect),
            luabridge::overload<const std::string&>(&Tilemap::removeRect))
        .addFunction("clearRects", &Tilemap::clearRects)
        .addFunction("getRect", 
            luabridge::overload<int>(&Tilemap::getRect),
            luabridge::overload<const std::string&>(&Tilemap::getRect))
        .addFunction("addTile", 
            luabridge::overload<int, const std::string&, int, Vector2, float, float>(&Tilemap::addTile),
            luabridge::overload<const std::string&, int, Vector2, float, float>(&Tilemap::addTile),
            luabridge::overload<int, Vector2, float, float>(&Tilemap::addTile),
            luabridge::overload<const std::string&, const std::string&, Vector2, float, float>(&Tilemap::addTile),
            luabridge::overload<const std::string&, Vector2, float, float>(&Tilemap::addTile))
        .addFunction("removeTile", 
            luabridge::overload<int>(&Tilemap::removeTile),
            luabridge::overload<const std::string&>(&Tilemap::removeTile))
        .addFunction("clearTiles", &Tilemap::clearTiles)
        .addFunction("getTile", 
            luabridge::overload<int>(&Tilemap::getTile),
            luabridge::overload<const std::string&>(&Tilemap::getTile))
        .addProperty("reserveTiles", &Tilemap::getReserveTiles, &Tilemap::setReserveTiles)
        .addFunction("getWidth", &Tilemap::getWidth)
        .addFunction("getHeight", &Tilemap::getHeight)
        .addFunction("clearAll", &Tilemap::clearAll)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Model, Mesh>("Model")
        .addConstructor(sceneconstructors::ofScene<Model>(), sceneconstructors::ofEntity<Model>())
        .addProperty("enabled", &Model::isEnabled, &Model::setEnabled)
        .addFunction("loadOBJ", &Model::loadOBJ)
        .addFunction("loadGLTF", &Model::loadGLTF)
        .addFunction("loadModel", &Model::loadModel)
        .addProperty("filename", &Model::getFilename)
        .addProperty("preserveHierarchy", &Model::isPreserveHierarchy, &Model::setPreserveHierarchy)
        // Removed Parts (#1061): a table of node paths, read by the next load (set it before loadModel)
        .addProperty("removedParts",
            +[](const Model* self, lua_State* L) -> luabridge::LuaRef {
                luabridge::LuaRef table = luabridge::newTable(L);
                const std::vector<std::string> parts = self->getRemovedParts();
                for (size_t i = 0; i < parts.size(); i++) table[(int)i + 1] = parts[i];
                return table;
            },
            +[](Model* self, lua_State* L) {
                // read off the stack without a LuaRef: luaL_error longjmps over its destructor
                const int index = lua_gettop(L);
                if (!lua_istable(L, index)){
                    luaL_error(L, "Model.removedParts: a table of node paths (strings)");
                    return;
                }
                const lua_Integer count = (lua_Integer)lua_rawlen(L, index);
                // checked before any C++ object holds memory, for the same reason
                for (lua_Integer i = 1; i <= count; i++){
                    lua_rawgeti(L, index, i);
                    const bool text = lua_type(L, -1) == LUA_TSTRING;
                    lua_pop(L, 1);
                    if (!text){
                        luaL_error(L, "Model.removedParts: element %d is not a string (a node path)", (int)i);
                        return;
                    }
                }
                std::vector<std::string> parts;
                for (lua_Integer i = 1; i <= count; i++){
                    lua_rawgeti(L, index, i);
                    parts.emplace_back(lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
                self->setRemovedParts(parts);
            })
        // Wear on Skeleton: the GameObject whose Model's bones the skins use (set: a GameObject or its id); nil: its own
        .addProperty("rootBoneSource",
            +[](const Model* self, lua_State* L) -> luabridge::LuaRef {
                const Entity source = self->getRootBoneSource();
                if (source == NULL_ENTITY || !self->getScene()->isEntityCreated(source)) return luabridge::LuaRef(L);
                return luabridge::LuaRef(L, GameObject(self->getScene(), source));
            },
            +[](Model* self, lua_State* L) {
                // the assigned value is on the top of the stack, read without a LuaRef: luaL_error
                // longjmps over its destructor (Lua is built as C) and its registry slot stayed taken
                const int index = lua_gettop(L);
                Entity source = NULL_ENTITY;
                if (lua_type(L, index) == LUA_TNUMBER){
                    source = (Entity)lua_tointeger(L, index);
                }else if (!lua_isnil(L, index)){
                    if (luabridge::isInstance<EntityHandle>(L, index)){
                        auto handle = luabridge::get<EntityHandle*>(L, index);
                        if (handle && handle.value()) source = handle.value()->getEntity();
                    }
                    if (source == NULL_ENTITY){
                        luaL_error(L, "Model.rootBoneSource: a GameObject, its id or nil");
                        return;
                    }
                }
                self->setRootBoneSource(source);
            })
        .addFunction("getUnmatchedBones", +[](const Model* self, lua_State* L) -> luabridge::LuaRef {
            luabridge::LuaRef table = luabridge::newTable(L);
            const std::vector<std::string> names = self->getUnmatchedBones();
            for (size_t i = 0; i < names.size(); i++) table[(int)i + 1] = names[i];
            return table;
        })
        .addFunction("getAnimationCount", &Model::getAnimationCount)
        .addFunction("getAnimation", &Model::getAnimation)
        .addFunction("findAnimation", &Model::findAnimation)
        .addFunction("playAnimation",
            luabridge::overload<int>(&Model::playAnimation),
            luabridge::overload<int, float>(&Model::playAnimation),
            luabridge::overload<const std::string&>(&Model::playAnimation),
            luabridge::overload<const std::string&, float>(&Model::playAnimation))
        .addFunction("stopAnimations", &Model::stopAnimations)
        .addFunction("getBone",
            luabridge::overload<int>(&Model::getBone),
            luabridge::overload<const std::string&>(&Model::getBone))
        .addFunction("getMorphWeight", 
            luabridge::overload<int>(&Model::getMorphWeight),
            luabridge::overload<const std::string&>(&Model::getMorphWeight))
        .addFunction("setMorphWeight", 
            luabridge::overload<int, float>(&Model::setMorphWeight),
            luabridge::overload<const std::string&, float>(&Model::setMorphWeight))
        .addFunction("resetToBindPose", &Model::resetToBindPose)
        .addFunction("getPoseAnimator", &Model::getPoseAnimator)
        .addFunction("getHumanoidInfo", +[](const Model* self, lua_State* L) -> luabridge::LuaRef {
            const ModelHumanoidInfo info = self->getHumanoidInfo();
            if (!info.valid) return luabridge::LuaRef(L);
            luabridge::LuaRef table = luabridge::newTable(L);
            table["humanoid"] = info.humanoid;
            table["animationType"] = info.animationType;
            table["humanScale"] = info.humanScale;
            luabridge::LuaRef missing = luabridge::newTable(L);
            for (size_t i = 0; i < info.missing.size(); i++) missing[(int)i + 1] = info.missing[i];
            table["missing"] = missing;
            table["extraMapped"] = info.extraMapped;
            if (!info.error.empty()) table["error"] = info.error;
            return table;
        })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<MeshPolygon, Mesh>("MeshPolygon")
        .addConstructor(sceneconstructors::ofScene<MeshPolygon>(), sceneconstructors::ofEntity<MeshPolygon>())
        .addFunction("addVertex", 
            luabridge::overload<Vector3>(&MeshPolygon::addVertex),
            luabridge::overload<float, float>(&MeshPolygon::addVertex))
        .addProperty("width", [] (MeshPolygon* self) -> int { return self->getWidth(); })
        .addProperty("height", [] (MeshPolygon* self) -> int { return self->getHeight(); })
        .addProperty("flipY", &MeshPolygon::isFlipY, &MeshPolygon::setFlipY)
        .endClass();

    // the frame's particle events (main thread, after the simulation): arrays of plain tables
    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(const std::vector<ParticleCollisionInfo>&)>>("FunctionSubscribe_V_ParticleCollisions")
        .addFunction("add", (bool (FunctionSubscribe<void(const std::vector<ParticleCollisionInfo>&)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(const std::vector<ParticleCollisionInfo>&)>::add)
        .addFunction("remove", &FunctionSubscribe<void(const std::vector<ParticleCollisionInfo>&)>::remove)
        .endClass();
    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(const std::vector<ParticleDeathInfo>&)>>("FunctionSubscribe_V_ParticleDeaths")
        .addFunction("add", (bool (FunctionSubscribe<void(const std::vector<ParticleDeathInfo>&)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(const std::vector<ParticleDeathInfo>&)>::add)
        .addFunction("remove", &FunctionSubscribe<void(const std::vector<ParticleDeathInfo>&)>::remove)
        .endClass();
    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(const std::vector<ParticleSubEmitInfo>&)>>("FunctionSubscribe_V_ParticleSubEmits")
        .addFunction("add", (bool (FunctionSubscribe<void(const std::vector<ParticleSubEmitInfo>&)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(const std::vector<ParticleSubEmitInfo>&)>::add)
        .addFunction("remove", &FunctionSubscribe<void(const std::vector<ParticleSubEmitInfo>&)>::remove)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<ParticleSystem, GameObject>("ParticleSystem")
        // ParticleSystem(scene, true): origin/main's "a version 2 system on its own GameObject",
        // which every new S20 system is (false gave its legacy model: an S20 one too)
        .addConstructor(
            [](void* memory, Scene* scene) { return new (memory) ParticleSystem(scene); },
            [](void* memory, Scene* scene, Entity entity) { return new (memory) ParticleSystem(scene, entity); },
            [](void* memory, Scene* scene, bool) { return new (memory) ParticleSystem(scene); })
        .addProperty("enabled", &ParticleSystem::isEnabled, &ParticleSystem::setEnabled)
        // Unity's Play / Pause (withChildren = true): the Particle Systems below it too
        .addFunction("play", +[](ParticleSystem* self, lua_State* L) {
            self->play(lua_gettop(L) < 2 || lua_isnil(L, 2) || lua_toboolean(L, 2) != 0);
        })
        .addFunction("pause", +[](ParticleSystem* self, lua_State* L) {
            self->pause(lua_gettop(L) < 2 || lua_isnil(L, 2) || lua_toboolean(L, 2) != 0);
        })
        // stop(clear?) stops emitting (clear: the particles go too); Unity's stop(withChildren,
        // ParticleSystemStopBehavior) the same with its children chosen
        .addFunction("stop", +[](ParticleSystem* self, lua_State* L) {
            if (lua_gettop(L) >= 3 && !lua_isnil(L, 3)){
                self->stop(lua_toboolean(L, 2) != 0, lua_tointeger(L, 3) == 0);
                return;
            }
            self->stop(true, lua_gettop(L) >= 2 && lua_toboolean(L, 2) != 0);
        })
        .addFunction("restart", &ParticleSystem::restart)
        // emit(count [, {position = Vector3, applyShapeToPosition = boolean, velocity = Vector3, size = n, color = Vector4, lifetime = n}]):
        // applyShapeToPosition (Unity's EmitParams) spreads the particles over the Shape around position
        .addFunction("emit", +[](ParticleSystem* self, lua_State* L) {
            const unsigned int count = (unsigned int)luaL_checkinteger(L, 2);
            if (lua_gettop(L) < 3 || lua_isnil(L, 3)){
                self->emit(count);
                return;
            }
            luaL_checktype(L, 3, LUA_TTABLE);
            particles::EmitOverrides overrides;
            lua_getfield(L, 3, "position");
            Vector3 v;
            if (gameobjectlua::luaValueArg<Vector3>(L, -1, v)){
                overrides.hasPosition = true;
                overrides.position[0] = v.x; overrides.position[1] = v.y; overrides.position[2] = v.z;
            }
            lua_pop(L, 1);
            lua_getfield(L, 3, "applyShapeToPosition");
            overrides.applyShapeToPosition = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            lua_getfield(L, 3, "velocity");
            if (gameobjectlua::luaValueArg<Vector3>(L, -1, v)){
                overrides.hasVelocity = true;
                overrides.velocity[0] = v.x; overrides.velocity[1] = v.y; overrides.velocity[2] = v.z;
            }
            lua_pop(L, 1);
            lua_getfield(L, 3, "size");
            if (!lua_isnil(L, -1)){
                overrides.hasSize = true;
                overrides.size = (float)luaL_checknumber(L, -1);
            }
            lua_pop(L, 1);
            lua_getfield(L, 3, "color");
            Vector4 c;
            if (gameobjectlua::luaValueArg<Vector4>(L, -1, c)){
                overrides.hasColor = true;
                overrides.color[0] = c.x; overrides.color[1] = c.y; overrides.color[2] = c.z; overrides.color[3] = c.w;
            }
            lua_pop(L, 1);
            lua_getfield(L, 3, "lifetime");
            if (!lua_isnil(L, -1)){
                overrides.hasLifetime = true;
                overrides.lifetime = (float)luaL_checknumber(L, -1);
            }
            lua_pop(L, 1);
            self->emit(count, overrides);
        })
        .addFunction("seek", &ParticleSystem::seek)
        .addFunction("step", &ParticleSystem::step)
        .addFunction("sendTrigger", &ParticleSystem::sendTrigger)
        .addProperty("isPlaying", &ParticleSystem::isPlaying)
        .addProperty("isPaused", &ParticleSystem::isPaused)
        .addProperty("isEmitting", &ParticleSystem::isEmitting)
        .addProperty("particleCount", &ParticleSystem::getParticleCount)
        .addProperty("time", &ParticleSystem::getTime)
        .addProperty("playOnAwake", &ParticleSystem::isPlayOnAwake, &ParticleSystem::setPlayOnAwake)
        .addProperty("playbackSpeed", &ParticleSystem::getPlaybackSpeed, &ParticleSystem::setPlaybackSpeed)
        // (ui-scaling-text) the GameObject's Unscaled Time: it plays at Engine.timeScale 0
        .addProperty("useUnscaledTime", &ParticleSystem::isUseUnscaledTime, &ParticleSystem::setUseUnscaledTime)
        .addProperty("seed", &ParticleSystem::getSeed, &ParticleSystem::setSeed)
        .addProperty("effect", &ParticleSystem::getEffect, &ParticleSystem::setEffect)
        .addFunction("setInlineEffect", &ParticleSystem::setInlineEffect)
        .addFunction("getInlineEffect", &ParticleSystem::getInlineEffect)
        .addFunction("setFloat", &ParticleSystem::setFloat)
        .addFunction("setVector3", &ParticleSystem::setVector3)
        .addFunction("setColor", &ParticleSystem::setColor)
        .addFunction("getFloat", &ParticleSystem::getFloat)
        .addFunction("getVector3", &ParticleSystem::getVector3)
        .addFunction("getColor", &ParticleSystem::getColor)
        .addFunction("addCollisionPlane", &ParticleSystem::addCollisionPlane)
        .addFunction("clearCollisionPlanes", &ParticleSystem::clearCollisionPlanes)
        // ps:onCollision(function(events) ... end): a listener of this script (replaces its last)
        .addFunction("onCollision", +[](ParticleSystem* self, lua_State* L) {
            luaL_checktype(L, 2, LUA_TFUNCTION);
            lua_settop(L, 2);
            warnAnalyticEvents(*self);
            return self->getComponent<ParticleSystemComponent>().onCollision.add("lua", L);
        })
        .addFunction("onParticleDeath", +[](ParticleSystem* self, lua_State* L) {
            luaL_checktype(L, 2, LUA_TFUNCTION);
            lua_settop(L, 2);
            warnAnalyticEvents(*self);
            return self->getComponent<ParticleSystemComponent>().onParticleDeath.add("lua", L);
        })
        .addFunction("onSubEmit", +[](ParticleSystem* self, lua_State* L) {
            luaL_checktype(L, 2, LUA_TFUNCTION);
            lua_settop(L, 2);
            warnAnalyticEvents(*self);
            return self->getComponent<ParticleSystemComponent>().onSubEmit.add("lua", L);
        })
        .addFunction("getParticleSystemComponent", &ParticleSystem::getComponent<ParticleSystemComponent>)
        // deprecated: the old misspelt name, kept so existing scripts still run
        .addFunction("getParticlesomponent", &ParticleSystem::getComponent<ParticleSystemComponent>)
        // deprecated: the old Action's and its setters (the effect's old view, written back)
        .addFunction("start", &ParticleSystem::start)
        .addFunction("reset", &ParticleSystem::reset)
        .addProperty("running", &ParticleSystem::isRunning)
        .addFunction("isRunning", &ParticleSystem::isRunning)
        .addFunction("isStopped", &ParticleSystem::isStopped)
        .addFunction("getTimeCount", &ParticleSystem::getTimeCount)
        .addProperty("target", &ParticleSystem::getTarget, (void(ParticleSystem::*)(Entity))&ParticleSystem::setTarget)
        .addProperty("speed", &ParticleSystem::getSpeed, &ParticleSystem::setSpeed)
        .addFunction("setTarget",
            luabridge::overload<GameObject*>(&ParticleSystem::setTarget),
            luabridge::overload<Entity>(&ParticleSystem::setTarget))
        .addProperty("maxParticles", &ParticleSystem::getMaxParticles, &ParticleSystem::setMaxParticles)
        .addProperty("rate", &ParticleSystem::getRate, &ParticleSystem::setRate)
        .addProperty("maxPerUpdate", &ParticleSystem::getMaxPerUpdate, &ParticleSystem::setMaxPerUpdate)
        .addProperty("emitter", &ParticleSystem::isEmitter, &ParticleSystem::setEmitter)
        .addProperty("loop", &ParticleSystem::isLoop, &ParticleSystem::setLoop)
        .addProperty("localSpace", &ParticleSystem::isLocalSpace, &ParticleSystem::setLocalSpace)
        .addProperty("emitterShape", &ParticleSystem::getPositionInitializerShape, &ParticleSystem::setPositionInitializerShape)
        .addFunction("setLifeInitializer", 
            luabridge::overload<float>(&ParticleSystem::setLifeInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setLifeInitializer))
        .addFunction("setPositionInitializer", 
            luabridge::overload<Vector3>(&ParticleSystem::setPositionInitializer),
            luabridge::overload<Vector3, Vector3>(&ParticleSystem::setPositionInitializer))
        .addFunction("setSpherePositionInitializer",
            luabridge::overload<float>(&ParticleSystem::setSpherePositionInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setSpherePositionInitializer))
        .addFunction("setHemispherePositionInitializer",
            luabridge::overload<float>(&ParticleSystem::setHemispherePositionInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setHemispherePositionInitializer))
        .addFunction("setCirclePositionInitializer",
            luabridge::overload<float>(&ParticleSystem::setCirclePositionInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setCirclePositionInitializer))
        .addFunction("setConePositionInitializer", &ParticleSystem::setConePositionInitializer)
        .addFunction("addBurst",
            luabridge::overload<float, int>(&ParticleSystem::addBurst),
            luabridge::overload<float, int, int>(&ParticleSystem::addBurst))
        .addFunction("setBursts", &ParticleSystem::setBursts)
        .addFunction("clearBursts", &ParticleSystem::clearBursts)
        .addFunction("setPositionModifier", 
            luabridge::overload<float, float, Vector3, Vector3>(&ParticleSystem::setPositionModifier),
            luabridge::overload<float, float, Vector3, Vector3, EaseType>(&ParticleSystem::setPositionModifier),
            luabridge::overload<float, float, Vector3, Vector3, Ease>(&ParticleSystem::setPositionModifier))
        .addFunction("setVelocityInitializer", 
            luabridge::overload<Vector3>(&ParticleSystem::setVelocityInitializer),
            luabridge::overload<Vector3, Vector3>(&ParticleSystem::setVelocityInitializer))
        .addFunction("setVelocityModifier", 
            luabridge::overload<float, float, Vector3, Vector3>(&ParticleSystem::setVelocityModifier),
            luabridge::overload<float, float, Vector3, Vector3, EaseType>(&ParticleSystem::setVelocityModifier),
            luabridge::overload<float, float, Vector3, Vector3, Ease>(&ParticleSystem::setVelocityModifier))
        .addFunction("setAccelerationInitializer", 
            luabridge::overload<Vector3>(&ParticleSystem::setAccelerationInitializer),
            luabridge::overload<Vector3, Vector3>(&ParticleSystem::setAccelerationInitializer))
        .addFunction("setAccelerationModifier", 
            luabridge::overload<float, float, Vector3, Vector3>(&ParticleSystem::setAccelerationModifier),
            luabridge::overload<float, float, Vector3, Vector3, EaseType>(&ParticleSystem::setAccelerationModifier),
            luabridge::overload<float, float, Vector3, Vector3, Ease>(&ParticleSystem::setAccelerationModifier))
        .addFunction("setColorInitializer", 
            luabridge::overload<Vector3>(&ParticleSystem::setColorInitializer),
            luabridge::overload<Vector3, Vector3>(&ParticleSystem::setColorInitializer))
        .addFunction("setColorModifier", 
            luabridge::overload<float, float, Vector3, Vector3>(&ParticleSystem::setColorModifier),
            luabridge::overload<float, float, Vector3, Vector3, EaseType>(&ParticleSystem::setColorModifier),
            luabridge::overload<float, float, Vector3, Vector3, Ease>(&ParticleSystem::setColorModifier))
        .addFunction("addColorGradientStop", &ParticleSystem::addColorGradientStop)
        .addFunction("setColorGradient", &ParticleSystem::setColorGradient)
        .addFunction("clearColorGradient", &ParticleSystem::clearColorGradient)
        .addFunction("setColorGradientUseSRGB", &ParticleSystem::setColorGradientUseSRGB)
        .addFunction("setAlphaInitializer", 
            luabridge::overload<float>(&ParticleSystem::setAlphaInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setAlphaInitializer))
        .addFunction("setAlphaModifier", 
            luabridge::overload<float, float, float, float>(&ParticleSystem::setAlphaModifier),
            luabridge::overload<float, float, float, float, EaseType>(&ParticleSystem::setAlphaModifier),
            luabridge::overload<float, float, float, float, Ease>(&ParticleSystem::setAlphaModifier))
        .addFunction("setSizeInitializer", 
            luabridge::overload<float>(&ParticleSystem::setSizeInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setSizeInitializer))
        .addFunction("setSizeModifier", 
            luabridge::overload<float, float, float, float>(&ParticleSystem::setSizeModifier),
            luabridge::overload<float, float, float, float, EaseType>(&ParticleSystem::setSizeModifier),
            luabridge::overload<float, float, float, float, Ease>(&ParticleSystem::setSizeModifier))
        .addFunction("setSpriteIntializer", 
            luabridge::overload<std::vector<int>>(&ParticleSystem::setSpriteIntializer),
            luabridge::overload<int, int>(&ParticleSystem::setSpriteIntializer))
        .addFunction("setSpriteModifier", 
            luabridge::overload<float, float, std::vector<int>>(&ParticleSystem::setSpriteModifier),
            luabridge::overload<float, float, std::vector<int>, EaseType>(&ParticleSystem::setSpriteModifier),
            luabridge::overload<float, float, std::vector<int>, Ease>(&ParticleSystem::setSpriteModifier))
        .addFunction("setRotationInitializer", 
            luabridge::overload<float>(&ParticleSystem::setRotationInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setRotationInitializer),
            luabridge::overload<Quaternion>(&ParticleSystem::setRotationInitializer),
            luabridge::overload<Quaternion, Quaternion>(&ParticleSystem::setRotationInitializer))
        .addFunction("setRotationModifier", 
            luabridge::overload<float, float, float, float>(&ParticleSystem::setRotationModifier),
            luabridge::overload<float, float, float, float, EaseType>(&ParticleSystem::setRotationModifier),
            luabridge::overload<float, float, float, float, Ease>(&ParticleSystem::setRotationModifier),
            luabridge::overload<float, float, Quaternion, Quaternion>(&ParticleSystem::setRotationModifier),
            luabridge::overload<float, float, Quaternion, Quaternion, EaseType>(&ParticleSystem::setRotationModifier),
            luabridge::overload<float, float, Quaternion, Quaternion, Ease>(&ParticleSystem::setRotationModifier))
        .addFunction("setScaleInitializer", 
            luabridge::overload<float>(&ParticleSystem::setScaleInitializer),
            luabridge::overload<Vector3>(&ParticleSystem::setScaleInitializer),
            luabridge::overload<float, float>(&ParticleSystem::setScaleInitializer),
            luabridge::overload<Vector3, Vector3>(&ParticleSystem::setScaleInitializer))
        .addFunction("setScaleModifier", 
            luabridge::overload<float, float, Vector3, Vector3>(&ParticleSystem::setScaleModifier),
            luabridge::overload<float, float, float, float>(&ParticleSystem::setScaleModifier),
            luabridge::overload<float, float, Vector3, Vector3, EaseType>(&ParticleSystem::setScaleModifier),
            luabridge::overload<float, float, Vector3, Vector3, Ease>(&ParticleSystem::setScaleModifier))
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Points, GameObject>("Points")
        .addConstructor(sceneconstructors::ofScene<Points>(), sceneconstructors::ofEntity<Points>())
        .addProperty("enabled", &Points::isEnabled, &Points::setEnabled)
        .addProperty("maxPoints", &Points::getMaxPoints, &Points::setMaxPoints)
        .addFunction("addPoint", 
            luabridge::overload<PointData>(&Points::addPoint),
            luabridge::overload<Vector3>(&Points::addPoint),
            luabridge::overload<float, float, float>(&Points::addPoint),
            luabridge::overload<Vector3, Vector4>(&Points::addPoint),
            luabridge::overload<Vector3, Vector4, float>(&Points::addPoint),
            luabridge::overload<Vector3, Vector4, float, float>(&Points::addPoint),
            luabridge::overload<Vector3, Vector4, float, float, Rect>(&Points::addPoint))
        .addFunction("getPoint", &Points::getPoint)
        .addFunction("updatePoint", 
            luabridge::overload<size_t, PointData>(&Points::updatePoint),
            luabridge::overload<size_t, Vector3>(&Points::updatePoint),
            luabridge::overload<size_t, float, float, float>(&Points::updatePoint),
            luabridge::overload<size_t, Vector3, Vector4>(&Points::updatePoint),
            luabridge::overload<size_t, Vector3, Vector4, float>(&Points::updatePoint),
            luabridge::overload<size_t, Vector3, Vector4, float, float>(&Points::updatePoint),
            luabridge::overload<size_t, Vector3, Vector4, float, float, Rect>(&Points::updatePoint))
        .addFunction("removePoint", &Points::removePoint)
        .addFunction("isPointVisible", &Points::isPointVisible)
        .addFunction("setPointVisible", &Points::setPointVisible)
        .addFunction("updatePoints", &Points::updatePoints)
        .addFunction("getNumPoints", &Points::getNumPoints)
        .addFunction("clearPoints", &Points::clearPoints)
        .addFunction("addSpriteFrame", 
            luabridge::overload<int, const std::string&, Rect>(&Points::addSpriteFrame),
            luabridge::overload<const std::string&, float, float, float, float>(&Points::addSpriteFrame),
            luabridge::overload<float, float, float, float>(&Points::addSpriteFrame),
            luabridge::overload<Rect>(&Points::addSpriteFrame))
        .addFunction("removeSpriteFrame", 
            luabridge::overload<int>(&Points::removeSpriteFrame),
            luabridge::overload<const std::string&>(&Points::removeSpriteFrame))
        .addFunction("setTexture", 
            luabridge::overload<const std::string&>(&Points::setTexture),
            luabridge::overload<const std::string&,TextureData>(&Points::setTexture),
            luabridge::overload<Framebuffer*>(&Points::setTexture))
        .addProperty("transparent", &Points::isTransparent, &Points::setTransparent)
        .addProperty("autoTransparency", &Points::isAutoTransparency, &Points::setAutoTransparency)
        .addProperty("customShader", &Points::getCustomShader, &Points::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&Points::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&Points::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&Points::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Points::setShaderUniform))
        .addFunction("getShaderUniform", &Points::getShaderUniform)
        .addFunction("removeShaderUniform", &Points::removeShaderUniform)
        // shader library: setShaderParam sets a @property (as setShaderUniform), getShaderParam
        // falls back to the manifest default
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&Points::setShaderUniform),
            luabridge::overload<Points*, const std::string&, const Vector3&>(+[](Points* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::POINTS), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&Points::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Points::setShaderUniform))
        .addFunction("getShaderParam", &Points::getShaderParam)
        // a custom-block member that follows a global shader value (Shader.setGlobal*); nil unbinds
        .addFunction("setShaderGlobalBinding", +[](Points* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "Points.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const Points* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &Points::removeShaderUniform)
        .addFunction("setShaderTexture", &Points::setShaderTexture)
        .addFunction("getShaderTexture", &Points::getShaderTexture)
        .addFunction("setShaderFeature", &Points::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &Points::isShaderFeatureEnabled)
        .addProperty("blendMode", &Points::getBlendMode, &Points::setBlendMode)
        .addProperty("depthWrite", &Points::getDepthWrite, &Points::setDepthWrite)
        .addProperty("stencil", &Points::getStencil, &Points::setStencil)
        .addProperty("colorWrite", &Points::getColorWrite, &Points::setColorWrite)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<LineRenderer, GameObject>("LineRenderer")
        .addConstructor(sceneconstructors::ofScene<LineRenderer>(), sceneconstructors::ofEntity<LineRenderer>())
        .addProperty("enabled", &LineRenderer::isEnabled, &LineRenderer::setEnabled)
        .addProperty("maxLines", &LineRenderer::getMaxLines, &LineRenderer::setMaxLines)
        .addFunction("addLine", 
            luabridge::overload<Vector3, Vector3>(&LineRenderer::addLine),
            luabridge::overload<Vector3, Vector3, Vector3>(&LineRenderer::addLine),
            luabridge::overload<Vector3, Vector3, Vector4>(&LineRenderer::addLine),
            luabridge::overload<Vector3, Vector3, Vector4, Vector4>(&LineRenderer::addLine))
        .addFunction("getLine", &LineRenderer::getLine)
        .addFunction("updateLine", 
            luabridge::overload<size_t, Vector3, Vector3>(&LineRenderer::updateLine),
            luabridge::overload<size_t, Vector3, Vector3, Vector3>(&LineRenderer::updateLine),
            luabridge::overload<size_t, Vector3, Vector3, Vector4>(&LineRenderer::updateLine),
            luabridge::overload<size_t, Vector3, Vector3, Vector4, Vector4>(&LineRenderer::updateLine),
            luabridge::overload<size_t, Vector3>(&LineRenderer::updateLine),
            luabridge::overload<size_t, Vector4>(&LineRenderer::updateLine),
            luabridge::overload<size_t, Vector4, Vector4>(&LineRenderer::updateLine))
        .addFunction("removeLine", &LineRenderer::removeLine)
        .addFunction("updateLines", &LineRenderer::updateLines)
        .addFunction("getNumLines", &LineRenderer::getNumLines)
        .addFunction("clearLines", &LineRenderer::clearLines)
        .addProperty("mode", &LineRenderer::getMode, &LineRenderer::setMode)
        .addProperty("positionCount", &LineRenderer::getPositionCount, &LineRenderer::setPositionCount)
        .addFunction("setPosition", &luaLineSetPosition)
        .addFunction("getPosition", &luaLineGetPosition)
        .addFunction("setPositions", &LineRenderer::setPositions)
        .addFunction("getPositions", &LineRenderer::getPositions)
        .addProperty("loop", &LineRenderer::getLoop, &LineRenderer::setLoop)
        .addProperty("useWorldSpace", &LineRenderer::getUseWorldSpace, &LineRenderer::setUseWorldSpace)
        .addProperty("widthMultiplier", &LineRenderer::getWidthMultiplier, &LineRenderer::setWidthMultiplier)
        .addProperty("startWidth", &LineRenderer::getStartWidth, &LineRenderer::setStartWidth)
        .addProperty("endWidth", &LineRenderer::getEndWidth, &LineRenderer::setEndWidth)
        .addProperty("widthCurve", &LineRenderer::getWidthCurve, &LineRenderer::setWidthCurve)
        .addProperty("widthUnit", &LineRenderer::getWidthUnit, &LineRenderer::setWidthUnit)
        .addProperty("colorGradient", &LineRenderer::getColorGradient, &LineRenderer::setColorGradient)
        .addProperty("startColor", &LineRenderer::getStartColor, &LineRenderer::setStartColor)
        .addProperty("endColor", &LineRenderer::getEndColor, &LineRenderer::setEndColor)
        .addProperty("numCornerVertices", &LineRenderer::getNumCornerVertices, &LineRenderer::setNumCornerVertices)
        .addProperty("numCapVertices", &LineRenderer::getNumCapVertices, &LineRenderer::setNumCapVertices)
        .addProperty("alignment", &LineRenderer::getAlignment, &LineRenderer::setAlignment)
        .addProperty("textureMode", &LineRenderer::getTextureMode, &LineRenderer::setTextureMode)
        .addProperty("textureScale", &LineRenderer::getTextureScale, &LineRenderer::setTextureScale)
        .addProperty("texture", &LineRenderer::getTexture, &LineRenderer::setTexture)
        .addProperty("sortPriority", &LineRenderer::getSortPriority, &LineRenderer::setSortPriority)
        .addProperty("customShader", &LineRenderer::getCustomShader, &LineRenderer::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&LineRenderer::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&LineRenderer::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&LineRenderer::setShaderUniform),
            luabridge::overload<const std::string&, float>(&LineRenderer::setShaderUniform))
        .addFunction("getShaderUniform", &LineRenderer::getShaderUniform)
        .addFunction("removeShaderUniform", &LineRenderer::removeShaderUniform)
        // shader library: setShaderParam sets a @property (as setShaderUniform), getShaderParam
        // falls back to the manifest default
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&LineRenderer::setShaderUniform),
            luabridge::overload<LineRenderer*, const std::string&, const Vector3&>(+[](LineRenderer* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::LINES), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&LineRenderer::setShaderUniform),
            luabridge::overload<const std::string&, float>(&LineRenderer::setShaderUniform))
        .addFunction("getShaderParam", &LineRenderer::getShaderParam)
        // a custom-block member that follows a global shader value (Shader.setGlobal*); nil unbinds
        .addFunction("setShaderGlobalBinding", +[](LineRenderer* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "LineRenderer.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const LineRenderer* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &LineRenderer::removeShaderUniform)
        .addFunction("setShaderTexture", &LineRenderer::setShaderTexture)
        .addFunction("getShaderTexture", &LineRenderer::getShaderTexture)
        .addFunction("setShaderFeature", &LineRenderer::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &LineRenderer::isShaderFeatureEnabled)
        .addProperty("blendMode", &LineRenderer::getBlendMode, &LineRenderer::setBlendMode)
        .addProperty("depthWrite", &LineRenderer::getDepthWrite, &LineRenderer::setDepthWrite)
        .addProperty("stencil", &LineRenderer::getStencil, &LineRenderer::setStencil)
        .addProperty("colorWrite", &LineRenderer::getColorWrite, &LineRenderer::setColorWrite)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LineRendererMode")
        .addVariable("Segments", LineRendererMode::Segments)
        .addVariable("Polyline", LineRendererMode::Polyline)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LineWidthUnit")
        .addVariable("World", LineWidthUnit::World)
        .addVariable("Pixels", LineWidthUnit::Pixels)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LineAlignment")
        .addVariable("View", LineAlignment::View)
        .addVariable("TransformZ", LineAlignment::TransformZ)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LineTextureMode")
        .addVariable("Stretch", LineTextureMode::Stretch)
        .addVariable("Tile", LineTextureMode::Tile)
        .addVariable("DistributePerSegment", LineTextureMode::DistributePerSegment)
        .addVariable("RepeatPerSegment", LineTextureMode::RepeatPerSegment)
        .endNamespace();

    // Unity's TrailRenderer: TrailRenderer(scene) is a new GameObject with one,
    // object:addTrailRenderer() adds one to a GameObject (or returns its own), and
    // object:getTrailRenderer() / TrailRenderer(scene, entity) are handles to an existing one (nil
    // / nothing added without one). Positions are the stored points, oldest first
    luabridge::getGlobalNamespace(L)
        .deriveClass<TrailRenderer, GameObject>("TrailRenderer")
        .addConstructor(sceneconstructors::ofScene<TrailRenderer>(), sceneconstructors::ofEntity<TrailRenderer>())
        .addProperty("enabled", &TrailRenderer::isEnabled, &TrailRenderer::setEnabled)
        .addProperty("time", &TrailRenderer::getTime, &TrailRenderer::setTime)
        .addProperty("minVertexDistance", &TrailRenderer::getMinVertexDistance, &TrailRenderer::setMinVertexDistance)
        .addProperty("emitting", &TrailRenderer::isEmitting, &TrailRenderer::setEmitting)
        .addProperty("autodestruct", &TrailRenderer::isAutodestruct, &TrailRenderer::setAutodestruct)
        .addFunction("clear", &TrailRenderer::clear)
        .addProperty("positionCount", &TrailRenderer::getPositionCount)
        .addFunction("getPosition", &luaTrailGetPosition)
        .addFunction("setPosition", &luaTrailSetPosition)
        .addFunction("getPositions", &TrailRenderer::getPositions)
        .addFunction("addPosition", &TrailRenderer::addPosition)
        .addFunction("addPositions", &TrailRenderer::addPositions)
        .addProperty("widthMultiplier", &TrailRenderer::getWidthMultiplier, &TrailRenderer::setWidthMultiplier)
        .addProperty("startWidth", &TrailRenderer::getStartWidth, &TrailRenderer::setStartWidth)
        .addProperty("endWidth", &TrailRenderer::getEndWidth, &TrailRenderer::setEndWidth)
        .addProperty("widthCurve", &TrailRenderer::getWidthCurve, &TrailRenderer::setWidthCurve)
        .addProperty("widthUnit", &TrailRenderer::getWidthUnit, &TrailRenderer::setWidthUnit)
        .addProperty("colorGradient", &TrailRenderer::getColorGradient, &TrailRenderer::setColorGradient)
        .addProperty("startColor", &TrailRenderer::getStartColor, &TrailRenderer::setStartColor)
        .addProperty("endColor", &TrailRenderer::getEndColor, &TrailRenderer::setEndColor)
        .addProperty("numCornerVertices", &TrailRenderer::getNumCornerVertices, &TrailRenderer::setNumCornerVertices)
        .addProperty("numCapVertices", &TrailRenderer::getNumCapVertices, &TrailRenderer::setNumCapVertices)
        .addProperty("alignment", &TrailRenderer::getAlignment, &TrailRenderer::setAlignment)
        .addProperty("textureMode", &TrailRenderer::getTextureMode, &TrailRenderer::setTextureMode)
        .addProperty("textureScale", &TrailRenderer::getTextureScale, &TrailRenderer::setTextureScale)
        .addProperty("texture", &TrailRenderer::getTexture, &TrailRenderer::setTexture)
        .addProperty("sortPriority", &TrailRenderer::getSortPriority, &TrailRenderer::setSortPriority)
        .addProperty("customShader", &TrailRenderer::getCustomShader, &TrailRenderer::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&TrailRenderer::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&TrailRenderer::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&TrailRenderer::setShaderUniform),
            luabridge::overload<const std::string&, float>(&TrailRenderer::setShaderUniform))
        .addFunction("getShaderUniform", &TrailRenderer::getShaderUniform)
        .addFunction("removeShaderUniform", &TrailRenderer::removeShaderUniform)
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&TrailRenderer::setShaderUniform),
            luabridge::overload<TrailRenderer*, const std::string&, const Vector3&>(+[](TrailRenderer* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::LINES), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&TrailRenderer::setShaderUniform),
            luabridge::overload<const std::string&, float>(&TrailRenderer::setShaderUniform))
        .addFunction("getShaderParam", &TrailRenderer::getShaderParam)
        // a custom-block member that follows a global shader value (Shader.setGlobal*); nil unbinds
        .addFunction("setShaderGlobalBinding", +[](TrailRenderer* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "TrailRenderer.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const TrailRenderer* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &TrailRenderer::removeShaderUniform)
        .addFunction("setShaderTexture", &TrailRenderer::setShaderTexture)
        .addFunction("getShaderTexture", &TrailRenderer::getShaderTexture)
        .addFunction("setShaderFeature", &TrailRenderer::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &TrailRenderer::isShaderFeatureEnabled)
        .addProperty("blendMode", &TrailRenderer::getBlendMode, &TrailRenderer::setBlendMode)
        .addProperty("depthWrite", &TrailRenderer::getDepthWrite, &TrailRenderer::setDepthWrite)
        .addProperty("stencil", &TrailRenderer::getStencil, &TrailRenderer::setStencil)
        .addProperty("colorWrite", &TrailRenderer::getColorWrite, &TrailRenderer::setColorWrite)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Sprite, Mesh>("Sprite")
        .addConstructor(sceneconstructors::ofScene<Sprite>(), sceneconstructors::ofEntity<Sprite>())
        .addProperty("enabled", &Sprite::isEnabled, &Sprite::setEnabled)
        .addFunction("getShadowCaster2D", &Sprite::getShadowCaster2D)
        .addFunction("removeShadowCaster2D", &Sprite::removeShadowCaster2D)
        .addFunction("setSize", &Sprite::setSize)
        .addProperty("width", &Sprite::getWidth, &Sprite::setWidth)
        .addProperty("height", &Sprite::getHeight, &Sprite::setHeight)
        // #1006: width and height 0, following each texture and frame (Unity's Simple sprite)
        .addProperty("nativeSize", &Sprite::isNativeSize, &Sprite::setNativeSize)
        // Unity's Flip Y (the image upside down, whatever the camera), Flip X and SpriteRenderer.size
        // (world units; an axis at 0 follows width/height)
        .addProperty("flipY", &Sprite::isFlipY, &Sprite::setFlipY)
        .addProperty("flipX", &Sprite::isFlipX, &Sprite::setFlipX)
        .addProperty("size", &Sprite::getQuadSize, &Sprite::setQuadSize)
        .addProperty("textureScaleFactor", &Sprite::getTextureScaleFactor, &Sprite::setTextureScaleFactor)
        .addProperty("pixelsPerUnit", &Sprite::getPixelsPerUnit, &Sprite::setPixelsPerUnit)
        .addProperty("pixelRotation", &Sprite::getPixelRotation, &Sprite::setPixelRotation)
        .addProperty("worldSize", &Sprite::getWorldSize)
        .addProperty("textureRect", &Sprite::getTextureRect, (void(Sprite::*)(Rect))&Sprite::setTextureRect)
        .addFunction("setTextureRect",(void(Sprite::*)(float, float, float, float)) &Sprite::setTextureRect)
        .addProperty("pivotPreset", &Sprite::getPivotPreset, &Sprite::setPivotPreset)
        .addFunction("addFrame", 
            luabridge::overload<int, const std::string&, Rect>(&Sprite::addFrame),
            luabridge::overload<const std::string&, float, float, float, float>(&Sprite::addFrame),
            luabridge::overload<float, float, float, float>(&Sprite::addFrame),
            luabridge::overload<Rect>(&Sprite::addFrame))
        .addFunction("removeFrame", 
            luabridge::overload<int>(&Sprite::removeFrame),
            luabridge::overload<const std::string&>(&Sprite::removeFrame))
        .addFunction("setFrame", 
            luabridge::overload<int>(&Sprite::setFrame),
            luabridge::overload<const std::string&>(&Sprite::setFrame))
        .addFunction("startAnimation", 
            luabridge::overload<std::vector<int>, std::vector<int>, bool>(&Sprite::startAnimation),
            luabridge::overload<int, int, int, bool>(&Sprite::startAnimation),
            luabridge::overload<const std::string&, int, bool>(&Sprite::startAnimation))
        .addFunction("pauseAnimation", &Sprite::pauseAnimation)
        .addFunction("stopAnimation", &Sprite::stopAnimation)
        // a sheet sprite (S44): setting the sheet shows its frame 0
        .addProperty("drawMode", &Sprite::getDrawMode, &Sprite::setDrawMode)
        .addProperty("sheet", &Sprite::getSheet, &Sprite::setSheet)
        .addProperty("frame", &Sprite::getFrameIndex, (void(Sprite::*)(int))&Sprite::setFrame)
        .addProperty("frameName", &Sprite::getFrameName, (void(Sprite::*)(const std::string&))&Sprite::setFrame)
        .addProperty("frameCount", &Sprite::getFrameCount)
        .addFunction("getSheet", [](const Sprite* self) -> std::optional<LuaSpriteSheet> {
            std::shared_ptr<const SpriteSheetData> data = self->getSheetData();
            if (!data) return std::nullopt;
            return LuaSpriteSheet{self->getSheet(), data};
        })
        .addFunction("playTag", [](Sprite* self, const std::string& name, std::optional<float> speed) -> void { self->playTag(name, speed.value_or(1.0f)); })
        .addFunction("stopTag", &Sprite::stopTag)
        .addProperty("tag", [](const Sprite* self) -> std::optional<std::string> {
            const std::string tag = self->getTag();
            if (tag.empty()) return std::nullopt;
            return tag;
        })
        .addProperty("isTagPlaying", &Sprite::isTagPlaying)
        .addFunction("getTag", [](const Sprite* self, const std::string& name, lua_State* L) -> luabridge::LuaRef {
            std::shared_ptr<const SpriteSheetData> data = self->getSheetData();
            const int index = data ? data->findTag(name) : -1;
            return index < 0 ? luabridge::LuaRef(L) : luaSpriteSheetTag(L, *data, data->tags[(size_t)index]);
        })
        .addFunction("getTags", [](const Sprite* self, lua_State* L) -> luabridge::LuaRef {
            luabridge::LuaRef t = luabridge::newTable(L);
            std::shared_ptr<const SpriteSheetData> data = self->getSheetData();
            if (data){
                for (size_t i = 0; i < data->tags.size(); i++) t[(int)i + 1] = luaSpriteSheetTag(L, *data, data->tags[i]);
            }
            return t;
        })
        .addFunction("getSlice", [](const Sprite* self, const std::string& name, lua_State* L) -> luabridge::LuaRef {
            std::shared_ptr<const SpriteSheetData> data = self->getSheetData();
            const int index = data ? data->findSlice(name) : -1;
            return index < 0 ? luabridge::LuaRef(L) : luaSpriteSlice(L, *self, *data, data->slices[(size_t)index]);
        })
        .addFunction("getSlices", [](const Sprite* self, lua_State* L) -> luabridge::LuaRef {
            luabridge::LuaRef t = luabridge::newTable(L);
            std::shared_ptr<const SpriteSheetData> data = self->getSheetData();
            if (data){
                for (size_t i = 0; i < data->slices.size(); i++) t[(int)i + 1] = luaSpriteSlice(L, *self, *data, data->slices[i]);
            }
            return t;
        })
        .addFunction("getUserData", [](const Sprite* self, lua_State* L) -> luabridge::LuaRef {
            std::shared_ptr<const SpriteSheetData> data = self->getSheetData();
            return data ? luaSpriteSheetJson(L, data->userData) : luabridge::LuaRef(L);
        })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<LuaSpriteSheet>("SpriteSheet")
        .addStaticFunction("load", [](const std::string& path) -> std::optional<LuaSpriteSheet> {
            std::shared_ptr<const SpriteSheetData> data = SpriteSheetPool::get(path);
            if (!data){
                Log::error("SpriteSheet.load: no sprite sheet at %s", path.c_str());
                return std::nullopt;
            }
            return LuaSpriteSheet{path, data};
        })
        .addProperty("path", [](const LuaSpriteSheet* self) -> std::string { return self->path; })
        .addProperty("frameCount", [](const LuaSpriteSheet* self) -> int { return self->data->frameCount(); })
        .addProperty("pageCount", [](const LuaSpriteSheet* self) -> int { return (int)self->data->pages.size(); })
        .addProperty("frameNames", [](const LuaSpriteSheet* self, lua_State* L) -> luabridge::LuaRef {
            std::vector<std::string> names;
            for (const SpriteFrame& f : self->data->frames) names.push_back(f.name);
            return luaSpriteSheetList(L, names);
        })
        .addFunction("findFrame", [](const LuaSpriteSheet* self, const std::string& name) -> int { return self->data->findFrame(name); })
        .addFunction("getFrame", [](const LuaSpriteSheet* self, luabridge::LuaRef which, lua_State* L) -> luabridge::LuaRef {
            const int index = which.isNumber() ? which.unsafe_cast<int>() : which.isString() ? self->data->findFrame(which.unsafe_cast<std::string>()) : -1;
            return luaSpriteSheetFrame(L, *self->data, index);
        })
        .addFunction("getTag", [](const LuaSpriteSheet* self, const std::string& name, lua_State* L) -> luabridge::LuaRef {
            const int index = self->data->findTag(name);
            return index < 0 ? luabridge::LuaRef(L) : luaSpriteSheetTag(L, *self->data, self->data->tags[(size_t)index]);
        })
        .addFunction("getSlice", [](const LuaSpriteSheet* self, const std::string& name, std::optional<int> frame, lua_State* L) -> luabridge::LuaRef {
            const int index = self->data->findSlice(name);
            return index < 0 ? luabridge::LuaRef(L) : luaSpriteSheetSlicePixels(L, self->data->slices[(size_t)index], frame.value_or(0));
        })
        .addProperty("tags", [](const LuaSpriteSheet* self, lua_State* L) -> luabridge::LuaRef {
            std::vector<std::string> names;
            for (const SpriteTag& t : self->data->tags) names.push_back(t.name);
            return luaSpriteSheetList(L, names);
        })
        .addProperty("slices", [](const LuaSpriteSheet* self, lua_State* L) -> luabridge::LuaRef {
            std::vector<std::string> names;
            for (const SpriteSlice& sl : self->data->slices) names.push_back(sl.name);
            return luaSpriteSheetList(L, names);
        })
        .addProperty("properties", [](const LuaSpriteSheet* self, lua_State* L) -> luabridge::LuaRef {
            const nlohmann::json& ud = self->data->userData;
            return luaSpriteSheetJson(L, ud.is_object() && ud.contains("properties") ? ud["properties"] : nlohmann::json());
        })
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}

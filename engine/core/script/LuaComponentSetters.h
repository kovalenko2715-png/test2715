// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LUACOMPONENTSETTERS_H
#define LUACOMPONENTSETTERS_H

#include "EntityRegistry.h"

#include "lua.hpp"

#include <cmath>
#include <limits>

namespace jasperengine {

    // A whole-unit field written from Lua, whose numbers are doubles (a division's result): the
    // nearest unit, halves away from zero (the MCP layout's std::lround). NaN, an infinity or a
    // value the field cannot hold (a size below zero, -0.25 too: checked before the rounding, which
    // would give -0) raises a Lua error naming the field.
    template<typename T>
    T luaRoundedValue(lua_State* L, double value, const char* field){
        const double rounded = std::round(value);
        if (!std::isfinite(value) || (!std::numeric_limits<T>::is_signed && value < 0.0) ||
            rounded < static_cast<double>(std::numeric_limits<T>::min()) ||
            rounded > static_cast<double>(std::numeric_limits<T>::max())){
            luaL_error(L, "%s: %f is not a valid value (a finite number%s)", field, value,
                       std::numeric_limits<T>::is_signed ? "" : ", 0 or more");
        }
        return static_cast<T>(rounded);
    }

    namespace lua_detail {
        template<typename M> struct MemberOf;
        template<typename C, typename V> struct MemberOf<V C::*> {
            using Class = C;
            using Value = V;
        };
    }

    // The Lua setter of a component field: writes it and stamps the component changed
    // (Changed<T>), as the object wrappers' setters do.
    //   .addProperty("width", &RectTransformComponent::width, &setTrackedMember<&RectTransformComponent::width>)
    template<auto Member>
    void setTrackedMember(typename lua_detail::MemberOf<decltype(Member)>::Class* self,
                          const typename lua_detail::MemberOf<decltype(Member)>::Value& value){
        self->*Member = value;
        EntityRegistry::markChangedComponent(self);
    }

    // setTrackedMember that also raises the component's update flag, so a script never sets it by
    // hand (the Scrollbar's needUpdateScrollbar: #1004)
    //   .addProperty("step", &ScrollbarComponent::step,
    //                &setTrackedMemberAndFlag<&ScrollbarComponent::step, &ScrollbarComponent::needUpdateScrollbar>)
    template<auto Member, auto Flag>
    void setTrackedMemberAndFlag(typename lua_detail::MemberOf<decltype(Member)>::Class* self,
                                 const typename lua_detail::MemberOf<decltype(Member)>::Value& value){
        self->*Member = value;
        self->*Flag = true;
        EntityRegistry::markChangedComponent(self);
    }

}

#endif // LUACOMPONENTSETTERS_H

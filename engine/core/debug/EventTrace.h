// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef EVENTTRACE_H
#define EVENTTRACE_H

// The `events` log category's trace (docs/specs/script-debugging.md R11-R15, R18, D6): one Info
// line per Lua Event / CancellableEvent dispatch and per engine event a script registered for,
// with the game time, the sender, the event's field, each listener, a shallow argument summary and
// who cancelled; failures (a listener that raises, one skipped) in the category whatever its level.
// The category is opt-in (Logger: a global level never turns it on) and starts at Warn, so with it
// off a dispatch costs one test (enabled()). Release players never trace. With Event Lines on,
// each traced dispatch between GameObjects of one scene also draws a 1 s Debug Draw line from the
// sender to each listener. Main thread only.

#include "Export.h"
#include "log/Logger.h"

#include <cstdint>
#include <string>
#include <vector>

typedef struct lua_State lua_State;

namespace jasperengine {

    class Scene;

    class JASPERENGINE_API EventTrace {
    public:
        // Info lines of `events` reach a sink and the build is a development one
        static bool enabled() {
            return Logger::shouldLog(LogLevel::Info, logCategoryEvents()) && developmentBuild();
        }
        static bool developmentBuild();

        // Project Settings > Debug > Log Events and the Console's Events toggle: the category at
        // Info (on) or back to Warn (off)
        static void setLogging(bool on);

        // the Game view's Event Lines
        static void setDrawLines(bool draw);
        static bool isDrawLines();

        enum class Result : uint8_t { Ran, Failed, Skipped };

        // One dispatch being traced (made only when enabled()): the sender read from the Lua stack
        // of the invoke (level 1: its caller), the arguments at [firstArg, firstArg + count)
        class JASPERENGINE_API Dispatch {
        public:
            Dispatch(lua_State* L, int eventIndex, int firstArg, int argCount, bool cancellable);
            // a listener: a method's owner instance at ownerIndex (0: a function listener) and its name
            void listener(lua_State* L, int ownerIndex, const std::string& name, Result result);
            // writes the line (and the event lines)
            void finish(bool cancelled, const std::string& cancelledBy);

        private:
            struct Target {
                std::string text;
                Scene* scene = nullptr;
                int64_t entity = -1;
                Result result = Result::Ran;
            };
            std::string sender;
            std::string field;
            std::string args;
            Scene* senderScene = nullptr;
            int64_t senderEntity = -1;
            bool cancellable = false;
            std::vector<Target> targets;
        };

        // an engine event delivered to a script's method through RegisterEvent's closure
        static void engineEvent(lua_State* L, int selfIndex, const char* method, int firstArg, int argCount);

        // a failure: whatever the category's level (Warn or Error)
        static void failure(LogLevel level, const std::string& text);
    };

}

#endif // EVENTTRACE_H

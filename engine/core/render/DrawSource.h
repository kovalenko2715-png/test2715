// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef DrawSource_h
#define DrawSource_h

// The GameObject a draw is for (docs/specs/profiler-attribution.md R4, R5): RenderSystem names it
// around its entity draws, the pass recorder copies it into the draw list's records, and a draw
// the backend holds back (automatic GPU instancing) keeps it until it is submitted. Only while the
// draw list records: otherwise a DrawSourceScope is one load and a branch. Main thread only (the
// thread that draws).

#include "Export.h"
#include "ecs/Entity.h"
#include "profiler/Profile.h"

namespace jasperengine {

    struct DrawSource {
        const void* scene = nullptr;    // the Scene: compared with the live ones, never dereferenced
        Entity entity = NULL_ENTITY;
    };

    namespace drawsource {
        // the draw list records (the pass recorder sets it at each pass's start)
        JASPERENGINE_API extern bool recording;
        JASPERENGINE_API extern DrawSource current;
    }

    class DrawSourceScope {
    public:
        // (nothing at all in a build without the profiler: no draw record names a GameObject there)
        DrawSourceScope(const void* scene, Entity entity){
#if JASPERENGINE_PROFILER
            if (drawsource::recording){
                saved = drawsource::current;
                drawsource::current = {scene, entity};
                active = true;
            }
#else
            (void)scene;
            (void)entity;
#endif
        }
        // a held draw's source again, around its submission
        explicit DrawSourceScope(const DrawSource& source){
#if JASPERENGINE_PROFILER
            if (drawsource::recording){
                saved = drawsource::current;
                drawsource::current = source;
                active = true;
            }
#else
            (void)source;
#endif
        }
        ~DrawSourceScope(){
#if JASPERENGINE_PROFILER
            if (active)
                drawsource::current = saved;
#endif
        }
        DrawSourceScope(const DrawSourceScope&) = delete;
        DrawSourceScope& operator=(const DrawSourceScope&) = delete;
#if JASPERENGINE_PROFILER
    private:
        DrawSource saved;
        bool active = false;
#endif
    };

}

#endif /* DrawSource_h */

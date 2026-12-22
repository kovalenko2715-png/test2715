// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SokolBuffer_h
#define SokolBuffer_h

#include "render/Render.h"
#include "sokol_gfx.h"

#include <cstdint>

namespace jasperengine{
    class SokolBuffer{

    private:
        sg_buffer buffer;
        sg_view view; // only created for storage buffers
        // usage the live buffer was created with: a sokol buffer keeps it for life,
        // so a usage change means the buffer has to be recreated
        BufferUsage createdUsage = BufferUsage::IMMUTABLE;
        // the render context it was made in (SystemRender::getContextId): one of a lost context is
        // neither created nor destroyed here, as sokol may have handed its id to another buffer
        uint64_t context = 0;
        bool isCurrent() const;

    public:
        SokolBuffer();
        SokolBuffer(const SokolBuffer& rhs);
        SokolBuffer& operator=(const SokolBuffer& rhs);

        bool createBuffer(unsigned int size, void* data, BufferType type, BufferUsage usage);
        bool updateBuffer(unsigned int size, void* data);
        int appendBuffer(unsigned int size, const void* data);
        void destroyBuffer();
        bool isCreated() const;
        // made on the loading thread (SokolCmdQueue), not created yet
        bool isPending() const;
        BufferUsage getCreatedUsage() const;

        sg_buffer get() const;
        // it holds an id (of whichever context: get() gives none for a lost one)
        bool hasId() const;
        sg_view getView() const;

        // the memory stats let go of the buffers a context's end took with it (SokolSystem::shutdown)
        static void forgetTracked();
    };
}

#endif /* SokolBuffer_h */

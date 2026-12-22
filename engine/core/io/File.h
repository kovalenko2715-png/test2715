//
// Inspired by work of Jari Komppa in SoLoud audio engine
// https://sol.gfxile.net/soloud/file.html
// Modified by Eduardo Doria.
//

// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef FILE_H
#define FILE_H

#include "FileData.h"

#include <memory>

namespace jasperengine {

    // A file read or written in place. A read of a content path (asset://, lua://, shader://,
    // content://, asset-relative) that a mounted pack holds reads the pack's entry in parts
    // (ResourcePack::RangeReader), with no FILE behind it (getFilePtr() is null); anything else,
    // and every write, is the file system's file. Data::open reads in the same order.
    class JASPERENGINE_API File: public FileData {
        friend class Data;
        // its readBuild: the build's own copy, the bundles' layer passed by
        friend class ResourcePack;
    protected:
        FILE *fileHandle;
        // the pack's entry, when it is one (shared by copies, as the FILE is)
        struct Packed;
        std::shared_ptr<Packed> packed;

    private:
        // the file system's file alone (Data::open asked the pack already)
        unsigned int openOnDisk(const char *aFilename, bool write);

    public:

        File();
        File(FILE *fp);
        File(const char *aFilename, bool write = false);

        File(const File& f);
        File& operator = ( const File& f );

        virtual ~File();

        virtual int eof();
        virtual unsigned int read(unsigned char *aDst, unsigned int aBytes);
        virtual unsigned int write(unsigned char *aSrc, unsigned int aBytes);
        virtual unsigned int length();
        virtual void seek(int aOffset);
        virtual unsigned int pos();
        virtual FILE * getFilePtr();

        unsigned int open(const char *aFilename, bool write = false);
        void flush();
        void close();
    };
    
}


#endif

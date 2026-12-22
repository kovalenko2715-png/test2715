//
// Inspired by work of Jari Komppa in SoLoud audio engine
// https://sol.gfxile.net/soloud/file.html
// Modified by Eduardo Doria.
//

// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "File.h"

#include "ContentReads.h"
#include "ResourcePack.h"
#include "System.h"
#include "StrippedAssets.h"
#include "watch/SharedFileReader.h"

#include <algorithm>

using namespace jasperengine;

struct File::Packed {
    ResourcePack::RangeReader reader;
    uint64_t position = 0;
};

File::File(){
    fileHandle = NULL;
}

File::File(FILE *fp) {
    this->fileHandle = fp;
}

File::File(const char *aFilename, bool write){
    fileHandle = NULL;   // open() leaves it untouched on an invalid filename
    open(aFilename, write);
}

File::File(const File& f){
    this->fileHandle = f.fileHandle;
    this->packed = f.packed;
}

File& File::operator = ( const File& f ){
    this->fileHandle = f.fileHandle;
    this->packed = f.packed;

    return *this;
}

File::~File() {
    if (fileHandle)
        close();
}

int File::eof() {
    if (packed)
        return packed->position >= packed->reader.size() ? 1 : 0;
    return feof(fileHandle);
}

unsigned int File::read(unsigned char *aDst, unsigned int aBytes) {
    if (packed){
        const uint64_t size = packed->reader.size();
        const unsigned int count = (unsigned int)std::min<uint64_t>(aBytes, size - std::min(size, packed->position));
        if (count == 0 || !packed->reader.readRange(packed->position, aDst, count))
            return 0;
        packed->position += count;
        return count;
    }
    return (unsigned int)fread(aDst, 1, aBytes, fileHandle);
}

unsigned int File::write(unsigned char *aSrc, unsigned int aBytes){
    if (!fileHandle)
        return 0;
    unsigned int r = (unsigned int)fwrite(aSrc, 1, aBytes, fileHandle);
    System::instance().syncFileSystem();
    return r;
}

unsigned int File::length() {
    if (packed)
        return (unsigned int)packed->reader.size();
    int pos = ftell(fileHandle);
    fseek(fileHandle, 0, SEEK_END);
    int len = ftell(fileHandle);
    fseek(fileHandle, pos, SEEK_SET);
    return len;
}

void File::seek(int aOffset) {
    if (packed){
        // as fseek: a negative position is refused, one past the end reads nothing
        if (aOffset >= 0)
            packed->position = (uint64_t)aOffset;
        return;
    }
    fseek(fileHandle, aOffset, SEEK_SET);
}

unsigned int File::pos() {
    if (packed)
        return (unsigned int)packed->position;
    return ftell(fileHandle);
}

FILE *File::getFilePtr() {
    return fileHandle;
}

unsigned int File::open(const char *aFilename, bool write){
    if (!aFilename)
        return FileErrors::INVALID_PARAMETER;
#ifdef JASPERENGINE_EDITOR
    // the editor's Play trace (content bundles R41); a player has no such call
    if (!write)
        ContentReads::opened(aFilename);
#endif
    if (!write && ResourcePack::contains(aFilename)){
        auto entry = std::make_shared<Packed>();
        if (entry->reader.open(aFilename)){
            close();
            packed = std::move(entry);
            return FileErrors::FILEDATA_OK;
        }
        // a mounted bundle's copy that failed its check: the build's older copy does not stand in
        if (entry->reader.refused())
            return FileErrors::FILE_NOT_FOUND;
    }
    // a file only a bundle that is not active holds: its loose copy is not read either
    if (!write && ResourcePack::hidden(aFilename))
        return FileErrors::FILE_NOT_FOUND;
    return openOnDisk(aFilename, write);
}

unsigned int File::openOnDisk(const char *aFilename, bool write){
    if (!aFilename)
        return FileErrors::INVALID_PARAMETER;
    packed.reset();
    std::string systemPath = FileData::getSystemPath(aFilename);
    if (!write){
#ifdef _WIN32
        // shares delete too, so another program's safe-save (rename over the file) does not
        // fail while this read is open (S05 R17)
        fileHandle = SharedFileReader::openStream(systemPath.c_str());
        if (!fileHandle)
#endif
        fileHandle = System::instance().platformFopen(systemPath.c_str(), "rb");
    }else{
        fileHandle = System::instance().platformFopen(systemPath.c_str(), "w+b");
    }
    if (!fileHandle){
        // a Development Build names the setting that left the file out (S98 REQ-10)
        if (!write) StrippedAssets::explainMissing(aFilename);
        return FileErrors::FILE_NOT_FOUND;
    }
    // editor Play: a file a build would leave out (scene-check-presets-build-content R14); the
    // check first, so a player (never checking) builds no string per open
    if (!write && StrippedAssets::checking()) StrippedAssets::noteLoad(aFilename);
    return FileErrors::FILEDATA_OK;
}

void File::flush(){
    if (fileHandle)
        fflush(fileHandle);
}

void File::close(){
    packed.reset();
    // idempotent: an explicit close() followed by the destructor must not fclose twice
    if (fileHandle){
        fclose(fileHandle);
        fileHandle = NULL;
    }
}

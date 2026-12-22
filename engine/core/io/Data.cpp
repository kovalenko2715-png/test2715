//
// Inspired by work of Jari Komppa in SoLoud audio engine
// https://sol.gfxile.net/soloud/file.html
// Modified by Eduardo Doria.
//

// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Data.h"
#include "ContentReads.h"
#include "ResourcePack.h"
#include "jobs/JobSystem.h"
#include "profiler/LoadTiming.h"

#include <string.h>
#include <memory>

using namespace jasperengine;

Data::Data(): dataPtr(NULL), dataLength(0), offset(0), dataOwned(false) {

}

Data::Data(unsigned char *aData, unsigned int aDataLength, bool aCopy, bool aTakeOwnership): Data(){
    open(aData, aDataLength, aCopy, aTakeOwnership);
}

Data::Data(const char *aFilename): Data(){
    open(aFilename);
}

Data::Data(const Data& d){
    this->dataLength = d.dataLength;
    this->offset = d.offset;
    this->dataOwned = d.dataOwned;

    this->dataPtr = new unsigned char[this->dataLength];
    memcpy(this->dataPtr, d.dataPtr, this->dataLength);
}

Data& Data::operator = (const Data& d){
    this->dataLength = d.dataLength;
    this->offset = d.offset;
    this->dataOwned = d.dataOwned;

    this->dataPtr = new unsigned char[this->dataLength];
    memcpy(this->dataPtr, d.dataPtr, this->dataLength);

    return *this;
}

Data::~Data() {
    if (dataOwned)
        delete[] dataPtr;
}

unsigned int Data::read(unsigned char *aDst, unsigned int aBytes) {
    if (offset + aBytes >= dataLength)
        aBytes = dataLength - offset;

    memcpy(aDst, dataPtr + offset, aBytes);
    offset += aBytes;

    return aBytes;
}

unsigned int Data::write(unsigned char *aSrc, unsigned int aBytes) {
    if (dataLength > 0 || offset > 0)
        return 0;

    dataLength = aBytes;
    dataPtr = (unsigned char*)malloc(aBytes);
    memcpy(dataPtr + offset, aSrc, aBytes);
    offset += aBytes;

    return aBytes;
}

unsigned int Data::length() {
    return dataLength;
}

void Data::seek(int aOffset) {
    if (aOffset >= 0)
        offset = aOffset;
    else
        offset = dataLength + aOffset;
    if (offset > dataLength-1)
        offset = dataLength-1;
}

unsigned int Data::pos() {
    return offset;
}

unsigned char * Data::getMemPtr() {
    return dataPtr;
}

unsigned int Data::open(unsigned char *aData, unsigned int aDataLength, bool aCopy, bool aTakeOwnership) {
    if (aData == NULL || aDataLength == 0)
        return FileErrors::INVALID_PARAMETER;

    if (dataOwned)
        delete[] dataPtr;
    dataPtr = 0;
    offset = 0;

    dataLength = aDataLength;

    if (aCopy)
    {
        dataOwned = true;
        dataPtr = new unsigned char[aDataLength];
        if (dataPtr == NULL)
            return FileErrors::OUT_OF_MEMORY;
        memcpy(dataPtr, aData, aDataLength);
        return FileErrors::FILEDATA_OK;
    }

    dataPtr = aData;
    dataOwned = aTakeOwnership;
    return FileErrors::FILEDATA_OK;
}

unsigned int Data::open(const char *aFilename) {
#if JASPERENGINE_PROFILER
    // a synchronous asset read (docs/specs/profiler-attribution.md R9): while load timing records,
    // except inside the asset I/O service's own read, which records itself
    if (aFilename && loadtiming::isRecording() && !loadtiming::isSuppressed()) {
        const loadtiming::ReadContext context = loadtiming::currentContext();
        const uint64_t start = loadtiming::nowNs();
        const unsigned int result = openPath(aFilename);
        if (result == FileErrors::FILEDATA_OK) {
            const double ms = (double)(loadtiming::nowNs() - start) / 1.0e6;
            loadtiming::noteRead(aFilename, dataLength, start, ms, jobs::isMainThread() ? ms : 0.0, false, context);
        }
        return result;
    }
#endif
    return openPath(aFilename);
}

unsigned int Data::openPath(const char *aFilename) {
    if (!aFilename)
        return FileErrors::INVALID_PARAMETER;
#ifdef JASPERENGINE_EDITOR
    // the editor's Play trace (content bundles R41); a player has no such call
    ContentReads::opened(aFilename);
#endif
    if (dataOwned)
        delete[] dataPtr;
    dataPtr = 0;
    dataLength = 0;
    dataOwned = false;
    offset = 0;

    std::unique_ptr<unsigned char[]> packedData;
    unsigned int packedSize = 0;
    bool refused = false;
    if (ResourcePack::readOwned(aFilename, packedData, packedSize, &refused)) {
        dataLength = packedSize;
        dataPtr = packedData.release();
        dataOwned = true;
        return FileErrors::FILEDATA_OK;
    }
    // a mounted bundle's copy that failed its check: the build's older copy does not stand in
    if (refused)
        return FileErrors::FILE_NOT_FOUND;

    File df;
    int res = df.openOnDisk(aFilename, false);
    if (res != 0)
        return res;

    dataLength = df.length();
    dataPtr = new unsigned char[dataLength];
    if (dataPtr == NULL)
        return FileErrors::OUT_OF_MEMORY;
    // what the read gave: a file rewritten since its length was asked is shorter, and the rest of
    // this memory is not its content
    dataLength = df.read(dataPtr, dataLength);
    dataOwned = true;
    return FileErrors::FILEDATA_OK;
}

unsigned int Data::open(File *aFile) {
    if (dataOwned)
        delete[] dataPtr;
    dataPtr = 0;
    offset = 0;

    dataLength = aFile->length();
    dataPtr = new unsigned char[dataLength];
    if (dataPtr == NULL)
        return FileErrors::OUT_OF_MEMORY;
    // (what the read gave, as above)
    dataLength = aFile->read(dataPtr, dataLength);
    dataOwned = true;
    return FileErrors::FILEDATA_OK;
}

int Data::eof() {
    if (offset >= dataLength)
        return 1;
    return 0;
}

/*
 * Copyright 2024-2025 Jay Logue
 * 
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 * 
 *     http://www.apache.org/licenses/LICENSE-2.0
 * 
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <ctype.h>
#include <inttypes.h>

#include "hardware/flash.h"
#include "hardware/sync.h"

#include "ConsoleAdapter.h"
#include "FileLib.h"
#include "crc32.h"

// Library layout
// --------------
// A sequence of 4-byte aligned records, each a FileHeader followed by the file
// data.  The sequence ends at the first position that does not hold a valid
// record.
//
// Files can be added at runtime.  A deleted file keeps its record, but has
// its Checksum programmed to 0 (flash bits can always be cleared in place),
// so the scan skips over it.
//
// Libraries written by mkfilelib.py end in zero padding, which cannot be
// appended to without an erase.  In that case the first new file starts at
// the next sector and is flagged with kContinuationFlag in its Length, which
// tells the scan to continue there.  Without the flag, stale data left in
// later sectors by an earlier, larger library would show up as files.

struct alignas(4) FileHeader final
{
    uint32_t Checksum;
    uint32_t Length;
    char Name[MAX_FILE_NAME_LEN];
    uint8_t Data[0];

    static constexpr uint32_t kContinuationFlag = 0x80000000;

    enum State { Invalid, Valid, Deleted };

    State GetState(void) const;
    uint32_t DataLen(void) const { return Length & ~kContinuationFlag; }
    bool IsContinuation(void) const { return (Length & kContinuationFlag) != 0; }
    const uint8_t * Next(void) const;
};

static_assert(sizeof(FileHeader) == 8 + MAX_FILE_NAME_LEN, "unexpected FileHeader size");

const FileHeader * FileLib::sFileIndex[MAX_FILES];
size_t FileLib::sNumFiles;
const uint8_t * FileLib::sChainEnd;
const uint8_t * FileLib::sFreeStart;

// Start and end of file storage area in flash.
// Defined in linker script.
extern uint8_t __FileStorageStart;
extern uint8_t __FileStorageEnd;

static inline size_t AlignUp4(size_t n) { return (n + 3) & ~(size_t)3; }

static bool IsErased(const uint8_t * start, const uint8_t * end)
{
    for (auto p = start; p < end; p++) {
        if (*p != 0xFF) {
            return false;
        }
    }
    return true;
}

// Determine where a new file can be written given the end of the record chain.
// This is the chain end itself if the rest of its sector is erased, otherwise
// the start of the next sector.
static const uint8_t * FindFreeStart(const uint8_t * chainEnd)
{
    if (chainEnd >= &__FileStorageEnd) {
        return &__FileStorageEnd;
    }
    const uint8_t * sectorEnd = (const uint8_t *)(((uintptr_t)chainEnd & ~(uintptr_t)(FLASH_SECTOR_SIZE - 1)) + FLASH_SECTOR_SIZE);
    return IsErased(chainEnd, sectorEnd) ? chainEnd : sectorEnd;
}

void FileLib::Init(void)
{
    sNumFiles = 0;

    // Scan the file storage area in flash for valid files and build an index
    const uint8_t * pos = &__FileStorageStart;
    while (true) {
        auto file = (const FileHeader *)pos;
        auto state = file->GetState();

        if (state == FileHeader::Invalid) {
            const uint8_t * freeStart = FindFreeStart(pos);
            if (freeStart != pos && freeStart < &__FileStorageEnd) {
                auto next = (const FileHeader *)freeStart;
                if (next->GetState() != FileHeader::Invalid && next->IsContinuation()) {
                    pos = freeStart;
                    continue;
                }
            }
            sChainEnd = pos;
            sFreeStart = freeStart;
            break;
        }

        if (state == FileHeader::Valid && sNumFiles < MAX_FILES) {
            sFileIndex[sNumFiles++] = file;
        }
        pos = file->Next();
    }
}

size_t FileLib::NumFiles(void)
{
    return sNumFiles;
}

bool FileLib::GetFile(size_t index, const char *& fileName, const uint8_t*& data, size_t& len)
{
    if (index < sNumFiles) {
        fileName = sFileIndex[index]->Name;
        data = sFileIndex[index]->Data;
        len = sFileIndex[index]->DataLen();
        return true;
    }
    else {
        fileName = NULL;
        data = NULL;
        len = 0;
        return false;
    }
}

const char * FileLib::GetFileName(size_t index)
{
    return (index < sNumFiles) ? sFileIndex[index]->Name : NULL;
}

int FileLib::Find(const char * name)
{
    for (size_t i = 0; i < sNumFiles; i++) {
        if (strncmp(sFileIndex[i]->Name, name, MAX_FILE_NAME_LEN) == 0) {
            return (int)i;
        }
    }
    return -1;
}

size_t FileLib::FreeSpace(void)
{
    size_t avail = (size_t)(&__FileStorageEnd - sFreeStart);
    return (avail > sizeof(FileHeader)) ? ((avail - sizeof(FileHeader)) & ~(size_t)3) : 0;
}

// Run a flash operation with interrupts disabled.
template <typename F>
static void WithInterruptsDisabled(F op)
{
    uint32_t intState = save_and_disable_interrupts();
    op();
    restore_interrupts(intState);
}

FileLib::Result FileLib::Add(const char * name, const uint8_t * data, size_t len)
{
    size_t nameLen = strlen(name);
    if (nameLen == 0 || nameLen >= MAX_FILE_NAME_LEN) {
        return kInvalidName;
    }
    for (size_t i = 0; i < nameLen; i++) {
        if (!isprint((unsigned char)name[i])) {
            return kInvalidName;
        }
    }
    if (len == 0) {
        return kEmptyFile;
    }
    if (sNumFiles >= MAX_FILES) {
        return kTooManyFiles;
    }
    if (len > FreeSpace()) {
        return kNoSpace;
    }

    const uint8_t * dst = sFreeStart;
    size_t recSize = AlignUp4(sizeof(FileHeader) + len);

    // Build the header.  The checksum covers everything but itself.
    FileHeader hdr = { };
    hdr.Length = (uint32_t)len | ((dst != sChainEnd) ? FileHeader::kContinuationFlag : 0);
    memcpy(hdr.Name, name, nameLen);
    uint32_t crc = crc32_update(0, (const uint8_t *)&hdr.Length, sizeof(FileHeader) - sizeof(hdr.Checksum));
    hdr.Checksum = crc32_update(crc, data, len);

    // Erase the sectors that start within the new record.  (The sector
    // containing dst is only erased if dst is at its start.)
    const uint8_t * recEnd = dst + recSize;
    for (auto sector = (const uint8_t *)((uintptr_t)dst & ~(uintptr_t)(FLASH_SECTOR_SIZE - 1));
         sector < recEnd; sector += FLASH_SECTOR_SIZE) {
        if (sector >= dst) {
            WithInterruptsDisabled([&] {
                flash_range_erase((uint32_t)sector - XIP_BASE, FLASH_SECTOR_SIZE);
            });
        }
    }

    // Program the record one flash page at a time.  Bytes of a page outside of
    // the record are written as 0xFF, which leaves the flash unchanged.
    uint8_t page[FLASH_PAGE_SIZE];
    for (auto pageAddr = (const uint8_t *)((uintptr_t)dst & ~(uintptr_t)(FLASH_PAGE_SIZE - 1));
         pageAddr < recEnd; pageAddr += FLASH_PAGE_SIZE) {
        memset(page, 0xFF, sizeof(page));
        for (size_t i = 0; i < sizeof(page); ) {
            const uint8_t * addr = pageAddr + i;
            if (addr < dst || addr >= recEnd) {
                i++;
                continue;
            }
            size_t off = (size_t)(addr - dst);
            const uint8_t * src;
            size_t srcAvail;
            if (off < sizeof(FileHeader)) {
                src = (const uint8_t *)&hdr + off;
                srcAvail = sizeof(FileHeader) - off;
            }
            else if (off - sizeof(FileHeader) < len) {
                src = data + (off - sizeof(FileHeader));
                srcAvail = len - (off - sizeof(FileHeader));
            }
            else {
                i++;    // alignment padding
                continue;
            }
            size_t n = MIN(srcAvail, sizeof(page) - i);
            memcpy(page + i, src, n);
            i += n;
        }
        WithInterruptsDisabled([&] {
            flash_range_program((uint32_t)pageAddr - XIP_BASE, page, sizeof(page));
        });
    }

    sFileIndex[sNumFiles++] = (const FileHeader *)dst;
    sChainEnd = sFreeStart = recEnd;

    return kOk;
}

bool FileLib::Remove(size_t index)
{
    if (index >= sNumFiles) {
        return false;
    }

    // Clear the checksum in place; all other flash bytes in the page are
    // written as 0xFF, i.e. left unchanged.
    const uint8_t * hdrAddr = (const uint8_t *)sFileIndex[index];
    const uint8_t * pageAddr = (const uint8_t *)((uintptr_t)hdrAddr & ~(uintptr_t)(FLASH_PAGE_SIZE - 1));
    uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xFF, sizeof(page));
    memset(page + (hdrAddr - pageAddr), 0, sizeof(uint32_t));
    WithInterruptsDisabled([&] {
        flash_range_program((uint32_t)pageAddr - XIP_BASE, page, sizeof(page));
    });

    for (size_t i = index + 1; i < sNumFiles; i++) {
        sFileIndex[i - 1] = sFileIndex[i];
    }
    sNumFiles--;

    return true;
}

bool FileLib::IsLibraryData(const void * ptr)
{
    return (const uint8_t *)ptr >= &__FileStorageStart && (const uint8_t *)ptr < &__FileStorageEnd;
}

size_t FileLib::Compact(ProgressFn progress, void * ctx)
{
    // The library is rewritten in place, one sector at a time.  Output never
    // runs ahead of the input being read, so each sector's replacement
    // content can be read into RAM before the sector is erased.
    static uint8_t sBuf[FLASH_SECTOR_SIZE];

    const uint8_t * oldFreeStart = sFreeStart;

    // Plan the new location of each file.
    // (Headers are captured now, since the old copies get overwritten.)
    const FileHeader * oldFiles[MAX_FILES];
    uint32_t dataLen[MAX_FILES];
    const uint8_t * newPos[MAX_FILES];
    const uint8_t * outEnd = &__FileStorageStart;
    for (size_t i = 0; i < sNumFiles; i++) {
        oldFiles[i] = sFileIndex[i];
        dataLen[i] = oldFiles[i]->DataLen();
        newPos[i] = outEnd;
        outEnd += AlignUp4(sizeof(FileHeader) + dataLen[i]);
    }

    size_t fileIdx = 0;        // file being copied to the output
    size_t recOff = 0;         // offset within its record
    uint8_t hdr[sizeof(FileHeader)];

    for (auto sector = &__FileStorageStart; sector < outEnd; sector += FLASH_SECTOR_SIZE) {

        // Collect the next sector's worth of output
        memset(sBuf, 0xFF, sizeof(sBuf));
        size_t n = 0;
        while (n < sizeof(sBuf) && fileIdx < sNumFiles) {
            const FileHeader * file = oldFiles[fileIdx];
            size_t recSize = AlignUp4(sizeof(FileHeader) + dataLen[fileIdx]);

            if (recOff == 0) {
                // The gap that the continuation flag bridged is gone, so
                // clear the flag and fix up the checksum.
                memcpy(hdr, file, sizeof(hdr));
                FileHeader * h = (FileHeader *)hdr;
                if (h->IsContinuation()) {
                    h->Length = dataLen[fileIdx];
                    uint32_t crc = crc32_update(0, (const uint8_t *)&h->Length, sizeof(FileHeader) - sizeof(h->Checksum));
                    h->Checksum = crc32_update(crc, file->Data, dataLen[fileIdx]);
                }
            }

            size_t take = MIN(sizeof(sBuf) - n, recSize - recOff);
            memcpy(sBuf + n, (const uint8_t *)file + recOff, take);
            if (recOff < sizeof(hdr)) {
                size_t hdrBytes = MIN(take, sizeof(hdr) - recOff);
                memcpy(sBuf + n, hdr + recOff, hdrBytes);
            }
            n += take;
            recOff += take;
            if (recOff == recSize) {
                fileIdx++;
                recOff = 0;
            }
        }

        // Rewrite the sector if it changed
        if (memcmp(sector, sBuf, sizeof(sBuf)) != 0) {
            WithInterruptsDisabled([&] {
                flash_range_erase((uint32_t)sector - XIP_BASE, FLASH_SECTOR_SIZE);
            });
            for (size_t off = 0; off < sizeof(sBuf); off += FLASH_PAGE_SIZE) {
                if (!IsErased(sBuf + off, sBuf + off + FLASH_PAGE_SIZE)) {
                    WithInterruptsDisabled([&] {
                        flash_range_program((uint32_t)sector + (uint32_t)off - XIP_BASE, sBuf + off, FLASH_PAGE_SIZE);
                    });
                }
            }
        }

        if (progress != NULL) {
            progress(ctx);
        }
    }

    // Erase any remaining sectors that still hold old data, so that all
    // space after the last file is erased.
    const uint8_t * sector = (const uint8_t *)(((uintptr_t)outEnd + FLASH_SECTOR_SIZE - 1) & ~(uintptr_t)(FLASH_SECTOR_SIZE - 1));
    for (; sector < oldFreeStart && sector < &__FileStorageEnd; sector += FLASH_SECTOR_SIZE) {
        if (!IsErased(sector, sector + FLASH_SECTOR_SIZE)) {
            WithInterruptsDisabled([&] {
                flash_range_erase((uint32_t)sector - XIP_BASE, FLASH_SECTOR_SIZE);
            });
        }
        if (progress != NULL) {
            progress(ctx);
        }
    }

    for (size_t i = 0; i < sNumFiles; i++) {
        sFileIndex[i] = (const FileHeader *)newPos[i];
    }
    sChainEnd = sFreeStart = outEnd;

    return (size_t)(oldFreeStart - outEnd);
}

FileHeader::State FileHeader::GetState(void) const
{
    // Verify the file falls entirely within the expected flash range.
    const uint8_t * fileStart = (const uint8_t *)this;
    if (fileStart < &__FileStorageStart || fileStart >= &__FileStorageEnd) {
        return Invalid;
    }
    size_t avail = (size_t)(&__FileStorageEnd - fileStart);
    if (avail < sizeof(FileHeader)) {
        return Invalid;
    }
    uint32_t len = DataLen();
    if (len == 0 || len > avail - sizeof(FileHeader)) {
        return Invalid;
    }

    // A zero checksum marks a deleted file
    if (Checksum == 0) {
        return Deleted;
    }

    // Verify the checksum
    size_t checksumLen = (sizeof(FileHeader) + len) - sizeof(Checksum);
    uint32_t expectedChecksum = crc32((const uint8_t *)&Length, checksumLen);
    return (Checksum == expectedChecksum) ? Valid : Invalid;
}

const uint8_t * FileHeader::Next(void) const
{
    // Get a pointer to the file immediately following the current file.
    return ((const uint8_t *)this) + AlignUp4(sizeof(FileHeader) + DataLen());
}

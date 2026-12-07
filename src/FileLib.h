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

#ifndef FILE_LIB_H
#define FILE_LIB_H

struct FileHeader;

class FileLib final
{
public:
    static void Init(void);
    static size_t NumFiles(void);
    static bool GetFile(size_t index, const char *& fileName, const uint8_t *& data, size_t& len);
    static const char * GetFileName(size_t index);

    // Returns the index of the file with the given name, or -1.
    static int Find(const char * name);

    // Largest file (in bytes) that can currently be added.
    static size_t FreeSpace(void);

    enum Result {
        kOk,
        kInvalidName,
        kEmptyFile,
        kTooManyFiles,
        kNoSpace,
    };

    // Append a new file to the library in flash.
    static Result Add(const char * name, const uint8_t * data, size_t len);

    // Mark a file as deleted.  Space is not reclaimed.
    static bool Remove(size_t index);

    // True if the pointer lies within the flash storage area of the library.
    static bool IsLibraryData(const void * ptr);

    typedef void (*ProgressFn)(void * ctx);

    // Rewrite the library without deleted files, reclaiming their space.
    // Moves the remaining files, so pointers previously obtained from GetFile
    // become invalid.  Not safe against power loss while running.  Calls
    // progress (if given) after each flash sector.  Returns the number of
    // bytes reclaimed.
    static size_t Compact(ProgressFn progress = NULL, void * ctx = NULL);

private:
    static const FileHeader * sFileIndex[MAX_FILES];
    static size_t sNumFiles;
    static const uint8_t * sChainEnd;
    static const uint8_t * sFreeStart;
};

#endif // FILE_LIB_H

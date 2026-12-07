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

#include <inttypes.h>
#include <string.h>
#include <ctype.h>
#include <functional>

#include "ConsoleAdapter.h"
#include "BootstrapLoader.h"
#include "AbsoluteLoader.h"
#include "LDADataSource.h"
#include "SimpleDataSource.h"
#include "UploadFileMode.h"
#include "XmodemSender.h"
#include "Settings.h"
#include "Menu.h"

static void MountPaperTape(Port& uiPort);
static void AdapterStatus(Port& uiPort);
static void AdapterVersion(Port& uiPort);
static void LoadFile(Port& uiPort);
static void LoadBootstrapLoader(Port& uiPort);
static void LoadAbsoluteLoader(Port& uiPort);
static void LoadLDAFile(Port& uiPort, const char * fileName, const uint8_t * fileData, size_t fileLen);
static void LoadSimpleFile(Port& uiPort, const char * fileName, const uint8_t * fileData, size_t fileLen);
static void UploadAndLoadFile(Port& uiPort);
static void LoadPreviouslyUploadedFile(Port& uiPort);
static char SelectFile(Port& uiPort, const char * title, bool includeBootstrap, bool libraryOnly = false);
static const Menu * BuildFileMenu(const char * title, bool includeBootstrap, bool libraryOnly = false);
static void FileLibraryMenu(Port& uiPort);
static int SelectLibraryFile(Port& uiPort, const char * title);
static void SaveUploadedFile(Port& uiPort);
static void ExportFile(Port& uiPort);
static void DeleteFile(Port& uiPort);
static void CompactLibrary(Port& uiPort);
static const char * DescribeFile(const uint8_t * fileData, size_t fileLen, char * buf, size_t bufSize);
static bool GetString(Port& uiPort, char * buf, size_t bufSize);
static void SettingsMenu(Port& uiPort);
static void DiagMenu(Port& uiPort);
static void EnableTransparentMode(Port& uiPort);
static bool GetSystemMemorySize(Port& uiPort, uint32_t& memSizeKW);
static bool GetYesNo(Port& uiPort, bool& val, bool defaultVal);
static bool GetInteger(Port& uiPort, uint32_t& val, unsigned base, uint32_t defaultVal = UINT32_MAX);
static bool GetSerialConfig(Port& uiPort, const char * title, SerialConfig& serialConfig, bool sclPort = false);
static bool GetShowPTRProgress(Port& uiPort, Settings::ShowPTRProgress_t& showProgressBar);
static const char * ToString(const SerialConfig& serialConfig, char * buf, size_t bufSize);
static const char * ToString(bool val, char * buf, size_t bufSize);
static const char * ToString(Settings::ShowPTRProgress_t val, char * buf, size_t bufSize);

void MenuMode(Port& uiPort)
{
    static const MenuItem sMenuItems[] = {
        { 'm', "Mount paper tape"               },
        { 'u', "Unmount paper tape"             },
        { 's', "Adapter status"                 },
        { 'l', "Load file using M93xx console"  },
        { 'f', "File library"                   },
        { 'S', "Adapter settings"               },
        { 'v', "Adapter version"                },
        MenuItem::SEPARATOR(),
        { '\e', "Return to terminal mode"       },
        { MENU_KEY, "Send menu character"       },
        { 'T', "Enter transparent mode"         },
        MenuItem::HIDDEN(CTRL_C),
        MenuItem::HIDDEN(CTRL_D),
        MenuItem::END()
    };
    static const Menu sMenu = {
        .Title = "MAIN MENU:",
        .Items = sMenuItems,
        .NumCols = 2,
        .ColWidth = 28,
        .ColMargin = 2
    };

    sMenu.Show(uiPort);

    switch (sMenu.GetSelection(uiPort)) {
    case MENU_KEY:
        gSCLPort.Write(MENU_KEY);
        break;
    case 'm':
        MountPaperTape(uiPort);
        break;
    case 'u':
        PaperTapeReader::Unmount();
        break;
    case 's':
        AdapterStatus(uiPort);
        break;
    case 'l':
        LoadFile(uiPort);
        break;
    case 'f':
        FileLibraryMenu(uiPort);
        break;
    case 'S':
        SettingsMenu(uiPort);
        break;
    case 'v':
        AdapterVersion(uiPort);
        break;
    case 'T':
        EnableTransparentMode(uiPort);
        break;
    case CTRL_D:
        DiagMenu(uiPort);
        break;
    default:
        break;
    }
}

static inline
char FileIndexToSelector(size_t index)
{
    return (char)(index < 10 ? '0' + index : 'a' + (index - 10));
}

static inline
size_t SelectorToFileIndex(char sel)
{
    return (isdigit(sel) ? sel - '0' : (sel - 'a') + 10);
}

void MountPaperTape(Port& uiPort)
{
    const char * fileName;
    const uint8_t * fileData;
    size_t fileLen;
    
    char sel = SelectFile(uiPort, "MOUNT PAPER TAPE:", false);
    switch (sel) {
    case 'A':
        fileName = "Absolute Loader";
        fileData = gAbsoluteLoaderPaperTapeFile;
        fileLen = gAbsoluteLoaderPaperTapeFileLen;
        break;
    case 'X':
        if (!UploadFileMode(uiPort)) {
            return;
        }
        /* fall thru */
    case 'P':
        fileName = "UPLOADED FILE";
        fileData = gUploadedFile;
        fileLen = gUploadedFileLen;
        break;
    case CTRL_C:
    case '\e':
    case 0:
        return;
    default:
        FileLib::GetFile(SelectorToFileIndex(sel), fileName, fileData, fileLen);
        break;
    }

    PaperTapeReader::Mount(fileName, fileData, fileLen);

    uiPort.Printf(TITLE_PREFIX "MOUNTED PAPER TAPE: %s (%u bytes)\r\n", 
        PaperTapeReader::TapeName(), PaperTapeReader::TapeLength());
}

void AdapterStatus(Port& uiPort)
{
    char buf[30];

    uiPort.Write("\r\n" TITLE_PREFIX "ADAPTER STATUS:\r\n");

    uiPort.Printf("  SCL Port: %s (%s), %s, %s\r\n",
        ToString(gSCLPort.GetConfig(), buf, sizeof(buf)),
        (Settings::SCLConfigFollowsUSB && gSCLPort.GetConfig() != Settings::SCLConfig) 
            ? "set via USB"
            : "default",
        gSCLPort.IsConnected() ? "connected" : "disconnected",
        gSCLPort.IsPowered() ? "powered" : "unpowered"
    );

    uiPort.Printf("  AUX Port: %s (%s)\r\n",
        ToString(gAuxPort.GetConfig(), buf, sizeof(buf)),
        (Settings::AuxConfigFollowsUSB && gAuxPort.GetConfig() != Settings::AuxConfig) 
            ? "set via USB"
            : "default"
    );

    if (PaperTapeReader::IsMounted()) {
        uiPort.Printf("  Paper Tape Reader: %s\r\n    Position: %" PRIu32 "/%" PRIu32 " (%" PRIu32 "%%)\r\n", 
            PaperTapeReader::TapeName(),
            PaperTapeReader::TapePosition(),
            PaperTapeReader::TapeLength(),
            (PaperTapeReader::TapePosition() * 100) / PaperTapeReader::TapeLength());
    }
    else {
        uiPort.Write("  Paper Tape Reader: No tape mounted\r\n");
    }
}

void AdapterVersion(Port& uiPort)
{
#if !defined(GIT_COMMIT_ID)
#define GIT_COMMIT_ID "unknown"
#endif

#if !defined(GIT_BRANCH)
#define GIT_BRANCH "unknown"
#endif

    static const uint32_t kCompatibleHWRevs[] = COMPATIBLE_HW_REVS;
    static constexpr size_t kNumCompatibleHWRevs = sizeof(kCompatibleHWRevs) / sizeof(kCompatibleHWRevs[0]);

    uiPort.Printf(
        "\r\n"
        TITLE_PREFIX "PDP-11/05 Console Adapter V2\r\n"
        "  Target Hardware Revision: %.2g",
        ((double)HW_REV) / 10);

    if (kNumCompatibleHWRevs != 0) {
        uiPort.Write(" (compatible with");
        for (size_t i = 0; i < kNumCompatibleHWRevs; i++) {
            uiPort.Printf(" %.2g", ((double)kCompatibleHWRevs[i]) / 10);
        }
        uiPort.Write(")");
    }
    uiPort.Write("\r\n");

    uiPort.Write(
        "  Build Time: " __DATE__ " " __TIME__ "\r\n"
        "  Commit Id: " GIT_COMMIT_ID " (branch " GIT_BRANCH ")\r\n\r\n");
}

void LoadFile(Port& uiPort)
{
    const char *fileName;
    const uint8_t *fileData;
    size_t fileLen;

    char sel = SelectFile(uiPort, "LOAD FILE:", true);
    switch (sel) {
    case 'A':
        LoadAbsoluteLoader(uiPort);
        break;
    case 'B':
        LoadBootstrapLoader(uiPort);
        break;
    case 'X':
        UploadAndLoadFile(uiPort);
        break;
    case 'P':
        LoadPreviouslyUploadedFile(uiPort);
        break;
    case CTRL_C:
    case '\e':
    case 0:
        break;
    default:
        FileLib::GetFile(SelectorToFileIndex(sel), fileName, fileData, fileLen);
        if (LDAReader::IsValidLDAFile(fileData, fileLen)) {
            LoadLDAFile(uiPort, fileName, fileData, fileLen);
        }
        else {
            LoadSimpleFile(uiPort, fileName, fileData, fileLen);
        }
    }
}

void LoadBootstrapLoader(Port& uiPort)
{
    uint32_t memSizeKW;

    if (!GetSystemMemorySize(uiPort, memSizeKW)) {
        return;
    }

    uint16_t loadAddr = BootstrapLoaderDataSource::MemSizeToLoadAddr(memSizeKW);

    BootstrapLoaderDataSource dataSource(loadAddr);

    const char nameFormat[] = "Bootstrap Loader (load address %06o)";
    char nameBuf[sizeof(nameFormat) + 6];
    snprintf(nameBuf, sizeof(nameBuf), nameFormat, loadAddr);

    LoadFileMode(uiPort, dataSource, nameBuf);
}

void LoadAbsoluteLoader(Port& uiPort)
{
    uint32_t memSizeKW;

    if (!GetSystemMemorySize(uiPort, memSizeKW)) {
        return;
    }

    uint16_t loadAddr = AbsoluteLoaderDataSource::MemSizeToLoadAddr(memSizeKW);

    AbsoluteLoaderDataSource dataSource(loadAddr);

    const char nameFormat[] = "Absolute Loader (load address %06o)";
    char nameBuf[sizeof(nameFormat) + 6];
    snprintf(nameBuf, sizeof(nameBuf), nameFormat, loadAddr);

    LoadFileMode(uiPort, dataSource, nameBuf);
}

void LoadLDAFile(Port& uiPort, const char * fileName, const uint8_t * fileData, size_t fileLen)
{
    LDADataSource dataSource(fileData, fileLen);

    const char nameFormat[] = "%s (LDA format, %u bytes)";
    char nameBuf[sizeof(nameFormat) + MAX_FILE_NAME_LEN + 10];
    snprintf(nameBuf, sizeof(nameBuf), nameFormat, fileName, (unsigned)fileLen);

    LoadFileMode(uiPort, dataSource, nameBuf);
}

void LoadSimpleFile(Port& uiPort, const char * fileName, const uint8_t * fileData, size_t fileLen)
{
    static uint32_t loadAddr;
    static uint32_t sDefaultLoadAddr = 0;

    do {
        uiPort.Write(INPUT_PROMPT "INPUT LOAD ADDRESS (in octal): " );
        if (!GetInteger(uiPort, loadAddr, 8, sDefaultLoadAddr)) {
            return;
        }
    } while (loadAddr > UINT16_MAX);

    sDefaultLoadAddr = loadAddr;

    SimpleDataSource dataSource(fileData, fileLen, loadAddr);

    const char nameFormat[] = "%s (binary format, %zu bytes, load address %06" PRIo32 ")";
    char nameBuf[sizeof(nameFormat) + MAX_FILE_NAME_LEN + 10 + 6];
    snprintf(nameBuf, sizeof(nameBuf), nameFormat, fileName, fileLen, loadAddr);

    LoadFileMode(uiPort, dataSource, nameBuf);
}

void UploadAndLoadFile(Port& uiPort)
{
    if (UploadFileMode(uiPort)) {
        LoadPreviouslyUploadedFile(uiPort);
    }
}

void LoadPreviouslyUploadedFile(Port& uiPort)
{
    if (LDAReader::IsValidLDAFile(gUploadedFile, gUploadedFileLen)) {
        LoadLDAFile(uiPort, "UPLOADED FILE", gUploadedFile, gUploadedFileLen);
    }
    else {
        TrimXMODEMPadding();
        LoadSimpleFile(uiPort, "UPLOADED FILE", gUploadedFile, gUploadedFileLen);
    }
}

char SelectFile(Port& uiPort, const char * title, bool includeBootstrap, bool libraryOnly)
{
    const Menu * fileMenu = BuildFileMenu(title, includeBootstrap, libraryOnly);
    fileMenu->Show(uiPort);
    return fileMenu->GetSelection(uiPort);
}

const Menu * BuildFileMenu(const char * title, bool includeBootstrap, bool libraryOnly)
{
    static MenuItem sMenuItems[MAX_FILES + 10];
    static char sNames[MAX_FILES][MAX_FILE_NAME_LEN + 1];
    static char sTypes[MAX_FILES][24];
    static Menu sMenu = {
        .Items = sMenuItems,
        .NumCols = 1,
        .ColWidth = -1,
        .ColMargin = 2
    };

    sMenu.Title = title;

    MenuItem * item = sMenuItems;

    size_t numFiles = FileLib::NumFiles();
    if (numFiles > 0) {
        for (size_t i = 0; i < numFiles; i++) {
            const char * fileName;
            const uint8_t * fileData;
            size_t fileLen;
            FileLib::GetFile(i, fileName, fileData, fileLen);
            snprintf(sNames[i], sizeof(sNames[i]), "%.*s", MAX_FILE_NAME_LEN, fileName);
            *item++ = (MenuItem) {
                FileIndexToSelector(i), sNames[i],
                DescribeFile(fileData, fileLen, sTypes[i], sizeof(sTypes[i]))
            };
        }
    }
    else {
        *item++ = MenuItem::SEPARATOR("(no files)");
    }

    *item++ = MenuItem::SEPARATOR();

    if (!libraryOnly) {
        *item++ = (MenuItem){ 'A', "Absolute Loader" };

        if (includeBootstrap) {
            *item++ = (MenuItem){ 'B', "Bootstrap Loader" };
        }

        *item++ = (MenuItem){ 'X', "Upload file via XMODEM" };
        if (gUploadedFileLen != 0) {
            *item++ = (MenuItem){ 'P', "Previously uploaded file" };
        }
    }

    *item++ = (MenuItem){ '\e', "Return to terminal mode" };

    *item++ = MenuItem::HIDDEN(CTRL_C);

    *item++ = MenuItem::END();

    return &sMenu;
}

// Describe the format of a file: "LDA @start" for absolute loader (LDA) tapes,
// "BIN" for raw binary images.
const char * DescribeFile(const uint8_t * fileData, size_t fileLen, char * buf, size_t bufSize)
{
    if (LDAReader::IsValidLDAFile(fileData, fileLen)) {
        LDAReader reader(fileData, fileLen);
        while (reader.NextBlock()) { }
        if ((reader.mStartAddr & 1) == 0) {
            snprintf(buf, bufSize, "LDA @%06o", (unsigned)reader.mStartAddr);
        }
        else {
            snprintf(buf, bufSize, "LDA @------");
        }
    }
    else {
        snprintf(buf, bufSize, "BIN");
    }
    return buf;
}

void FileLibraryMenu(Port& uiPort)
{
    static const MenuItem sMenuItems[] = {
        { 'l', "List files"                        },
        { 'u', "Upload file to library via XMODEM" },
        { 's', "Save previously uploaded file"     },
        { 'e', "Export file via XMODEM"            },
        { 'd', "Delete file"                       },
        { 'c', "Compact library (reclaim deleted)" },
        MenuItem::SEPARATOR(),
        { '\e', "Return to terminal mode"          },
        MenuItem::HIDDEN(CTRL_C),
        MenuItem::END()
    };
    static const Menu sMenu = {
        .Title = "FILE LIBRARY:",
        .Items = sMenuItems,
        .NumCols = 1,
        .ColWidth = -1,
        .ColMargin = 2
    };

    uiPort.Printf("\r\n" TITLE_PREFIX "%u/%u files, up to %u bytes free\r\n",
        (unsigned)FileLib::NumFiles(), (unsigned)MAX_FILES, (unsigned)FileLib::FreeSpace());

    sMenu.Show(uiPort);

    switch (sMenu.GetSelection(uiPort)) {
    case 'l':
        BuildFileMenu("FILE LIBRARY CONTENTS:", false, true)->Show(uiPort);
        break;
    case 'u':
        if (UploadFileMode(uiPort)) {
            SaveUploadedFile(uiPort);
        }
        break;
    case 's':
        if (gUploadedFileLen == 0) {
            uiPort.Write(TITLE_PREFIX "NO UPLOADED FILE\r\n");
        }
        else {
            SaveUploadedFile(uiPort);
        }
        break;
    case 'e':
        ExportFile(uiPort);
        break;
    case 'd':
        DeleteFile(uiPort);
        break;
    case 'c':
        CompactLibrary(uiPort);
        break;
    default:
        break;
    }
}

int SelectLibraryFile(Port& uiPort, const char * title)
{
    char sel = SelectFile(uiPort, title, false, true);
    if (sel == CTRL_C || sel == '\e' || sel == 0 || sel == '-') {
        return -1;
    }
    size_t index = SelectorToFileIndex(sel);
    return (index < FileLib::NumFiles()) ? (int)index : -1;
}

void SaveUploadedFile(Port& uiPort)
{
    // Drop XMODEM padding.  For files that are valid LDA files, keep the
    // padding if removing it would break the file.
    size_t storeLen = gUploadedFileLen;
    while (storeLen > 0 && gUploadedFile[storeLen - 1] == '\x1A') {
        storeLen--;
    }
    if (LDAReader::IsValidLDAFile(gUploadedFile, gUploadedFileLen) &&
        !LDAReader::IsValidLDAFile(gUploadedFile, storeLen)) {
        storeLen = gUploadedFileLen;
    }

    char desc[24];
    DescribeFile(gUploadedFile, storeLen, desc, sizeof(desc));
    uiPort.Printf(TITLE_PREFIX "SAVE TO LIBRARY: %u bytes, %s\r\n", (unsigned)storeLen, desc);

    char name[MAX_FILE_NAME_LEN];
    uiPort.Write(INPUT_PROMPT "INPUT FILE NAME (empty to cancel): ");
    if (!GetString(uiPort, name, sizeof(name)) || name[0] == 0) {
        uiPort.Write(TITLE_PREFIX "NOT SAVED\r\n");
        return;
    }

    int oldIndex = FileLib::Find(name);
    if (oldIndex >= 0) {
        bool overwrite = false;
        uiPort.Write(INPUT_PROMPT "FILE EXISTS. REPLACE IT? (y/n): ");
        if (!GetYesNo(uiPort, overwrite, false) || !overwrite) {
            uiPort.Write(TITLE_PREFIX "NOT SAVED\r\n");
            return;
        }
    }

    uiPort.Write(TITLE_PREFIX "WRITING FLASH...\r\n");

    // The new file is added before the old one is removed, so a failure
    // never loses the existing file.
    switch (FileLib::Add(name, gUploadedFile, storeLen)) {
    case FileLib::kOk:
        if (oldIndex >= 0) {
            FileLib::Remove((size_t)oldIndex);
        }
        uiPort.Printf(TITLE_PREFIX "SAVED '%s' (%u bytes free)\r\n", name, (unsigned)FileLib::FreeSpace());
        break;
    case FileLib::kTooManyFiles:
        uiPort.Printf(TITLE_PREFIX "NOT SAVED: Library holds the maximum of %u files\r\n", (unsigned)MAX_FILES);
        break;
    case FileLib::kNoSpace:
        uiPort.Printf(TITLE_PREFIX "NOT SAVED: Not enough space (%u bytes free; space of deleted files is not reused)\r\n",
            (unsigned)FileLib::FreeSpace());
        break;
    case FileLib::kEmptyFile:
        uiPort.Write(TITLE_PREFIX "NOT SAVED: File is empty\r\n");
        break;
    default:
        uiPort.Write(TITLE_PREFIX "NOT SAVED: Invalid file name\r\n");
        break;
    }
}

void ExportFile(Port& uiPort)
{
    const char * fileName;
    const uint8_t * fileData;
    size_t fileLen;

    int index = SelectLibraryFile(uiPort, "EXPORT FILE:");
    if (index >= 0 && FileLib::GetFile((size_t)index, fileName, fileData, fileLen)) {
        XmodemSend(uiPort, fileData, fileLen);
    }
}

void DeleteFile(Port& uiPort)
{
    int index = SelectLibraryFile(uiPort, "DELETE FILE:");
    if (index < 0) {
        return;
    }

    bool confirmed = false;
    uiPort.Printf(INPUT_PROMPT "DELETE '%.*s'? (y/n): ", MAX_FILE_NAME_LEN, FileLib::GetFileName((size_t)index));
    if (GetYesNo(uiPort, confirmed, false) && confirmed) {
        FileLib::Remove((size_t)index);
        uiPort.Write(TITLE_PREFIX "DELETED\r\n");
    }
}

void CompactLibrary(Port& uiPort)
{
    bool confirmed = false;
    uiPort.Write(TITLE_PREFIX "COMPACTING REWRITES THE LIBRARY IN FLASH. DO NOT POWER OFF UNTIL DONE.\r\n"
                 INPUT_PROMPT "CONTINUE? (y/n): ");
    if (!GetYesNo(uiPort, confirmed, false) || !confirmed) {
        return;
    }

    // Files move during compaction, so a mounted library tape must be unmounted.
    if (PaperTapeReader::IsMounted() && FileLib::IsLibraryData(PaperTapeReader::TapeDataBuf())) {
        PaperTapeReader::Unmount();
        uiPort.Write(TITLE_PREFIX "PAPER TAPE UNMOUNTED\r\n");
    }

    size_t reclaimed = FileLib::Compact([](void * ctx) { ((Port *)ctx)->Write('.'); }, &uiPort);
    uiPort.Printf("\r\n" TITLE_PREFIX "COMPACTED: %u bytes reclaimed, up to %u bytes free\r\n",
        (unsigned)reclaimed, (unsigned)FileLib::FreeSpace());
}

bool GetString(Port& uiPort, char * buf, size_t bufSize)
{
    size_t len = 0;
    char ch;

    buf[0] = 0;

    while (true) {
        // Update the state of the activity LEDs
        ActivityLED::UpdateState();

        // Update the status of the SCL port
        gSCLPort.UpdateState();

        // If talking to the HostPort, and there is no USB host connected, abort input.
        if (&uiPort == &gHostPort && !gHostPort.IsConnected()) {
            return false;
        }

        if (!uiPort.TryRead(ch)) {
            continue;
        }

        if (ch == CTRL_C || ch == '\e') {
            uiPort.Write("^C\r\n");
            buf[0] = 0;
            return false;
        }
        if (ch == '\r') {
            uiPort.Write("\r\n");
            return true;
        }
        if ((ch == BS || ch == DEL) && len > 0) {
            uiPort.Write(RUBOUT);
            buf[--len] = 0;
        }
        else if (isprint((unsigned char)ch) && len + 1 < bufSize) {
            uiPort.Write(ch);
            buf[len++] = ch;
            buf[len] = 0;
        }
    }
}

void SettingsMenu(Port& uiPort)
{
    static char sSCLConfigValue[30];
    static char sAuxConfigValue[30];
    static char sSCLConfigFollowsUSBValue[30];
    static char sAuxConfigFollowsHostValue[30];
    static char sShowPTRProgressValue[30];
    static char sUppercaseModeValue[30];

    static const MenuItem sMenuItems[] = {
        { 's', "Default SCL config", sSCLConfigValue            },
        { 'S', "SCL follows USB",    sSCLConfigFollowsUSBValue  },
        { 'p', "Show PTR progress",  sShowPTRProgressValue      },
        { 'a', "Default AUX config", sAuxConfigValue            },
        { 'A', "AUX follows USB",    sAuxConfigFollowsHostValue },
        { 'u', "Uppercase mode",     sUppercaseModeValue        },
        MenuItem::SEPARATOR(),
        { '\e', "Return to terminal mode"                       },
        MenuItem::HIDDEN(CTRL_C),
        MenuItem::END()
    };
    static const Menu sMenu = {
        .Title = "SETTINGS MENU:",
        .Items = sMenuItems,
        .NumCols = 2,
        .ColWidth = 35,
        .ColMargin = 2
    };

    while (true) {
        bool reconfigPorts = false;
    
        ToString(Settings::SCLConfig, sSCLConfigValue, sizeof(sSCLConfigValue));
        ToString(Settings::AuxConfig, sAuxConfigValue, sizeof(sAuxConfigValue));
        ToString(Settings::SCLConfigFollowsUSB, sSCLConfigFollowsUSBValue, sizeof(sSCLConfigFollowsUSBValue));
        ToString(Settings::AuxConfigFollowsUSB, sAuxConfigFollowsHostValue, sizeof(sAuxConfigFollowsHostValue));
        ToString(Settings::ShowPTRProgress, sShowPTRProgressValue, sizeof(sShowPTRProgressValue));
        ToString(Settings::UppercaseMode, sUppercaseModeValue, sizeof(sUppercaseModeValue));

        sMenu.Show(uiPort);

        switch (sMenu.GetSelection(uiPort)) {
        case 's':
            if (!GetSerialConfig(uiPort, "CHANGE SCL PORT CONFIG:", Settings::SCLConfig, true)) {
                continue;
            }
            reconfigPorts = true;
            break;
        case 'S':
            Settings::SCLConfigFollowsUSB = !Settings::SCLConfigFollowsUSB;
            reconfigPorts = true;
            break;
        case 'a':
            if (!GetSerialConfig(uiPort, "CHANGE AUX PORT CONFIG:", Settings::AuxConfig, false)) {
                continue;
            }
            reconfigPorts = true;
            break;
        case 'A':
            Settings::AuxConfigFollowsUSB = !Settings::AuxConfigFollowsUSB;
            reconfigPorts = true;
            break;
        case 'p':
            if (!GetShowPTRProgress(uiPort, Settings::ShowPTRProgress)) {
                continue;
            }
            break;
        case 'u':
            Settings::UppercaseMode = !Settings::UppercaseMode;
            break;
        default:
            return;
        }

        Settings::Save();
        uiPort.Write("Settings saved\r\n");

        if (reconfigPorts) {
            gSCLPort.SetConfig(Settings::SCLConfigFollowsUSB ? gHostPort.GetConfig() : Settings::SCLConfig);
            gAuxPort.SetConfig(Settings::AuxConfigFollowsUSB ? gHostPort.GetConfig() : Settings::AuxConfig);
        }
    }
}

void DiagMenu(Port& uiPort)
{
    static const MenuItem sMenuItems[] = {
        { 'b', "BASIC I/O TEST"                 },
        { 'r', "READER RUN INTERFACE TEST"      },
        { 's', "SETTINGS TEST"                  },
        MenuItem::SEPARATOR(),
        { '\e', "Return to terminal mode"       },
        MenuItem::HIDDEN(CTRL_C),
        MenuItem::END()
    };

    static const Menu sMenu = {
        .Title = "DIAG MENU:",
        .Items = sMenuItems,
        .NumCols = 2,
        .ColWidth = -1,
        .ColMargin = 2
    };

    sMenu.Show(uiPort);

    switch (sMenu.GetSelection(uiPort)) {
    case 'b':
        DiagMode_BasicIOTest(uiPort);
        break;
    case 'r':
        DiagMode_ReaderRunTest(uiPort);
        break;
    case 's':
        DiagMode_SettingsTest(uiPort);
        break;
    default:
        break;
    }
}

void EnableTransparentMode(Port& uiPort)
{
    uiPort.Printf(
        "\r\n"
        TITLE_PREFIX "TRANSPARENT MODE:\r\n"
        "\r\n"
        "Transparent mode passes all characters, including the menu key (CTRL+%c),\r\n"
        "through to the PDP-11 unmodified.\r\n"
        "\r\n"
        "To exit transparent mode, power-cycle the PDP-11.\r\n"
        "\r\n"
        INPUT_PROMPT "Enable transparent mode? (y/n): ",
        MENU_KEY + 0x40);

     GetYesNo(uiPort, gTransparentMode, false);
}

bool GetSystemMemorySize(Port& uiPort, uint32_t& memSizeKW)
{
    static uint32_t sDefaultMemSizeKW = 28;

    do {
        uiPort.Write(INPUT_PROMPT "INPUT SYSTEM MEMORY SIZE (in KW): ");
        if (!GetInteger(uiPort, memSizeKW, 10, sDefaultMemSizeKW)) {
            return false;
        }
    } while (memSizeKW < 4 || memSizeKW > 28);

    sDefaultMemSizeKW = memSizeKW;

    return true;
}

bool GetYesNo(Port& uiPort, bool& val, bool defaultVal)
{
    char ch;
    bool defaultCleared = false;

    // Display the default value
    uiPort.Write(defaultVal ? "y" : "n");
    uiPort.Write(BS);

    while (true) {
        // Update the state of the activity LEDs
        ActivityLED::UpdateState();

        // Update the status of the SCL port
        gSCLPort.UpdateState();

        // If talking to the HostPort, and there is no USB host connected, abort input.
        if (&uiPort == &gHostPort && !gHostPort.IsConnected()) {
            return false;
        }

        // Read and process a character if available...
        if (uiPort.TryRead(ch)) {
            switch (ch) {
            case 'Y':
            case 'y':
                uiPort.Write(ch);
                uiPort.Write("\r\n");
                val = true;
                return true;
            case 'N':
            case 'n':
                uiPort.Write(ch);
                uiPort.Write("\r\n");
                val = false;
                return true;
            case '\r':
                if (!defaultCleared) {
                    uiPort.Write("\r\n");
                    val = defaultVal;
                    return true;
                }
                break;
            case CTRL_C:
                uiPort.Write("^C\r\n");
                return false;
            case '\e':
                uiPort.Write("ESC\r\n");
                return false;
            default:
                uiPort.Write("?");
                uiPort.Write(BS);
                defaultCleared = true;
                break;
            }
        }
    }
}

bool GetInteger(Port& uiPort, uint32_t& val, unsigned base, uint32_t defaultVal)
{
    int valLen = 0;
    int defaultLen = 0;
    char ch;

    val = 0;

    // If a default value was supplied, display it and reposition the cursor
    // over the first digit
    if (defaultVal != UINT32_MAX) {
        defaultLen = uiPort.Printf((base == 10) ? "%" PRIu32 : "%" PRIo32, defaultVal);
        for (auto i = 0; i < defaultLen; i++) { uiPort.Write(BS); }
    }

    while (true) {
        // Update the state of the activity LEDs
        ActivityLED::UpdateState();

        // Update the status of the SCL port
        gSCLPort.UpdateState();

        // If talking to the HostPort, and there is no USB host connected, abort input.
        if (&uiPort == &gHostPort && !gHostPort.IsConnected()) {
            return false;
        }

        // Read and process a character if available...
        if (uiPort.TryRead(ch)) {

            if (ch == CTRL_C) {
                uiPort.Write("^C\r\n");
                return false;
            }

            if (ch == '\r') {
                if (valLen == 0) {
                    val = defaultVal;
                }
                uiPort.Write("\r\n");
                return true;
            }

            if ((base == 10 && isdigit(ch)) ||
                (base == 8 && ch >= '0' && ch <= '7')) {
                uiPort.Write(ch);
                val = (val * base) + (ch - '0');
                valLen++;

                // If this is the first digit to be entered, erase the remaining characters
                // of the default value, if any, and reposition the cursor back to where
                // the next digit will be entered.
                if (valLen == 1) {
                    for (auto i = 1; i < defaultLen; i++) { uiPort.Write(' '); }
                    for (auto i = 1; i < defaultLen; i++) { uiPort.Write(BS); }
                }
            }

            else if ((ch == BS || ch == DEL) && valLen > 0) {
                uiPort.Write(RUBOUT);
                val = val / base;
                valLen--;

                // If all the input digits have been erased, redisplay the default value
                // if one was supplied.
                if (valLen == 0 && defaultVal != UINT32_MAX) {
                    defaultLen = uiPort.Printf((base == 10) ? "%" PRIu32 : "%" PRIo32, defaultVal);
                    for (auto i = 0; i < defaultLen; i++) { uiPort.Write(BS); }
                }
            }
        }
    }
}

bool GetSerialConfig(Port& uiPort, const char * title, SerialConfig& serialConfig, bool sclPort)
{
    static const MenuItem sFullMenuItems[] = {
        { '0', "110"   },
        { '1', "300"   },
        { '2', "600"   },
        { '3', "1200"  },
        { '4', "2400"  },
        { '5', "4800"  },
        { '6', "9600"  },
        { '7', "19200" },
        { '8', "38400" },
        MenuItem::SEPARATOR(),
        { 'a', "8-N-1" },
        { 'b', "8-N-2" },
        { 'c', "7-E-1" },
        { 'd', "7-E-2" },
        { 'e', "7-O-1" },
        { 'f', "7-O-2" },
        MenuItem::SEPARATOR(),
        { '\r', "Accept"        },
        { '\e', "Abort"        },
        MenuItem::HIDDEN(CTRL_C),
        MenuItem::END()
    };
    static const MenuItem sSCLMenuItems[] = {
        { '0', "110"   },
        { '1', "300"   },
        { '2', "600"   },
        { '3', "1200"  },
        { '4', "2400"  },
        { '5', "4800"  },
        { '6', "9600"  },
        { '7', "19200" },
        { '8', "38400" },
        MenuItem::SEPARATOR(),
        { 'a', "8-N-2" },
        { 'b', "7-E-2" },
        { 'c', "7-O-2" },
        MenuItem::SEPARATOR(),
        { '\r', "Accept"        },
        { '\e', "Abort"        },
        MenuItem::HIDDEN(CTRL_C),
        MenuItem::END()
    };

    SerialConfig newSerialConfig = serialConfig;
    char promptBuf[100];
    char serialConfigBuf[12];
    Menu menu = {
        .Title = title,
        .Items = (sclPort) ? sSCLMenuItems : sFullMenuItems,
        .NumCols = 3,
        .ColWidth = -1,
        .ColMargin = 2
    };

    constexpr auto PARITY_NONE = SerialConfig::PARITY_NONE;
    constexpr auto PARITY_ODD  = SerialConfig::PARITY_ODD;
    constexpr auto PARITY_EVEN = SerialConfig::PARITY_EVEN;

    menu.Show(uiPort);

    while (true) {
        snprintf(promptBuf, sizeof(promptBuf), "\r" INPUT_PROMPT "%s  \r" INPUT_PROMPT,
            ToString(newSerialConfig, serialConfigBuf, sizeof(serialConfigBuf)));

        char selection = menu.GetSelection(uiPort, promptBuf, false, false);
        
        switch (selection) {
        case '0': newSerialConfig.BitRate = 110;   continue;
        case '1': newSerialConfig.BitRate = 300;   continue;
        case '2': newSerialConfig.BitRate = 600;   continue;
        case '3': newSerialConfig.BitRate = 1200;  continue;
        case '4': newSerialConfig.BitRate = 2400;  continue;
        case '5': newSerialConfig.BitRate = 4800;  continue;
        case '6': newSerialConfig.BitRate = 9600;  continue;
        case '7': newSerialConfig.BitRate = 19200; continue;
        case '8': newSerialConfig.BitRate = 38400; continue;
        default: break;
        }

        if (sclPort) {
            switch (selection) {
            case 'a': newSerialConfig.DataBits = 8; newSerialConfig.Parity = PARITY_NONE; newSerialConfig.StopBits = 2; continue;
            case 'b': newSerialConfig.DataBits = 7; newSerialConfig.Parity = PARITY_EVEN; newSerialConfig.StopBits = 2; continue;
            case 'c': newSerialConfig.DataBits = 7; newSerialConfig.Parity = PARITY_ODD;  newSerialConfig.StopBits = 2; continue;
            default: break;
            }
        }
        else {
            switch (selection) {
            case 'a': newSerialConfig.DataBits = 8; newSerialConfig.Parity = PARITY_NONE; newSerialConfig.StopBits = 1; continue;
            case 'b': newSerialConfig.DataBits = 8; newSerialConfig.Parity = PARITY_NONE; newSerialConfig.StopBits = 2; continue;
            case 'c': newSerialConfig.DataBits = 7; newSerialConfig.Parity = PARITY_EVEN; newSerialConfig.StopBits = 1; continue;
            case 'd': newSerialConfig.DataBits = 7; newSerialConfig.Parity = PARITY_EVEN; newSerialConfig.StopBits = 2; continue;
            case 'e': newSerialConfig.DataBits = 7; newSerialConfig.Parity = PARITY_ODD;  newSerialConfig.StopBits = 1; continue;
            case 'f': newSerialConfig.DataBits = 7; newSerialConfig.Parity = PARITY_ODD;  newSerialConfig.StopBits = 2; continue;
            default: break;
            }
        }

        if (selection == '\r'){
            serialConfig = newSerialConfig;
            uiPort.Write("\r\n");
            return true;
        }
        else {
            uiPort.Write("\r\n");
            return false;
        }
    }
}

bool GetShowPTRProgress(Port& uiPort, Settings::ShowPTRProgress_t& showProgressBar)
{
    static const MenuItem sMenuItems[] = {
        { '0', "On"                 },
        { '1', "USB only" },
        { '2', "Off"                },
        MenuItem::HIDDEN(CTRL_C),
        MenuItem::HIDDEN('\e'),
        MenuItem::END()
    };
    static const Menu sMenu = {
        .Title = "SHOW PAPER TAPE READER PROGRESS BAR:",
        .Items = sMenuItems,
        .NumCols = 1,
        .ColWidth = -1,
        .ColMargin = 2
    };

    sMenu.Show(uiPort);

    switch (sMenu.GetSelection(uiPort)) {
    case '0':
        showProgressBar = Settings::ShowPTRProgress_Enabled;
        return true;
    case '1':
        showProgressBar = Settings::ShowPTRProgress_USBOnly;
        return true;
    case '2':
        showProgressBar = Settings::ShowPTRProgress_Disabled;
        return true;
    default:
        return false;
    }
}

const char * ToString(const SerialConfig& serialConfig, char * buf, size_t bufSize)
{
    snprintf(buf, bufSize, "%" PRIu32 "-%" PRIu8 "-%c-%" PRIu8,
        serialConfig.BitRate,
        serialConfig.DataBits,
        serialConfig.Parity == SerialConfig::PARITY_NONE ? 'N' : (serialConfig.Parity == SerialConfig::PARITY_EVEN ? 'E' : 'O'),
        serialConfig.StopBits);
    return buf;
}

const char * ToString(bool val, char * buf, size_t bufSize)
{
    if (bufSize > 0) {
        strncpy(buf, (val) ? "on" : "off", bufSize);
        buf[bufSize-1] = 0;
    }
    return buf;
}

const char * ToString(Settings::ShowPTRProgress_t val, char * buf, size_t bufSize)
{
    const char * valStr;

    switch (val) {
    case Settings::ShowPTRProgress_Enabled:  valStr = "on";       break;
    case Settings::ShowPTRProgress_USBOnly:  valStr = "USB only"; break;
    default:
    case Settings::ShowPTRProgress_Disabled: valStr = "off";      break;
    }
    strncpy(buf, valStr, bufSize);
    return buf;
}
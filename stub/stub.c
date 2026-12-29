#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "miniz.h"
#include "spack_format.h"

static void die(const char *msg)
{
    fprintf(stderr, "error: %s\n", msg);
    ExitProcess(1);
}

#ifdef SPACK_DEBUG
static void dbg(const char *stage)
{
    fprintf(stderr, "[dbg] %s\n", stage);
    fflush(stderr);
}
#else
static void dbg(const char *stage) { (void)stage; }
#endif

static inline uint8_t *getPeb(void)
{
    uint8_t *peb;
    __asm__ __volatile__("movq %%gs:0x60, %0" : "=r"(peb));
    return peb;
}

static void patchMainModule(uint8_t *image)
{
    uint8_t *peb = getPeb();
    *(uint64_t *)(peb + 0x10) = (uint64_t)(uintptr_t)image;
    uint8_t *ldrData = *(uint8_t **)(peb + 0x18);
    uint8_t *firstModule = *(uint8_t **)(ldrData + 0x10);
    *(uint64_t *)(firstModule + 0x30) = (uint64_t)(uintptr_t)image;
}

static const SpackCfg *findPayload(void)
{
    uint8_t *base = (uint8_t *)GetModuleHandleA(NULL);
    IMAGE_DOS_HEADER *dosHeader = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS64 *ntHeaders = (IMAGE_NT_HEADERS64 *)(base + dosHeader->e_lfanew);
    IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(ntHeaders);
    for (unsigned i = 0; i < ntHeaders->FileHeader.NumberOfSections; i++, section++) {
        if (memcmp(section->Name, SPACK_SECTION_NAME, sizeof(SPACK_SECTION_NAME)) == 0)
            return (const SpackCfg *)(base + section->VirtualAddress);
    }
    return NULL;
}

static uint8_t *gMappedBase;

static void *mapImage(const uint8_t *rawImage)
{
    IMAGE_DOS_HEADER *dosHeader = (IMAGE_DOS_HEADER *)rawImage;
    IMAGE_NT_HEADERS64 *ntHeaders = (IMAGE_NT_HEADERS64 *)(rawImage + dosHeader->e_lfanew);

    SIZE_T imageSize = ntHeaders->OptionalHeader.SizeOfImage;
    uint64_t preferredBase = ntHeaders->OptionalHeader.ImageBase;

    uint8_t *image = (uint8_t *)VirtualAlloc((LPVOID)(uintptr_t)preferredBase, imageSize,
                                           MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    int rebaseNeeded = 0;
    if (!image) {
        image = (uint8_t *)VirtualAlloc(NULL, imageSize, MEM_RESERVE | MEM_COMMIT,
                                      PAGE_EXECUTE_READWRITE);
        if (!image)
            return NULL;
        rebaseNeeded = 1;
    }
    dbg(rebaseNeeded ? "image allocated at fallback base" : "image allocated at preferred base");

    memcpy(image, rawImage, ntHeaders->OptionalHeader.SizeOfHeaders);
    IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(ntHeaders);
    for (unsigned i = 0; i < ntHeaders->FileHeader.NumberOfSections; i++, section++) {
        if (section->SizeOfRawData == 0)
            continue;
        memcpy(image + section->VirtualAddress, rawImage + section->PointerToRawData, section->SizeOfRawData);
    }

    IMAGE_NT_HEADERS64 *mappedNt = (IMAGE_NT_HEADERS64 *)(image + dosHeader->e_lfanew);
    IMAGE_DATA_DIRECTORY *dataDir = mappedNt->OptionalHeader.DataDirectory;
    dbg("sections copied");

    ptrdiff_t delta = image - (uint8_t *)(uintptr_t)preferredBase;
    if (rebaseNeeded) {
        IMAGE_DATA_DIRECTORY *relocDir = &dataDir[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        if (relocDir->VirtualAddress == 0 || relocDir->Size == 0)
            return NULL;
        uint8_t *p = image + relocDir->VirtualAddress;
        uint8_t *end = p + relocDir->Size;
        while (p + sizeof(IMAGE_BASE_RELOCATION) <= end) {
            IMAGE_BASE_RELOCATION *relocBlock = (IMAGE_BASE_RELOCATION *)p;
            if (relocBlock->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION))
                break;
            DWORD entryCount = (relocBlock->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
            WORD *entries = (WORD *)(relocBlock + 1);
            for (DWORD j = 0; j < entryCount; j++) {
                int entryType = entries[j] >> 12;
                int entryOffset = entries[j] & 0xFFF;
                if (entryType == IMAGE_REL_BASED_DIR64)
                    *(ULONGLONG *)(image + relocBlock->VirtualAddress + entryOffset) += (ULONGLONG)delta;
                else if (entryType == IMAGE_REL_BASED_HIGHLOW)
                    *(DWORD *)(image + relocBlock->VirtualAddress + entryOffset) += (DWORD)delta;
            }
            p += relocBlock->SizeOfBlock;
        }
    }

    IMAGE_DATA_DIRECTORY *importDir = &dataDir[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (importDir->VirtualAddress != 0) {
        IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(image + importDir->VirtualAddress);
        for (; imp->Name; imp++) {
            HMODULE module = LoadLibraryA((LPCSTR)(image + imp->Name));
            if (!module)
                die("LoadLibraryA failed while resolving imports");
            IMAGE_THUNK_DATA64 *origFirstThunk = (IMAGE_THUNK_DATA64 *)(image +
                    (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
            IMAGE_THUNK_DATA64 *firstThunk = (IMAGE_THUNK_DATA64 *)(image + imp->FirstThunk);
            for (; origFirstThunk->u1.AddressOfData; origFirstThunk++, firstThunk++) {
                FARPROC fn;
                if (IMAGE_SNAP_BY_ORDINAL64(origFirstThunk->u1.Ordinal)) {
                    fn = GetProcAddress(module, (LPCSTR)(uintptr_t)IMAGE_ORDINAL64(origFirstThunk->u1.Ordinal));
                } else {
                    IMAGE_IMPORT_BY_NAME *importByName = (IMAGE_IMPORT_BY_NAME *)(image + origFirstThunk->u1.AddressOfData);
                    fn = GetProcAddress(module, (LPCSTR)importByName->Name);
                }
                if (!fn)
                    die("GetProcAddress failed while resolving imports");
                firstThunk->u1.Function = (ULONGLONG)(uintptr_t)fn;
            }
        }
    }

    IMAGE_DATA_DIRECTORY *exceptionDir = &dataDir[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (exceptionDir->VirtualAddress != 0 && exceptionDir->Size != 0) {
        typedef BOOL (WINAPI *fn_RtlAddFunctionTable)(PRUNTIME_FUNCTION, DWORD, DWORD64);
        fn_RtlAddFunctionTable addTable = (fn_RtlAddFunctionTable)
            GetProcAddress(GetModuleHandleA("kernel32.dll"), "RtlAddFunctionTable");
        if (addTable)
            addTable((PRUNTIME_FUNCTION)(image + exceptionDir->VirtualAddress),
                      exceptionDir->Size / sizeof(RUNTIME_FUNCTION), (DWORD64)(uintptr_t)image);
    }

    FlushInstructionCache(GetCurrentProcess(), image, imageSize);
    dbg("relocations and imports done");
    gMappedBase = image;
    return image + mappedNt->OptionalHeader.AddressOfEntryPoint;
}

int main(void)
{
    const SpackCfg *cfg = findPayload();
    if (!cfg || cfg->magic != SPACK_MAGIC)
        die("payload not found in this image");
    dbg("payload located");

    uint8_t *decompressed = (uint8_t *)VirtualAlloc(NULL, (SIZE_T)cfg->uncompressedSize,
                                           MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!decompressed)
        die("VirtualAlloc for decompression failed");

    mz_ulong gotBytes = tinfl_decompress_mem_to_mem(decompressed, (size_t)cfg->uncompressedSize,
                                               cfg + 1, (size_t)cfg->compressedSize,
                                               TINFL_FLAG_PARSE_ZLIB_HEADER);
    if ((uint64_t)gotBytes != cfg->uncompressedSize)
        die("decompression failed");
    dbg("decompression ok");

    dbg("decompressed, mapping target image");
    void (*entry)(void) = (void (*)(void))mapImage(decompressed);
    if (!entry)
        die("manual mapping failed (relocation or allocation)");
    patchMainModule(gMappedBase);
    dbg("entering target entry point");
#ifdef SPACK_NOJUMP
    dbg("NOJUMP: stopping before OEP");
    ExitProcess(0);
#endif
    entry();
    ExitProcess(0);
    return 0;
}

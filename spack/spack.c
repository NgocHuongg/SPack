#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <windows.h>

#include "miniz.h"
#include "spack_format.h"

extern const unsigned char _binary_stub_exe_start[];
extern const unsigned char _binary_stub_exe_end[];

static void banner(void)
{
    fprintf(stderr,
        "\n"
        "███████╗██████╗  █████╗  ██████╗██╗  ██╗███████╗██████╗ \n"
        "██╔════╝██╔══██╗██╔══██╗██╔════╝██║ ██╔╝██╔════╝██╔══██╗\n"
        "███████╗██████╔╝███████║██║     █████╔╝ █████╗  ██████╔╝\n"
        "╚════██║██╔═══╝ ██╔══██║██║     ██╔═██╗ ██╔══╝  ██╔══██╗\n"
        "███████║██║     ██║  ██║╚██████╗██║  ██╗███████╗██║  ██║\n"
        "╚══════╝╚═╝     ╚═╝  ╚═╝ ╚═════╝╚═╝  ╚═╝╚══════╝╚═╝  ╚═╝\n"
        "\n\n");
}

static uint8_t *readFile(const char *path, size_t *outSize)
{
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "spack: cannot open %s\n", path); return NULL; }
    fseek(file, 0, SEEK_END);
    long fileSize = ftell(file);
    fseek(file, 0, SEEK_SET);
    uint8_t *buffer = malloc(fileSize);
    if (!buffer || fread(buffer, 1, fileSize, file) != (size_t)fileSize) {
        fprintf(stderr, "spack: cannot read %s\n", path);
        free(buffer); fclose(file); return NULL;
    }
    fclose(file);
    *outSize = (size_t)fileSize;
    return buffer;
}

static int writeFile(const char *path, const uint8_t *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    if (!file) { fprintf(stderr, "spack: cannot create %s\n", path); return -1; }
    if (fwrite(data, 1, size, file) != size) {
        fprintf(stderr, "spack: short write on %s\n", path);
        fclose(file); return -1;
    }
    fclose(file);
    return 0;
}

static int replaceFile(const char *path, const uint8_t *data, size_t size)
{
    char tmpPath[MAX_PATH + 32];
    snprintf(tmpPath, sizeof(tmpPath), "%s.spack-tmp", path);
    if (writeFile(tmpPath, data, size) != 0) return -1;
    if (!MoveFileExA(tmpPath, path, MOVEFILE_REPLACE_EXISTING)) {
        fprintf(stderr, "spack: cannot replace %s (in use? err=%lu)\n",
                path, GetLastError());
        DeleteFileA(tmpPath);
        return -1;
    }
    return 0;
}

static uint32_t alignUp(uint32_t value, uint32_t alignment) { return (value + alignment - 1) & ~(alignment - 1); }

static IMAGE_NT_HEADERS64 *checkTarget(const uint8_t *buffer, size_t size, const char *path)
{
    if (size < sizeof(IMAGE_DOS_HEADER) || ((IMAGE_DOS_HEADER *)buffer)->e_magic != IMAGE_DOS_SIGNATURE) {
        fprintf(stderr, "spack: %s is not a PE file (no MZ)\n", path);
        return NULL;
    }
    IMAGE_NT_HEADERS64 *ntHeaders = (IMAGE_NT_HEADERS64 *)(buffer + ((IMAGE_DOS_HEADER *)buffer)->e_lfanew);
    if ((uint8_t *)ntHeaders + sizeof(*ntHeaders) > buffer + size || ntHeaders->Signature != IMAGE_NT_SIGNATURE) {
        fprintf(stderr, "spack: %s has a bad PE signature\n", path);
        return NULL;
    }
    if (ntHeaders->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) {
        fprintf(stderr, "spack: %s is not x64 (machine=0x%04x); v1 supports x64 only\n",
                path, ntHeaders->FileHeader.Machine);
        return NULL;
    }
    if (ntHeaders->FileHeader.Characteristics & IMAGE_FILE_DLL) {
        fprintf(stderr, "spack: %s is a DLL; only EXEs are supported\n", path);
        return NULL;
    }
    if (ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR].VirtualAddress) {
        fprintf(stderr, "spack: %s is a .NET assembly; native packing only\n", path);
        return NULL;
    }
    return ntHeaders;
}

static IMAGE_SECTION_HEADER *findSection(IMAGE_NT_HEADERS64 *ntHeaders, const char *name)
{
    IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(ntHeaders);
    for (unsigned i = 0; i < ntHeaders->FileHeader.NumberOfSections; i++, section++) {
        if (memcmp(section->Name, name, strlen(name)) == 0)
            return section;
    }
    return NULL;
}

static const SpackCfg *findPayload(const uint8_t *buffer, size_t size)
{
    if (size < sizeof(IMAGE_DOS_HEADER) || ((IMAGE_DOS_HEADER *)buffer)->e_magic != IMAGE_DOS_SIGNATURE)
        return NULL;
    uint32_t e_lfanew = ((IMAGE_DOS_HEADER *)buffer)->e_lfanew;
    if (e_lfanew + sizeof(IMAGE_NT_HEADERS64) > size)
        return NULL;
    IMAGE_NT_HEADERS64 *ntHeaders = (IMAGE_NT_HEADERS64 *)(buffer + e_lfanew);
    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE)
        return NULL;
    IMAGE_SECTION_HEADER *section = findSection(ntHeaders, SPACK_SECTION_NAME);
    if (!section || section->PointerToRawData == 0)
        return NULL;
    if ((size_t)section->PointerToRawData + sizeof(SpackCfg) > size)
        return NULL;
    const SpackCfg *cfg = (const SpackCfg *)(buffer + section->PointerToRawData);
    if (cfg->magic != SPACK_MAGIC)
        return NULL;
    if ((size_t)section->PointerToRawData + sizeof(SpackCfg) + cfg->compressedSize > size)
        return NULL;
    return cfg;
}

static uint8_t *inflatePayload(const SpackCfg *cfg, size_t *outSize)
{
    uint8_t *decompressed = malloc((size_t)cfg->uncompressedSize);
    if (!decompressed) { fprintf(stderr, "spack: out of memory\n"); return NULL; }
    mz_ulong gotBytes = tinfl_decompress_mem_to_mem(decompressed, (size_t)cfg->uncompressedSize,
                                               cfg + 1, (size_t)cfg->compressedSize,
                                               TINFL_FLAG_PARSE_ZLIB_HEADER);
    if ((uint64_t)gotBytes != cfg->uncompressedSize) {
        fprintf(stderr, "spack: decompression failed (payload corrupt?)\n");
        free(decompressed);
        return NULL;
    }
    *outSize = (size_t)cfg->uncompressedSize;
    return decompressed;
}

static void usage(void)
{
    fprintf(stderr,
        "usage: spack [options] file.exe\n"
        "  (default)     pack in place\n"
        "  -o <out>      write result to <out>, keep input untouched\n"
        "  -d            restore the original exe from a packed file\n"
        "  -l            list info about the file\n"
        "  -t            test a packed file (decompression check)\n"
        "  --stub <f>    use a stub template file instead of the embedded one\n"
        "  --level <n>   compression level 0..10 (default 9)\n"
        "  -h            this help\n");
}

int main(int argc, char **argv)
{
    const char *inPath = NULL, *outPath = NULL, *stubPath = NULL;
    int level = 9, mode = 0;

    SetConsoleOutputCP(CP_UTF8);
    banner();

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) outPath = argv[++i];
        else if (!strcmp(argv[i], "--stub") && i + 1 < argc) stubPath = argv[++i];
        else if (!strcmp(argv[i], "--level") && i + 1 < argc) level = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d")) mode = 1;
        else if (!strcmp(argv[i], "-l")) mode = 2;
        else if (!strcmp(argv[i], "-t")) mode = 3;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(); return 0; }
        else if (argv[i][0] == '-') { fprintf(stderr, "spack: unknown option %s\n", argv[i]); usage(); return 1; }
        else inPath = argv[i];
    }
    if (!inPath) { usage(); return 1; }

    size_t targetSize = 0;
    uint8_t *target = readFile(inPath, &targetSize);
    if (!target) return 1;

    if (mode == 2) {
        const SpackCfg *cfg = findPayload(target, targetSize);
        if (cfg) {
            printf("%s: SPacked, %llu bytes packed (original %llu bytes, %.1f%%)\n",
                   inPath, (unsigned long long)targetSize,
                   (unsigned long long)cfg->uncompressedSize,
                   100.0 * targetSize / (double)cfg->uncompressedSize);
        } else {
            printf("%s: not packed, %zu bytes\n", inPath, targetSize);
        }
        free(target);
        return 0;
    }

    if (mode == 1 || mode == 3) {
        const SpackCfg *cfg = findPayload(target, targetSize);
        if (!cfg) {
            fprintf(stderr, "spack: %s is not an SPacked file\n", inPath);
            free(target);
            return 1;
        }
        size_t origSize = 0;
        uint8_t *orig = inflatePayload(cfg, &origSize);
        if (!orig) { free(target); return 1; }
        if (mode == 3) {
            printf("spack: %s OK (%zu bytes packed, original %zu bytes)\n",
                   inPath, targetSize, origSize);
            free(orig); free(target);
            return 0;
        }
        const char *dst = outPath ? outPath : inPath;
        int rc = outPath ? writeFile(dst, orig, origSize)
                          : replaceFile(dst, orig, origSize);
        if (rc == 0)
            printf("spack: %s restored -> %s (%zu bytes)\n", inPath, dst, origSize);
        free(orig); free(target);
        return rc == 0 ? 0 : 1;
    }

    if (findPayload(target, targetSize)) {
        fprintf(stderr, "spack: %s is already packed\n", inPath);
        free(target);
        return 1;
    }
    IMAGE_NT_HEADERS64 *targetNt = checkTarget(target, targetSize, inPath);
    if (!targetNt) { free(target); return 1; }

    uint8_t *stub = NULL;
    size_t stubSize = 0;
    if (stubPath) {
        stub = readFile(stubPath, &stubSize);
        if (!stub) { free(target); return 1; }
    } else {
        stubSize = (size_t)(_binary_stub_exe_end - _binary_stub_exe_start);
        stub = malloc(stubSize);
        if (!stub) { fprintf(stderr, "spack: out of memory\n"); free(target); return 1; }
        memcpy(stub, _binary_stub_exe_start, stubSize);
    }

    IMAGE_NT_HEADERS64 *stubNt = (IMAGE_NT_HEADERS64 *)(stub + ((IMAGE_DOS_HEADER *)stub)->e_lfanew);
    if (findSection(stubNt, SPACK_SECTION_NAME)) {
        fprintf(stderr, "spack: stub template already contains a payload section\n");
        free(target); free(stub); return 1;
    }
    {

        IMAGE_SECTION_HEADER *firstSection = IMAGE_FIRST_SECTION(stubNt);
        uint8_t *headerEnd = (uint8_t *)&firstSection[stubNt->FileHeader.NumberOfSections + 1];
        if (headerEnd > stub + stubNt->OptionalHeader.SizeOfHeaders) {
            fprintf(stderr, "spack: no room in stub section table for another section\n");
            free(target); free(stub); return 1;
        }
    }
    if (targetNt->OptionalHeader.SectionAlignment != stubNt->OptionalHeader.SectionAlignment) {
        fprintf(stderr, "spack: section alignment mismatch (target %u vs stub %u)\n",
                targetNt->OptionalHeader.SectionAlignment, stubNt->OptionalHeader.SectionAlignment);
        free(target); free(stub); return 1;
    }

    uLongf compBound = compressBound((mz_ulong)targetSize);
    uint8_t *comp = malloc(compBound);
    if (!comp) { fprintf(stderr, "spack: out of memory\n"); free(target); free(stub); return 1; }
    uLongf compSize = compBound;
    if (mz_compress2(comp, &compSize, target, (mz_ulong)targetSize, level) != MZ_OK) {
        fprintf(stderr, "spack: compression failed\n");
        free(target); free(stub); free(comp); return 1;
    }

    uint32_t fileAlign = stubNt->OptionalHeader.FileAlignment;
    uint32_t sectionAlign = stubNt->OptionalHeader.SectionAlignment;

    IMAGE_SECTION_HEADER *tbl = IMAGE_FIRST_SECTION(stubNt);
    unsigned sectionCount = stubNt->FileHeader.NumberOfSections;
    uint32_t sectionEnd = 0, rawEnd = 0;
    for (unsigned i = 0; i < sectionCount; i++) {
        uint32_t vs = tbl[i].Misc.VirtualSize, rs = tbl[i].SizeOfRawData;
        uint32_t virtualEnd = tbl[i].VirtualAddress + (vs > rs ? vs : rs);
        if (virtualEnd > sectionEnd) sectionEnd = virtualEnd;
        uint32_t rawDataEnd = tbl[i].PointerToRawData + rs;
        if (rawDataEnd > rawEnd) rawEnd = rawDataEnd;
    }
    uint32_t newVa = alignUp(sectionEnd, sectionAlign);
    uint32_t rawOffset = alignUp(rawEnd, fileAlign);

    uint32_t payloadSize = (uint32_t)(sizeof(SpackCfg) + compSize);
    uint32_t rawSize = alignUp(payloadSize, fileAlign);
    size_t outSize = (size_t)rawOffset + rawSize;

    uint8_t *decompressed = calloc(1, outSize);
    if (!decompressed) { fprintf(stderr, "spack: out of memory\n"); return 1; }
    memcpy(decompressed, stub, stubSize < rawOffset ? stubSize : rawOffset);

    SpackCfg cfg = { SPACK_MAGIC, SPACK_FLAG_ZLIB, (uint32_t)compSize, 0, (uint64_t)targetSize };
    memcpy(decompressed + rawOffset, &cfg, sizeof(cfg));
    memcpy(decompressed + rawOffset + sizeof(cfg), comp, compSize);

    IMAGE_NT_HEADERS64 *outNt = (IMAGE_NT_HEADERS64 *)(decompressed + ((IMAGE_DOS_HEADER *)decompressed)->e_lfanew);
    IMAGE_SECTION_HEADER *ns = &IMAGE_FIRST_SECTION(outNt)[outNt->FileHeader.NumberOfSections];
    memset(ns, 0, sizeof(*ns));
    memcpy(ns->Name, SPACK_SECTION_NAME, sizeof(SPACK_SECTION_NAME));
    ns->Misc.VirtualSize = payloadSize;
    ns->VirtualAddress = newVa;
    ns->SizeOfRawData = rawSize;
    ns->PointerToRawData = rawOffset;
    ns->Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ;
    outNt->FileHeader.NumberOfSections = sectionCount + 1;
    outNt->OptionalHeader.SizeOfImage = alignUp(newVa + rawSize, sectionAlign);

    outNt->OptionalHeader.Subsystem = targetNt->OptionalHeader.Subsystem;

    const char *dst = outPath ? outPath : inPath;
    int rc = outPath ? writeFile(dst, decompressed, outSize)
                      : replaceFile(dst, decompressed, outSize);
    if (rc == 0)
        printf("spack: %s %zu -> %zu bytes (%.1f%%) [compressed %.1f%%, stub %zu bytes]\n",
               inPath, targetSize, outSize, 100.0 * outSize / targetSize,
               100.0 * compSize / targetSize, stubSize);

    free(target); free(stub); free(comp); free(decompressed);
    return rc == 0 ? 0 : 1;
}

#ifndef SPACK_FORMAT_H
#define SPACK_FORMAT_H

#include <stdint.h>

#define SPACK_MAGIC       0x81C4A77Eu
#define SPACK_SECTION_NAME ".sdata"
#define SPACK_FLAG_ZLIB   0x00000001u

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint32_t flags;
    uint32_t compressedSize;
    uint32_t reserved;
    uint64_t uncompressedSize;
} SpackCfg;
#pragma pack(pop)

#endif

#include "pl_lz4.h"

/* Keep the upstream symbols local even in an installed static SDK archive. */
#define LZ4LIB_VISIBILITY static
#define LZ4_PUBLISH_STATIC_FUNCTIONS
#define LZ4_FORCE_MEMORY_ACCESS 0
/* These internal definitions have no public declaration to make them static. */
#define LZ4_compress_destSize_extState pl_lz4_compress_destSize_extState
#define LZ4_compress_forceExtDict pl_lz4_compress_forceExtDict
#define LZ4_decompress_safe_forceExtDict pl_lz4_decompress_safe_forceExtDict
#define LZ4_decompress_safe_partial_forceExtDict pl_lz4_decompress_safe_partial_forceExtDict
#define LZ4_loadDict_internal pl_lz4_loadDict_internal
#include "lz4.c"

int pl_lz4_compress(const void* source, void* target, int size, int capacity)
{
    return LZ4_compress_default(source, target, size, capacity);
}

int pl_lz4_decompress(const void* source, void* target, int size, int capacity)
{
    return LZ4_decompress_safe(source, target, size, capacity);
}

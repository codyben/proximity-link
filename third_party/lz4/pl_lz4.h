#ifndef PROXIMITYLINK_PRIVATE_LZ4_H
#define PROXIMITYLINK_PRIVATE_LZ4_H
#ifdef __cplusplus
extern "C" {
#endif
int pl_lz4_compress(const void* source, void* target, int size, int capacity);
int pl_lz4_decompress(const void* source, void* target, int size, int capacity);
#ifdef __cplusplus
}
#endif
#endif

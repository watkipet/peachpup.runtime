/* SPDX-License-Identifier: Apache-2.0 */
#ifndef PEACHPUP_EXTENSIONS_H
#define PEACHPUP_EXTENSIONS_H
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define PEACHPUP_EXPORT __declspec(dllexport)
#else
#define PEACHPUP_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { const char* data; size_t size; } pp_bytes;
typedef uint32_t pp_scalar_kind;
enum {
    PP_BOOLEAN = 1, PP_INTEGER = 2, PP_TEXT = 3
};
typedef struct {
    pp_scalar_kind kind;
    int64_t number;
    pp_bytes text;
} pp_scalar;

/* Invoke result exactly once, synchronously. The host copies buffers before it returns. */
typedef void (*pp_result)(void* context, const pp_scalar* value, pp_bytes error);
typedef void (*pp_evaluate)(pp_bytes configuration, const pp_scalar* input,
                            pp_result result, void* context);

typedef struct {
    const char* name;
    const char* input;
    pp_scalar_kind input_kind;
    const char* output;
    pp_scalar_kind output_kind;
    pp_evaluate evaluate;
} pp_scalar_block_v1;

/* Return a descriptor with module lifetime, or NULL for an unknown implementation. */
typedef const pp_scalar_block_v1* (*pp_library_v1)(pp_bytes key, uint32_t version);

#ifdef __cplusplus
}
#endif
#endif

/* SPDX-License-Identifier: Apache-2.0 */
#include <peachpup/extensions.h>

#include <string.h>

static void echo(pp_bytes config, const pp_scalar* in, pp_result emit, void* context) {
    if (config.size == 5 && memcmp(config.data, "error", 5) == 0) {
        const pp_bytes error = {"fixture rejected input", 22};
        emit(context, NULL, error);
        return;
    }
    pp_bytes success = {NULL, 0};
    emit(context, in, success);
}

PEACHPUP_EXPORT const pp_scalar_block_v1* peachpup_native_c_v1(pp_bytes key, uint32_t version) {
    static const pp_scalar_block_v1 block = {"C echo", "source", PP_TEXT, "result", PP_TEXT, echo};
    const char expected[] = "fixture.echo";
    return version == 1 && key.size == sizeof(expected) - 1 &&
           memcmp(key.data, expected, sizeof(expected) - 1) == 0 ? &block : NULL;
}

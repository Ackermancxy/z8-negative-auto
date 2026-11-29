#ifndef NEG_STORAGE_H
#define NEG_STORAGE_H

#include <stdbool.h>
#include "fenestra_sdk.h"

#define NEG_LUT_DIRECTORY "Negative-Auto"
#define NEG_LUT_RELATIVE "LUTS\\" NEG_LUT_DIRECTORY
#define NEG_FS_MKDIR "negative_auto.card.mkdir"
#define NEG_FS_REMOVE "negative_auto.card.remove"

static inline FxResult neg_native_call(FxSdkClient *client, const FxServiceModule *api,
                                      uint64_t binding, uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    const uint64_t args[8] = {a, b, c, d};
    return fx_sdk_platform(client, api, FX_BIND_CALL, binding, 0, 0, args, sizeof(args));
}

static inline FxResult neg_lut_state(FxSdkClient *client, const FxServiceModule *api, uint64_t slots)
{
    const uint32_t request[4] = {UINT32_C(0x3149544c), 0, 0, 0};
    return fx_sdk_platform(client, api, FX_BIND_CALL, slots, 65u, 0, request, sizeof(request));
}

static inline char neg_lut_drive(const FxServiceReply *reply)
{
    const uint8_t *d = reply->data;
    return reply->bytes == 168u && d[0] == 'L' && d[1] == 'T' && d[2] == 'I' && d[3] == '1' &&
           d[4] == 1u && d[6] == 168u && (d[12] == 'A' || d[12] == 'B') ? (char)d[12] : 0;
}

/* These two filesystem routines are the ones used by the r7 native LUT
 * worker and Live Photo codec. The fingerprints are from r7's EG image. */
static inline FxResult neg_storage_declare(FxSdkClient *client, const FxServiceModule *api,
                                            bool remove_file)
{
    const char *name = remove_file ? NEG_FS_REMOVE : NEG_FS_MKDIR;
    FxBindingInfo b = {.kind = FX_BIND_FUNCTION, .abi = FX_CALL_U64_8, .version = 1,
        .capabilities = FX_SDK_NATIVE,
        .original = {0x68, 0x82, 0xfc, 0x17, 0xf3, 0x7b, 0x01, 0xa9,
                     0x14, 0xbb, 0x83, 0xd2, 0x14, 0x5d, 0xa0, 0xf2},
        .address = remove_file ? UINT64_C(0x402dda4c) : UINT64_C(0x402ddbdc)};
    if (remove_file) b.original[0] = 0x70;
    for (unsigned i = 0; name[i]; ++i) b.name[i] = name[i];
    return fx_sdk_declare(client, api, &b);
}
#endif

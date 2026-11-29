#include "card.h"
#include "storage.h"

enum {
    MEM, CARD_OPEN, CARD_WRITE, CARD_CLOSE, CARD_RENAME,
    TEMP_AT = 0, FINAL_AT = 64, DONE_AT = 128, PARENT_AT = 136, CATEGORY_AT = 176,
};
static const uint32_t NOT_FOUND = UINT32_C(0x80000010);
static const char *const names[] = {
    "core.memory", "camera.card.open", "camera.card.write", "camera.card.close", "camera.card.rename",
};

static NegCardStage next_binding(NegCard *card)
{
    while (card->service < NEG_IO_HANDLES && card->binding[card->service]) {
        ++card->service;
    }
    if (card->service < NEG_IO_HANDLES) {
        return IO_BIND_NATIVE;
    }
    if (!card->memory) return IO_BUFFER;
    return card->mkdir ? IO_PATHS : IO_DECLARE_MKDIR;
}

void neg_card_begin(NegCard *card, const NegProfile *profile, char drive)
{
    neg_filename(profile, card->filename);
    card->result = NEG_CARD_WRITING;
    card->drive = drive;
    card->service = card->attempts = 0;
    card->size = card->sent = card->rows_queued = card->rows_written = 0;
    card->fd = -1;
    card->failed = false;
    card->stage = drive ? next_binding(card) : card->slots ? IO_DRIVE : IO_BIND_SLOTS;
}

static FxResult put_paths(NegCard *card, FxSdkClient *client, const FxServiceModule *api)
{
    struct {
        FxMemoryRequest memory;
        char paths[NEG_DATA];
    } packet = {.memory = {.handle = card->memory, .bytes = NEG_DATA, .offset = 0}};
    const char root[] = "A:\\FENESTRA\\" NEG_LUT_RELATIVE "\\";
    const char parent[] = "A:\\FENESTRA\\LUTS";
    for (unsigned i = 0; i < sizeof(parent); ++i) packet.paths[PARENT_AT + i] = parent[i];
    for (unsigned i = 0; i < sizeof(root) - 1u; ++i) {
        packet.paths[TEMP_AT + i] = packet.paths[FINAL_AT + i] = root[i];
        if (i + 2u < sizeof(root)) packet.paths[CATEGORY_AT + i] = root[i];
    }
    packet.paths[TEMP_AT] = packet.paths[FINAL_AT] = card->drive;
    packet.paths[PARENT_AT] = packet.paths[CATEGORY_AT] = card->drive;
    for (unsigned i = 0; card->filename[i]; ++i) {
        packet.paths[sizeof(root) - 1u + i] = card->filename[i];
        packet.paths[FINAL_AT + sizeof(root) - 1u + i] = card->filename[i];
    }
    char *suffix = packet.paths + sizeof(root) - 1u + 12u;
    suffix[0] = '.';
    suffix[1] = 't';
    suffix[2] = 'm';
    suffix[3] = 'p';
    suffix[4] = '\0';
    return fx_sdk_platform(client, api, FX_BIND_CALL, card->binding[MEM], FX_MEMORY_WRITE,
                           0, &packet, sizeof(packet));
}

FxResult neg_card_submit(NegCard *card, NegCube *cube, FxSdkClient *client, const FxServiceModule *api)
{
    if (card->stage == IO_COPY && !card->size) {
        card->size = neg_cube_emit(cube, card->chunk, sizeof(card->chunk));
        card->sent = 0;
        if (cube->next) card->rows_queued = cube->next - 1u;
        if (!card->size) {
            card->stage = IO_CLOSE_TEMP;
        }
    }
    const uint64_t native = card->native;
    switch (card->stage) {
    case IO_BIND_SLOTS:
        return fx_sdk_open(client, api, "slots.state", 1u);
    case IO_DRIVE:
        return neg_lut_state(client, api, card->slots);
    case IO_BIND_NATIVE:
        return fx_sdk_open(client, api, names[card->service], 1u);
    case IO_BUFFER:
        return fx_sdk_memory_allocate(client, api, card->binding[MEM], NEG_BUFFER, 1u);
    case IO_DECLARE_MKDIR:
        return neg_storage_declare(client, api, false);
    case IO_BIND_MKDIR:
        return fx_sdk_open(client, api, NEG_FS_MKDIR, 1u);
    case IO_PATHS:
        return put_paths(card, client, api);
    case IO_MKDIR_PARENT:
        return neg_native_call(client, api, card->mkdir, native + PARENT_AT, 0, 0, 0);
    case IO_MKDIR_CATEGORY:
        return neg_native_call(client, api, card->mkdir, native + CATEGORY_AT, 0, 0, 0);
    case IO_CHECK_FINAL:
    case IO_VERIFY:
        return neg_native_call(client, api, card->binding[CARD_OPEN], native + FINAL_AT, 0, 0, 0);
    case IO_OPEN_TEMP:
        return neg_native_call(client, api, card->binding[CARD_OPEN], native + TEMP_AT, 0x301u, 0, 0);
    case IO_COPY:
        return fx_sdk_memory_module(client, api, card->binding[MEM], card->memory, NEG_DATA,
                                    card->chunk, card->size, 0);
    case IO_WRITE:
        return neg_native_call(client, api, card->binding[CARD_WRITE], (uint32_t)card->fd,
                    native + NEG_DATA + card->sent, card->size - card->sent, native + DONE_AT);
    case IO_COUNT: {
        FxMemoryRequest request = {.handle = card->memory, .offset = DONE_AT, .bytes = 4};
        return fx_sdk_platform(client, api, FX_BIND_CALL, card->binding[MEM], FX_MEMORY_READ,
                               0, &request, sizeof(request));
    }
    case IO_CLOSE_EXISTING:
    case IO_CLOSE_TEMP:
    case IO_CLOSE_FINAL:
        return neg_native_call(client, api, card->binding[CARD_CLOSE], (uint32_t)card->fd, 0, 0, 0);
    case IO_RENAME:
        return neg_native_call(client, api, card->binding[CARD_RENAME], native + TEMP_AT, native + FINAL_AT, 0, 0);
    }
    return FX_ARGUMENT;
}

static void fail(NegCard *card)
{
    if (card->fd >= 0 && card->stage != IO_CLOSE_EXISTING &&
        card->stage != IO_CLOSE_TEMP && card->stage != IO_CLOSE_FINAL) {
        card->failed = true;
        card->stage = IO_CLOSE_TEMP;
    } else {
        card->fd = -1;
        card->result = NEG_CARD_ERROR;
    }
}

void neg_card_reply(NegCard *card, const FxServiceReply *reply)
{
    if (reply->result == FX_BUSY && ++card->attempts < 120u) {
        return;
    }
    card->attempts = 0;
    if (card->stage == IO_DECLARE_MKDIR && reply->result == FX_STATE) {
        card->stage = IO_BIND_MKDIR;
        return;
    }
    if (reply->result != FX_OK) {
        if (card->stage == IO_DRIVE || card->stage == IO_BIND_SLOTS) {
            card->result = NEG_CARD_SELECT;
        } else {
            fail(card);
        }
        return;
    }

    uint32_t result = (uint32_t)reply->value[0];
    switch (card->stage) {
    case IO_BIND_SLOTS:
        card->slots = reply->value[0];
        if (!card->slots) {
            card->result = NEG_CARD_SELECT;
        } else {
            card->stage = IO_DRIVE;
        }
        break;
    case IO_DRIVE:
        card->drive = neg_lut_drive(reply);
        if (card->drive) card->stage = next_binding(card);
        else card->result = NEG_CARD_SELECT;
        break;
    case IO_BIND_NATIVE:
        if (reply->value[0]) {
            card->binding[card->service] = reply->value[0];
            card->stage = next_binding(card);
        } else {
            fail(card);
        }
        break;
    case IO_BUFFER:
        if (reply->value[0] && reply->value[1]) {
            card->memory = reply->value[0];
            card->native = reply->value[1];
            card->stage = next_binding(card);
        } else {
            fail(card);
        }
        break;
    case IO_DECLARE_MKDIR:
        card->stage = IO_BIND_MKDIR;
        break;
    case IO_BIND_MKDIR:
        card->mkdir = reply->value[0];
        if (card->mkdir) card->stage = IO_PATHS;
        else fail(card);
        break;
    case IO_PATHS:
        card->stage = IO_MKDIR_PARENT;
        break;
    case IO_MKDIR_PARENT:
        /* Existing directories also return a native error. Opening the
         * final path below verifies that both directory components exist. */
        card->stage = IO_MKDIR_CATEGORY;
        break;
    case IO_MKDIR_CATEGORY:
        card->stage = IO_CHECK_FINAL;
        break;
    case IO_CHECK_FINAL:
        if ((int32_t)result >= 0) {
            card->fd = (int32_t)result;
            card->stage = IO_CLOSE_EXISTING;
        } else if (result == NOT_FOUND) {
            card->stage = IO_OPEN_TEMP;
        } else {
            fail(card);
        }
        break;
    case IO_OPEN_TEMP:
    case IO_VERIFY:
        if ((int32_t)result >= 0) {
            card->fd = (int32_t)result;
            card->stage = card->stage == IO_OPEN_TEMP ? IO_COPY : IO_CLOSE_FINAL;
        } else {
            fail(card);
        }
        break;
    case IO_COPY:
        if (result == card->size) {
            card->stage = IO_WRITE;
        } else {
            fail(card);
        }
        break;
    case IO_WRITE:
        if (result == 0u) {
            card->stage = IO_COUNT;
        } else {
            fail(card);
        }
        break;
    case IO_COUNT: {
        const uint8_t *b = reply->data;
        uint32_t done = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
        if (reply->bytes != 4u || !done || done > card->size - card->sent) {
            fail(card);
            break;
        }
        card->sent += done;
        if (card->sent == card->size) {
            card->rows_written = card->rows_queued;
            card->size = 0;
            card->stage = IO_COPY;
        } else {
            card->stage = IO_WRITE;
        }
        break;
    }
    case IO_CLOSE_TEMP:
    case IO_CLOSE_EXISTING:
    case IO_CLOSE_FINAL:
        card->fd = -1;
        if (result || card->failed) {
            fail(card);
        } else if (card->stage == IO_CLOSE_TEMP) {
            card->stage = IO_RENAME;
        } else {
            card->result = card->stage == IO_CLOSE_EXISTING ? NEG_CARD_EXISTS : NEG_CARD_SAVED;
        }
        break;
    case IO_RENAME:
        if (result == 0u) {
            card->stage = IO_VERIFY;
        } else {
            fail(card);
        }
        break;
    }
}

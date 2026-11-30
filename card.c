#include "card.h"
#include "storage.h"
#include "crop.h"

enum {
    MEM, CARD_OPEN, CARD_WRITE, CARD_CLOSE, CARD_RENAME, CARD_READ,
    TEMP_AT = 0, FINAL_AT = 64, DONE_AT = 128, PARENT_AT = 136, CATEGORY_AT = 176,
};
static const uint32_t NOT_FOUND = UINT32_C(0x80000010);
static const char *const names[] = {
    "core.memory", "camera.card.open", "camera.card.write", "camera.card.close", "camera.card.rename", "camera.card.read",
};

static NegCardStage next_binding(NegCard *card)
{
    unsigned needed = card->photo ? NEG_IO_HANDLES : CARD_READ;
    while (card->service < needed && card->binding[card->service]) {
        ++card->service;
    }
    if (card->service < needed) {
        return IO_BIND_NATIVE;
    }
    if (!card->memory) return IO_BUFFER;
    return card->mkdir ? IO_PATHS : IO_DECLARE_MKDIR;
}

static void start(NegCard *card, char drive)
{
    card->result = NEG_CARD_WRITING;
    card->drive = drive;
    card->service = card->attempts = 0;
    card->size = card->sent = card->rows_queued = card->rows_written = 0;
    card->fd = -1;
    card->failed = false;
    card->checksum = card->checked = UINT64_C(14695981039346656037);
    card->total = card->verified = 0;
    card->stage = drive ? next_binding(card) : card->slots ? IO_DRIVE : IO_BIND_SLOTS;
}

void neg_card_begin(NegCard *card, const NegProfile *profile, char drive)
{
    card->photo = false;
    neg_filename(profile, card->filename);
    start(card, drive);
}

void neg_card_begin_photo(NegCard *card, char drive, uint64_t hash, const NegCrop *crop)
{
    static const char hex[] = "0123456789ABCDEF";
    const char suffix[] = ".JPG";
    hash ^= (uint64_t)crop->bounds.left << 48 | (uint64_t)crop->bounds.top << 32 |
            (uint64_t)crop->bounds.right << 16 | crop->bounds.bottom;
    hash = (hash ^ (hash >> 32)) * UINT64_C(1099511628211);
    card->filename[0] = 'N';
    for (unsigned i = 0; i < 7u; ++i) card->filename[i + 1u] = hex[(hash >> (24u - 4u * i)) & 15u];
    for (unsigned i = 0; i < sizeof(suffix); ++i) card->filename[8u + i] = suffix[i];
    card->photo = true;
    start(card, drive);
}

void neg_card_photo_chunk(NegCard *card, NegCrop *crop, bool complete)
{
    card->sent = 0;
    card->size = crop->length;
    for (unsigned i = 0; i < crop->length; ++i) {
        card->chunk[i] = (char)crop->data[i];
        card->checksum = (card->checksum ^ crop->data[i]) * UINT64_C(1099511628211);
    }
    card->total += crop->length;
    crop->length = 0;
    if (complete && !card->size) card->stage = IO_CLOSE_TEMP;
}

static FxResult put_paths(NegCard *card, FxSdkClient *client, const FxServiceModule *api)
{
    struct {
        FxMemoryRequest memory;
        char paths[NEG_DATA];
    } packet = {.memory = {.handle = card->memory, .bytes = NEG_DATA, .offset = 0}};
    const char *root = card->photo ? "A:\\FENESTRA\\Negative-Auto-JPG\\" : "A:\\FENESTRA\\" NEG_LUT_RELATIVE "\\";
    const char *parent = card->photo ? "A:\\FENESTRA" : "A:\\FENESTRA\\LUTS";
    for (unsigned i = 0; parent[i]; ++i) packet.paths[PARENT_AT + i] = parent[i];
    unsigned n = 0;
    while (root[n]) ++n;
    for (unsigned i = 0; i < n; ++i) {
        packet.paths[TEMP_AT + i] = packet.paths[FINAL_AT + i] = root[i];
        if (i + 1u < n) packet.paths[CATEGORY_AT + i] = root[i];
    }
    packet.paths[TEMP_AT] = packet.paths[FINAL_AT] = card->drive;
    packet.paths[PARENT_AT] = packet.paths[CATEGORY_AT] = card->drive;
    for (unsigned i = 0; card->filename[i]; ++i) {
        packet.paths[n + i] = card->filename[i];
        packet.paths[FINAL_AT + n + i] = card->filename[i];
    }
    char *suffix = packet.paths + n + (card->photo ? 8u : 12u);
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
    if (!card->photo && card->stage == IO_COPY && !card->size) {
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
    case IO_READ_VERIFY:
        return neg_native_call(client, api, card->binding[CARD_READ], (uint32_t)card->fd,
                               native + NEG_DATA, sizeof(card->chunk), native + DONE_AT);
    case IO_VERIFY_COPY:
        return fx_sdk_memory_module(client, api, card->binding[MEM], card->memory, NEG_DATA,
                                    card->chunk, card->actual, 1u);
    case IO_VERIFY_COUNT:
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

void neg_card_abort(NegCard *card)
{
    if (card->fd >= 0 && card->stage != IO_CLOSE_EXISTING &&
        card->stage != IO_CLOSE_TEMP && card->stage != IO_CLOSE_FINAL) {
        card->failed = true;
        card->stage = card->stage >= IO_READ_VERIFY ? IO_CLOSE_FINAL : IO_CLOSE_TEMP;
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
            neg_card_abort(card);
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
            neg_card_abort(card);
        }
        break;
    case IO_BUFFER:
        if (reply->value[0] && reply->value[1]) {
            card->memory = reply->value[0];
            card->native = reply->value[1];
            card->stage = next_binding(card);
        } else {
            neg_card_abort(card);
        }
        break;
    case IO_DECLARE_MKDIR:
        card->stage = IO_BIND_MKDIR;
        break;
    case IO_BIND_MKDIR:
        card->mkdir = reply->value[0];
        if (card->mkdir) card->stage = IO_PATHS;
        else neg_card_abort(card);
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
            neg_card_abort(card);
        }
        break;
    case IO_OPEN_TEMP:
    case IO_VERIFY:
        if ((int32_t)result >= 0) {
            card->fd = (int32_t)result;
            card->stage = card->stage == IO_OPEN_TEMP ? IO_COPY : card->photo ? IO_READ_VERIFY : IO_CLOSE_FINAL;
        } else {
            neg_card_abort(card);
        }
        break;
    case IO_COPY:
        if (result == card->size) {
            card->stage = IO_WRITE;
        } else {
            neg_card_abort(card);
        }
        break;
    case IO_WRITE:
        if (result == 0u) {
            card->stage = IO_COUNT;
        } else {
            neg_card_abort(card);
        }
        break;
    case IO_COUNT: {
        const uint8_t *b = reply->data;
        uint32_t done = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
        if (reply->bytes != 4u || !done || done > card->size - card->sent) {
            neg_card_abort(card);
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
    case IO_READ_VERIFY:
        if (result) neg_card_abort(card);
        else card->stage = IO_VERIFY_COUNT;
        break;
    case IO_VERIFY_COUNT: {
        const uint8_t *b = reply->data;
        unsigned count = (unsigned)b[0] | (unsigned)b[1] << 8 | (unsigned)b[2] << 16 | (unsigned)b[3] << 24;
        if (reply->bytes != 4u || count > sizeof(card->chunk) || count > card->total - card->verified) neg_card_abort(card);
        else if (!count) {
            card->failed = card->checked != card->checksum || card->total != card->verified;
            card->stage = IO_CLOSE_FINAL;
        } else {
            card->actual = count;
            card->stage = IO_VERIFY_COPY;
        }
        break;
    }
    case IO_VERIFY_COPY:
        if (result != card->actual) neg_card_abort(card);
        else {
            for (unsigned i = 0; i < card->actual; ++i)
                card->checked = (card->checked ^ (uint8_t)card->chunk[i]) * UINT64_C(1099511628211);
            card->verified += card->actual;
            card->stage = IO_READ_VERIFY;
        }
        break;
    case IO_CLOSE_TEMP:
    case IO_CLOSE_EXISTING:
    case IO_CLOSE_FINAL:
        card->fd = -1;
        if (result || card->failed) {
            neg_card_abort(card);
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
            neg_card_abort(card);
        }
        break;
    }
}

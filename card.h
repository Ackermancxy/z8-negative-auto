#ifndef NEGATIVE_CARD_H
#define NEGATIVE_CARD_H

#include "negative.h"
#include "fenestra_sdk.h"

typedef enum {
    NEG_CARD_IDLE, NEG_CARD_WRITING, NEG_CARD_SAVED, NEG_CARD_EXISTS,
    NEG_CARD_SELECT, NEG_CARD_ERROR,
} NegCardResult;

typedef enum {
    IO_BIND_SLOTS, IO_DRIVE, IO_BIND_NATIVE, IO_BUFFER, IO_DECLARE_MKDIR, IO_BIND_MKDIR,
    IO_PATHS, IO_MKDIR_PARENT, IO_MKDIR_CATEGORY,
    IO_CHECK_FINAL, IO_CLOSE_EXISTING, IO_OPEN_TEMP, IO_COPY, IO_WRITE, IO_COUNT,
    IO_CLOSE_TEMP, IO_RENAME, IO_VERIFY, IO_CLOSE_FINAL,
    IO_READ_VERIFY, IO_VERIFY_COUNT, IO_VERIFY_COPY,
} NegCardStage;

enum { NEG_BUFFER = 16384, NEG_DATA = 256, NEG_IO_HANDLES = 6 };
struct NegCrop;
typedef struct {
    uint64_t slots, binding[NEG_IO_HANDLES], memory, native, mkdir;
    int32_t fd;
    NegCardStage stage;
    NegCardResult result;
    unsigned service, attempts;
    char drive, filename[21];
    uint32_t size, sent, rows_queued, rows_written;
    bool failed;
    bool photo;
    uint64_t checksum, checked;
    uint32_t total, verified, actual;
    char chunk[NEG_BUFFER - NEG_DATA];
} NegCard;

void neg_card_begin(NegCard *card, const NegProfile *profile, char drive);
void neg_card_begin_photo(NegCard *card, char drive, uint64_t hash, const struct NegCrop *crop);
void neg_card_abort(NegCard *card);
void neg_card_photo_chunk(NegCard *card, struct NegCrop *crop, bool complete);
FxResult neg_card_submit(NegCard *card, NegCube *cube, FxSdkClient *client, const FxServiceModule *api);
void neg_card_reply(NegCard *card, const FxServiceReply *reply);

#endif

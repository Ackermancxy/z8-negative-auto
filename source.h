#ifndef NEG_SOURCE_H
#define NEG_SOURCE_H
#include "fenestra_sdk.h"
#include "sample.h"

typedef enum {
    SOURCE_IDLE, SOURCE_ACTIVE, SOURCE_DONE, SOURCE_NO_PHOTO, SOURCE_BAD_JPEG, SOURCE_FORMAT, SOURCE_IO,
    SOURCE_CHANGED, SOURCE_REMOVED
} SourceResult;

typedef enum {
    SRC_BIND, SRC_ALLOC, SRC_PATH, SRC_DIR_OPEN, SRC_DIR_FD, SRC_NEXT, SRC_ENTRY, SRC_DIR_CLOSE,
    SRC_OPEN, SRC_READ, SRC_COUNT, SRC_COPY, SRC_PROCESS, SRC_SAMPLE, SRC_CLOSE,
    SRC_DECLARE_REMOVE, SRC_BIND_REMOVE, SRC_REMOVE,
} SourceStage;

typedef enum { SOURCE_FOLDERS, SOURCE_FILES, SOURCE_CANDIDATE, SOURCE_DECODE } SourcePhase;

enum { SRC_BINDINGS = 7, SRC_BLOCK = 65536, SRC_BUFFER = SRC_BLOCK * 2 + 16, SRC_NAME = 13,
       SRC_FOLDERS = 900, SRC_RECENT = 48 };

typedef struct {
    uint64_t time;
    uint8_t drive;
    bool protected;
    unsigned folder_number, number;
    char folder[SRC_NAME], name[SRC_NAME];
} NegPhoto;

typedef struct {
    uint64_t binding[SRC_BINDINGS], memory, native;
    SourceResult result, terminal;
    SourceStage stage;
    uint8_t drive;
    int32_t fd;
    unsigned bind, attempts, entries, folder_count, folder_next, scanned_entries;
    SourcePhase phase;
    bool automatic, io_error, final, draining, verify_only;
    uint64_t hash, expected_hash, remove;
    uint32_t loaded, requested, actual, read_bytes;
    unsigned recent_count;
    NegPhoto recent[SRC_RECENT];
    char folders[SRC_FOLDERS][SRC_NAME];
    NegPhoto current, selected;
    NegSample sample;
    NegJpegReader jpeg;
    uint8_t input[SRC_BUFFER];
} NegSource;

void neg_source_begin(NegSource *s, char drive);
void neg_source_reopen(NegSource *s, NegPhoto photo, struct NegCrop *crop, bool verify_only);
void neg_source_abort(NegSource *s);
const NegPreview *neg_source_preview(void);
void neg_source_forget_selected(NegSource *s);
void neg_source_step(NegSource *s);
FxResult neg_source_submit(NegSource *s, FxSdkClient *client, const FxServiceModule *api);
void neg_source_reply(NegSource *s, const FxServiceReply *reply);
#endif

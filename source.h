#ifndef NEG_SOURCE_H
#define NEG_SOURCE_H
#include "fenestra_sdk.h"
#include "sample.h"

typedef enum {
    SOURCE_IDLE, SOURCE_ACTIVE, SOURCE_DONE, SOURCE_NO_PHOTO, SOURCE_BAD_JPEG, SOURCE_FORMAT, SOURCE_IO
} SourceResult;

typedef enum {
    SRC_BIND, SRC_ALLOC, SRC_PATH, SRC_DIR_OPEN, SRC_DIR_FD, SRC_NEXT, SRC_ENTRY, SRC_DIR_CLOSE,
    SRC_OPEN, SRC_READ, SRC_COUNT, SRC_COPY, SRC_PROCESS, SRC_SAMPLE, SRC_CLOSE,
} SourceStage;

typedef enum { SOURCE_FOLDERS, SOURCE_FILES, SOURCE_CANDIDATE, SOURCE_DECODE } SourcePhase;

enum { SRC_BINDINGS = 7, SRC_BLOCK = 65536, SRC_BUFFER = SRC_BLOCK * 2 + 16, SRC_NAME = 13,
       SRC_FOLDERS = 900 };

typedef struct {
    uint64_t time;
    uint8_t drive;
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
    bool automatic, io_error, final;
    uint32_t loaded, requested, actual, read_bytes;
    char folders[SRC_FOLDERS][SRC_NAME];
    NegPhoto current, selected;
    NegSample sample;
    NegJpegReader jpeg;
    uint8_t input[SRC_BUFFER];
} NegSource;

void neg_source_begin(NegSource *s, char drive);
void neg_source_step(NegSource *s);
FxResult neg_source_submit(NegSource *s, FxSdkClient *client, const FxServiceModule *api);
void neg_source_reply(NegSource *s, const FxServiceReply *reply);
#endif

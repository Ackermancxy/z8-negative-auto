#ifndef NEG_MANAGE_H
#define NEG_MANAGE_H

#include "storage.h"

enum { LUT_NAME = 32, LUT_PATH = 80, LUT_ITEMS = 512, LUT_PAGE = 5 };
typedef enum { LUT_LIBRARY, LUT_FLAT, LUT_CATEGORY } LutView;
typedef enum {
    LUT_IDLE, LUT_SCANNING, LUT_READY, LUT_DELETING, LUT_DELETED,
    LUT_ACTIVE, LUT_SLOT_CHANGED, LUT_IO_ERROR, LUT_LIMIT
} LutResult;
typedef enum {
    LUT_BIND, LUT_BUFFER, LUT_DRIVE, LUT_DIR_PATH, LUT_DIR_OPEN, LUT_DIR_FD,
    LUT_DIR_NEXT, LUT_DIR_ENTRY, LUT_DIR_CLOSE, LUT_DECLARE_REMOVE, LUT_BIND_REMOVE,
    LUT_DELETE_PATH, LUT_DELETE_STATE, LUT_DELETE_CALL
} LutStage;

typedef struct {
    uint64_t handles[5], memory, native, remove;
    unsigned bind, count, first, selected, entries, retries;
    int32_t fd;
    char drive, category[LUT_NAME];
    LutView view;
    LutResult result, after_close, after_scan;
    LutStage stage;
    char items[LUT_ITEMS][LUT_NAME];
    char delete_relative[64];
} LutManager;

bool lut_manager_busy(const LutManager *manager);
const char *lut_manager_status(const LutManager *manager);
const char *lut_manager_selection(const LutManager *manager);
void lut_manager_refresh(LutManager *manager);
void lut_manager_pick(LutManager *manager, unsigned choice);
void lut_manager_remove(LutManager *manager);
void lut_manager_choices(const LutManager *manager, FxUiControl *row);
FxResult lut_manager_submit(LutManager *manager, FxSdkClient *client, const FxServiceModule *api);
void lut_manager_reply(LutManager *manager, const FxServiceReply *reply);
#endif

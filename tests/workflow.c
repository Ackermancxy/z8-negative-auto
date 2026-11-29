#include "../card.h"
#include "../source.h"
#include "../storage.h"
#include "cube.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    MEM = 1, DIR_OPEN, DIR_NEXT, DIR_CLOSE, OPEN, READ, SEEK, CLOSE, WRITE, RENAME, SLOTS, MKDIR, REMOVE,
};
static const char *const bindings[] = {
    "", "core.memory", "camera.card.directory.open", "camera.card.directory.next",
    "camera.card.directory.close", "camera.card.open", "camera.card.read",
    "camera.card.seek64", "camera.card.close", "camera.card.write", "camera.card.rename", "slots.state",
    NEG_FS_MKDIR, NEG_FS_REMOVE,
};
static FxServiceExchange exchange;
static FxServiceModule api = {.base = {.bytes = sizeof(FxServiceModule)},
    .service_abi = FX_SERVICE_ABI, .generation = 1, .exchange = &exchange};
static uint8_t memory[3][70000], photo[2][20 * 1024 * 1024], exported[800000];
static size_t photo_bytes[2], active, position, written, allocations;
static unsigned action, entries, opens, closes, dir_mode, reads, publishes, scans;
static bool exists, read_error, a_has_photo, b_missing;
static unsigned progress_seen;
static char status_text[FX_UI_TEXT], photo_text[FX_UI_TEXT];
static FxUiControl picker, deletion;
static uint32_t revision, picker_revision, deletion_revision, event_type, event_value, event_revision;
static char manager_status[FX_UI_TEXT], active_lut[64];
static char lut_slot = 'A';
static bool removed, category_exists, root_exists;

extern int fenestra_module_entry(const FxModuleServices *);

static void service_ui(const FxServiceRequest *q, FxServiceReply *r)
{
    if (q->arg[0] == FX_UI_QUERY) {
        FxUiInfo info = {.abi = 1, .bytes = sizeof(info),
            .capabilities = FX_UI_CAP_ROOT | FX_UI_CAP_MODAL | FX_UI_CAP_EVENT_REVISION};
        r->bytes = sizeof(info);
        memcpy(r->data, &info, sizeof(info));
    } else if (q->arg[0] == FX_UI_PUT) {
        FxUiControl row;
        memcpy(&row, q->data, sizeof(row));
        r->value[0] = ++revision;
        if (row.id == 2u) assert(row.kind == FX_UI_PAGE && row.parent == 1u);
        if (row.id == 13u) assert(row.kind == FX_UI_PAGE && row.parent == 1u);
        if (row.id == 14u) {
            picker = row;
            picker_revision = revision;
        }
        if (row.id == 15u) {
            deletion = row;
            deletion_revision = revision;
        }
        if (row.id == 16u) memcpy(manager_status, row.label, sizeof(manager_status));
        if (row.id == 5u) memcpy(photo_text, row.text, sizeof(photo_text));
        if (row.id == 4u) {
            memcpy(status_text, row.label, sizeof(status_text));
            if (strstr(row.label, "正在查找") && row.text[0] == 'A') progress_seen |= 1u;
            if (strstr(row.label, "正在查找") && row.text[0] == 'B') progress_seen |= 2u;
            if (strstr(row.label, "正在读取") && strstr(row.text, "KB")) progress_seen |= 4u;
            if (strstr(row.label, "正在解码") && strchr(row.text, '%')) progress_seen |= 8u;
            if (strstr(row.label, "正在计算")) progress_seen |= 16u;
            if (strstr(row.label, "正在准备")) progress_seen |= 32u;
            if (strstr(row.label, "正在写出") && strchr(row.text, '%')) progress_seen |= 64u;
            if (strstr(row.label, "正在校验")) progress_seen |= 128u;
        }
    } else {
        assert(q->arg[0] == FX_UI_POLL);
        if (action) {
            FxUiEvent event = {.event = event_type ? event_type : FX_INPUT_ACTIVATE,
                .control = action, .value = event_value, .reserved = event_revision};
            memcpy(r->data, &event, sizeof(event));
            r->bytes = sizeof(event);
            action = 0;
            event_type = event_value = event_revision = 0;
        } else r->result = FX_EMPTY;
    }
}

static void service_memory(const FxServiceRequest *q, FxServiceReply *r)
{
    FxMemoryRequest req;
    memcpy(&req, q->data, sizeof(req));
    unsigned op = (unsigned)q->arg[2];
    if (op == FX_MEMORY_ALLOCATE) {
        assert(allocations < sizeof(memory) / sizeof(memory[0]) && req.bytes <= sizeof(memory[0]));
        r->value[1] = (uintptr_t)memory[allocations++];
        r->value[0] = allocations;
        return;
    }
    assert(req.handle > 0 && req.handle <= allocations);
    uint8_t *p = memory[req.handle - 1u] + req.offset;
    assert((size_t)req.offset + req.bytes <= sizeof(memory[0]));
    if (op == FX_MEMORY_READ) {
        memcpy(r->data, p, req.bytes);
        r->bytes = req.bytes;
    } else if (op == FX_MEMORY_WRITE) {
        assert(q->bytes == sizeof(req) + req.bytes);
        memcpy(p, q->data + sizeof(req), req.bytes);
    } else {
        FxModuleMemoryRequest bulk;
        memcpy(&bulk, q->data, sizeof(bulk));
        assert((size_t)bulk.offset + bulk.bytes <= sizeof(memory[0]));
        p = memory[bulk.handle - 1u] + bulk.offset;
        void *local = (void *)(uintptr_t)bulk.module_address;
        if (op == FX_MEMORY_TO_MODULE) memcpy(local, p, bulk.bytes);
        else if (op == FX_MEMORY_FROM_MODULE) memcpy(p, local, bulk.bytes);
        else assert(false);
        r->value[0] = bulk.bytes;
    }
}

static void set_entry(uint8_t *dst, const char *name, bool directory)
{
    memset(dst, 0, 0x220);
    if (strlen(name) <= 12u) strcpy((char *)dst, name);
    else for (size_t i = 0; name[i]; ++i) dst[14u + i * 2u] = (uint8_t)name[i];
    dst[0x20e] = (uint8_t)(directory ? 16 : 32);
    dst[0x218] = 1;
}

static void service_card(const FxServiceRequest *q, FxServiceReply *r)
{
    uint64_t a[8];
    memcpy(a, q->data, sizeof(a));
    switch (q->arg[1]) {
    case DIR_OPEN: {
        const char *path = (const char *)(uintptr_t)a[0];
        if ((!a_has_photo && !strcmp(path, "A:\\DCIM")) ||
            (b_missing && !strcmp(path, "B:\\DCIM"))) {
            /* An unavailable second slot can return an error other than ENOENT. */
            r->value[0] = b_missing ? UINT32_C(0x80000024) : UINT32_C(0x80000010);
            break;
        }
        assert(path[0] == 'A' || path[0] == 'B');
        if (!strcmp(path + 1, ":\\DCIM")) dir_mode = 1u;
        else if (!strcmp(path + 1, ":\\DCIM\\100NCZ_8")) dir_mode = 2u;
        else if (!strcmp(path + 1, ":\\DCIM\\101NCZ_8")) dir_mode = 3u;
        else if (!strcmp(path + 1, ":\\FENESTRA\\LUTS")) {
            assert(root_exists);
            dir_mode = 4u;
        } else if (!strcmp(path + 1, ":\\FENESTRA\\LUTS\\Negative-Auto")) {
            assert(category_exists);
            dir_mode = 5u;
        }
        else assert(false);
        scans |= 1u << dir_mode;
        entries = 0;
        *(int32_t *)(uintptr_t)a[1] = 9;
        ++opens;
        break;
    }
    case DIR_NEXT: {
        assert(a[0] == 9);
        uint8_t *dst = (uint8_t *)(uintptr_t)a[1];
        if (dir_mode == 1u && entries < 2u) {
            set_entry(dst, entries == 0 ? "101NCZ_8" : "100NCZ_8", true);
        } else if (dir_mode == 2u && entries < 4u) {
            const char *const names[] = {"DSC_0019.NEF", "DSC_0003.JPG", "DSC_0010.MOV", "DSC_0008.JPG"};
            set_entry(dst, names[entries], false);
        } else if (dir_mode == 3u && !entries) {
            set_entry(dst, "DSC_0030.NEF", false);
        } else if (dir_mode == 4u && entries < 3u) {
            const char *const names[] = {"Negative-Auto", "../DCIM", "01-Fuji-Film"};
            set_entry(dst, names[entries], true);
        } else if (dir_mode == 5u && entries < 8u - (unsigned)removed) {
            const char *const names[] = {"A.cube", "B.CUBE", "C.cube", "D.cube", "E.cube",
                "F.cube", "Great-Film-LUT.cube", "victim.JPG"};
            set_entry(dst, names[entries + (unsigned)removed], false);
        } else r->value[0] = UINT32_C(0x80000030);
        ++entries;
        break;
    }
    case DIR_CLOSE: assert(a[0] == 9); ++closes; break;
    case OPEN: {
        const char *path = (const char *)(uintptr_t)a[0];
        if ((path[0] == 'A' || path[0] == 'B') &&
            !strcmp(path + 1, ":\\DCIM\\100NCZ_8\\DSC_0008.JPG")) {
            active = path[0] == 'A' ? 1u : 0u;
            r->value[0] = 18;
            position = 0;
            ++opens;
        } else {
            const char prefix[] = "A:\\FENESTRA\\LUTS\\Negative-Auto\\NC";
            assert(category_exists && !strncmp(path, prefix, sizeof(prefix) - 1u));
            if (strstr(path, ".tmp")) {
                assert(a[1] == 0x301u);
                r->value[0] = 19;
                written = 0;
                ++opens;
            } else {
                assert(strstr(path, ".cube") && !a[1]);
                r->value[0] = exists ? 20 : UINT32_C(0x80000010);
                opens += exists;
            }
        }
        break;
    }
    case READ: {
        assert(a[0] == 18 && position <= photo_bytes[active]);
        if (read_error) {
            r->value[0] = 5;
            break;
        }
        size_t left = photo_bytes[active] - position;
        size_t n = a[2] < left ? (size_t)a[2] : left;
        /* Force additional read steps to cover offsets and short reads. */
        if (n > 16021) n = 16021;
        memcpy((void *)(uintptr_t)a[1], photo[active] + position, n);
        *(uint32_t *)(uintptr_t)a[3] = (uint32_t)n;
        position += n;
        ++reads;
        break;
    }
    case CLOSE: assert(a[0] >= 18 && a[0] <= 20); ++closes; break;
    case WRITE:
        assert(a[0] == 19 && a[2] <= sizeof(exported) - written);
        memcpy(exported + written, (void *)(uintptr_t)a[1], (size_t)a[2]);
        written += (size_t)a[2];
        *(uint32_t *)(uintptr_t)a[3] = (uint32_t)a[2];
        break;
    case RENAME:
        assert(strstr((char *)(uintptr_t)a[0], ".tmp") && strstr((char *)(uintptr_t)a[1], ".cube"));
        exists = true;
        ++publishes;
        break;
    case MKDIR: {
        const char *path = (const char *)(uintptr_t)a[0];
        if (!strcmp(path, "A:\\FENESTRA\\LUTS")) {
            if (root_exists) r->value[0] = 1;
            root_exists = true;
        } else {
            assert(root_exists && !strcmp(path, "A:\\FENESTRA\\LUTS\\Negative-Auto"));
            if (category_exists) r->value[0] = 1;
            category_exists = true;
        }
        break;
    }
    case REMOVE:
        assert(!removed && !active_lut[0] &&
               !strcmp((const char *)(uintptr_t)a[0], "A:\\FENESTRA\\LUTS\\Negative-Auto\\A.cube"));
        removed = true;
        break;
    default: assert(false);
    }
}

static void tick(void)
{
    api.time_ms += 33;
    assert(fenestra_module_entry(&api.base) == 0);
    const FxServiceRequest *q = &exchange.request;
    if (q->sequence == exchange.reply.sequence) return;
    FxServiceReply r = {.sequence = q->sequence, .result = FX_OK};
    if (q->operation == FX_S_UI) service_ui(q, &r);
    else if (q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_OPEN) {
        for (unsigned i = 1; i < sizeof(bindings) / sizeof(bindings[0]); ++i) {
            if (!strcmp((const char *)q->data, bindings[i])) r.value[0] = i;
        }
        assert(r.value[0]);
    } else if (q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_DECLARE) {
        FxBindingInfo binding;
        memcpy(&binding, q->data, sizeof(binding));
        assert(binding.kind == FX_BIND_FUNCTION && binding.abi == FX_CALL_U64_8);
        assert(!strcmp(binding.name, NEG_FS_MKDIR) || !strcmp(binding.name, NEG_FS_REMOVE));
    } else if (q->arg[1] == MEM) service_memory(q, &r);
    else if (q->arg[1] == SLOTS) {
        assert(q->arg[2] == 65u);
        r.bytes = 168;
        memcpy(r.data, "LTI1", 4);
        r.data[4] = 1;
        r.data[6] = 168;
        r.data[12] = (uint8_t)lut_slot;
        r.data[16] = active_lut[0] != 0;
        memcpy(r.data + 104, active_lut, sizeof(active_lut));
    } else service_card(q, &r);
    exchange.reply = r;
}

static void until(const char *status)
{
    for (unsigned i = 0; i < 12000u && !strstr(status_text, status); ++i) tick();
    assert(strstr(status_text, status));
}

static unsigned option(const char *name)
{
    for (unsigned i = 0; i < picker.option_count; ++i)
        if (!strcmp(picker.options[i], name)) return i;
    return FX_UI_OPTIONS;
}

static void input(unsigned control, unsigned type, unsigned value, unsigned observed)
{
    action = control;
    event_type = type;
    event_value = value;
    event_revision = observed;
    for (unsigned i = 0; i < 300u; ++i) tick();
    assert(!action && opens == closes);
}

static void pick(const char *name)
{
    unsigned i = option(name);
    assert(i < FX_UI_OPTIONS);
    input(14, FX_INPUT_CHANGE, i, picker_revision);
}

static void manage_luts(void)
{
    input(13, FX_INPUT_FOCUS, 0, 0);
    assert(option("../DCIM") == FX_UI_OPTIONS && option("01-Fuji-Film") < FX_UI_OPTIONS);
    pick("Negative-Auto");
    pick("下一页");
    assert(option("Great-Film-LUT.cube") < FX_UI_OPTIONS && option("victim.JPG") == FX_UI_OPTIONS);
    pick("上一页");
    pick("B.CUBE");
    assert(!strcmp(deletion.text, "B.CUBE"));
    uint32_t stale = deletion_revision;
    pick("A.cube");
    assert(!strcmp(deletion.text, "A.cube"));
    input(15, FX_INPUT_CANCEL, 1, deletion_revision);
    input(15, FX_INPUT_ACCEPT, 0, stale);
    assert(!removed);
    strcpy(active_lut, "LUTS\\Negative-Auto\\A.cube");
    input(15, FX_INPUT_ACCEPT, 0, deletion_revision);
    assert(!removed && strstr(manager_status, "无LUT"));
    active_lut[0] = 0;
    lut_slot = 'B';
    input(15, FX_INPUT_ACCEPT, 0, deletion_revision);
    assert(!removed && strstr(manager_status, "卡槽已切换"));
    lut_slot = 'A';
    pick("返回目录");
    pick("Negative-Auto");
    pick("A.cube");
    input(15, FX_INPUT_ACCEPT, 0, deletion_revision);
    assert(removed && strstr(manager_status, "LUT 已删除") && option("A.cube") == FX_UI_OPTIONS);
    assert(option("B.CUBE") < FX_UI_OPTIONS);
}

int main(int argc, char **argv)
{
    assert(argc == 3 || argc == 4);
    for (unsigned i = 0; i < 2; ++i) {
        FILE *f = fopen(argv[i + 1u], "rb");
        assert(f);
        photo_bytes[i] = fread(photo[i], 1, sizeof(photo[i]), f);
        assert(fclose(f) == 0 && photo_bytes[i] && photo_bytes[i] < sizeof(photo[i]));
    }

    until("开始检测");
    action = 3u;
    until("片基为边缘估计");
    assert(!strcmp(photo_text, "B:100NCZ_8/DSC_0008.JPG"));
    assert(reads > 1 && opens == closes && scans == 14u);
    action = 12u;
    until("已写入 Negative-Auto");
    assert(publishes == 1 && opens == closes);
    static JpegCube parsed;
    jpeg_cube_init(&parsed);
    char line[160];
    size_t used = 0;
    for (size_t i = 0; i < written; ++i) {
        if (exported[i] == '\n') {
            line[used] = 0;
            assert(jpeg_cube_line(&parsed, line));
            used = 0;
        } else {
            assert(used + 1 < sizeof(line));
            line[used++] = (char)exported[i];
        }
    }
    assert(jpeg_cube_finish(&parsed));
    action = 12u;
    until("已存在");
    assert(publishes == 1 && opens == closes);
    a_has_photo = true;
    action = 3u;
    until("正在查找 JPG");
    until("片基为边缘估计");
    assert(!strcmp(photo_text, "B:100NCZ_8/DSC_0008.JPG"));
    b_missing = true;
    action = 3u;
    until("正在查找 JPG");
    until("片基为边缘估计");
    assert(!strcmp(photo_text, "A:100NCZ_8/DSC_0008.JPG"));
    exists = false;
    action = 12u;
    until("已写入 Negative-Auto");
    assert(publishes == 2 && opens == closes);
    assert(strstr((const char *)exported, "BASE 218,15"));
    b_missing = false;
    a_has_photo = false;
    read_error = true;
    action = 3u;
    until("读卡失败");
    assert(opens == closes && publishes == 2);
    if (argc == 4) {
        FILE *f = fopen(argv[3], "rb");
        assert(f);
        photo_bytes[0] = fread(photo[0], 1, sizeof(photo[0]), f);
        assert(fclose(f) == 0 && photo_bytes[0] && photo_bytes[0] < sizeof(photo[0]));
        read_error = false;
        action = 3u;
        until("找到齿孔旁片基");
        assert(!strcmp(photo_text, "B:100NCZ_8/DSC_0008.JPG"));
        exists = false;
        action = 12u;
        until("已写入 Negative-Auto");
        assert(publishes == 3 && opens == closes);
        assert(strstr((const char *)exported, "BASE 230,158,80"));
    }
    assert(progress_seen == 255u);
    puts("Live progress, JPG-only discovery across DCIM and slots, missing B, full-size decode, independent LUTs, read failure PASS");
    manage_luts();
    puts("LUT directory, pagination, cancel, stale confirmation, active LUT, card switch, selected deletion PASS");
}

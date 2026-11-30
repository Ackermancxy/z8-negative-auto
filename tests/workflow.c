#include "../card.h"
#include "../source.h"
#include "../storage.h"
#include "fenestra_scene.h"
#include "cube.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    MEM = 1, DIR_OPEN, DIR_NEXT, DIR_CLOSE, OPEN, READ, SEEK, CLOSE, WRITE, RENAME, SLOTS, MKDIR, REMOVE, SCENE,
};
static const char *const bindings[] = {
    "", "core.memory", "camera.card.directory.open", "camera.card.directory.next",
    "camera.card.directory.close", "camera.card.open", "camera.card.read",
    "camera.card.seek64", "camera.card.close", "camera.card.write", "camera.card.rename", "slots.state",
    NEG_FS_MKDIR, NEG_FS_REMOVE, "camera.display.scene",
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
static FxUiControl photo_picker, clean_dialog;
static uint32_t photo_revision, clean_revision;
static bool crop_directory, crop_exists, jpg_removed, crop_verify_error;
static size_t cropped_size, cropped_at;
static uint8_t cropped[2 * 1024 * 1024];
static unsigned preview_frames;
static uint64_t preview_fingerprint;
static char crop_text[FX_UI_TEXT];
static const char crop_prefix[] = ":\\FENESTRA\\Negative-Auto-JPG\\";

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
        if (row.id == 17u) {
            photo_picker = row;
            photo_revision = revision;
        }
        if (row.id == 27u) memcpy(crop_text, row.label, sizeof(crop_text));
        if (row.id == 28u) {
            clean_dialog = row;
            clean_revision = revision;
        }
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
            (!strcmp(path + 1, ":\\DCIM\\100NCZ_8\\DSC_0008.JPG") ||
             !strcmp(path + 1, ":\\DCIM\\100NCZ_8\\DSC_0003.JPG"))) {
            active = path[0] == 'A' || strstr(path, "0003") ? 1u : 0u;
            r->value[0] = 18;
            position = 0;
            ++opens;
        } else if (!strncmp(path + 1, crop_prefix, sizeof(crop_prefix) - 1u)) {
            assert(crop_directory);
            if (strstr(path, ".tmp")) {
                assert(a[1] == 0x301u);
                cropped_size = 0;
                r->value[0] = 21;
                ++opens;
            } else {
                assert(strstr(path, ".JPG") && !a[1]);
                cropped_at = 0;
                r->value[0] = crop_exists ? 22 : UINT32_C(0x80000010);
                opens += crop_exists;
            }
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
        if (a[0] == 22) {
            size_t left = cropped_size - cropped_at;
            size_t n = a[2] < left ? (size_t)a[2] : left;
            if (n > 8051u) n = 8051u;
            uint8_t *dst = (uint8_t *)(uintptr_t)a[1];
            memcpy(dst, cropped + cropped_at, n);
            if (n && crop_verify_error) dst[0] ^= 1u;
            *(uint32_t *)(uintptr_t)a[3] = (uint32_t)n;
            cropped_at += n;
            break;
        }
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
    case CLOSE: assert(a[0] >= 18 && a[0] <= 22); ++closes; break;
    case WRITE:
        if (a[0] == 21) {
            assert(a[2] <= sizeof(cropped) - cropped_size);
            memcpy(cropped + cropped_size, (void *)(uintptr_t)a[1], (size_t)a[2]);
            cropped_size += (size_t)a[2];
            *(uint32_t *)(uintptr_t)a[3] = (uint32_t)a[2];
            break;
        }
        assert(a[0] == 19 && a[2] <= sizeof(exported) - written);
        memcpy(exported + written, (void *)(uintptr_t)a[1], (size_t)a[2]);
        written += (size_t)a[2];
        *(uint32_t *)(uintptr_t)a[3] = (uint32_t)a[2];
        break;
    case RENAME:
        if (strstr((char *)(uintptr_t)a[1], ".JPG")) {
            assert(strstr((char *)(uintptr_t)a[0], ".tmp") && cropped_size && !crop_exists);
            crop_exists = true;
            break;
        }
        assert(strstr((char *)(uintptr_t)a[0], ".tmp") && strstr((char *)(uintptr_t)a[1], ".cube"));
        exists = true;
        ++publishes;
        break;
    case MKDIR: {
        const char *path = (const char *)(uintptr_t)a[0];
        if (!strcmp(path+1, ":\\FENESTRA")) break;
        if (!strcmp(path+1, ":\\FENESTRA\\Negative-Auto-JPG")) {
            crop_directory = true;
            break;
        }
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
        if (strstr((const char *)(uintptr_t)a[0], ".JPG")) {
            assert(!jpg_removed && crop_exists && cropped_at == cropped_size);
            assert(!strcmp((const char *)(uintptr_t)a[0], "B:\\DCIM\\100NCZ_8\\DSC_0003.JPG"));
            jpg_removed = true;
            break;
        }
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
    } else if (q->arg[1] == SCENE) {
        if (q->arg[2] == FX_SCENE_QUERY) {
            FxSceneInfo info = {.abi = 1, .bytes = sizeof(info), .capabilities = FX_SCENE_CAP_PAGE | FX_SCENE_CAP_IMAGE};
            memcpy(r.data, &info, sizeof(info));
            r.bytes = sizeof(info);
        } else if (q->arg[2] == FX_SCENE_SUBMIT) {
            FxSceneImageSubmission scene;
            memcpy(&scene, q->data, sizeof(scene));
            assert(((scene.base.page == 23u && scene.base.count == 2u) ||
                   (scene.base.page == 29u && scene.base.count == 6u)) &&
                   scene.data_bytes > sizeof(FxSceneImage));
            const uint8_t *pixels = (const uint8_t *)(uintptr_t)scene.data + sizeof(FxSceneImage);
            preview_fingerprint = 0;
            for (unsigned i = 0; i < scene.data_bytes - sizeof(FxSceneImage); ++i)
                preview_fingerprint = preview_fingerprint * 31u + pixels[i];
            ++preview_frames;
        } else assert(q->arg[2] == FX_SCENE_HIDE);
    } else service_card(q, &r);
    exchange.reply = r;
}

static void until(const char *status)
{
    for (unsigned i = 0; i < 12000u && !strstr(status_text, status); ++i) tick();
    if (!strstr(status_text, status)) fprintf(stderr,"Wanted %s, got %s\n",status,status_text);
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

static void photo_workflow(const char *output)
{
    for (unsigned i = 0; i < 50u; ++i) tick();
    unsigned option = 1;
    while (option < photo_picker.option_count &&
           strcmp(photo_picker.options[option], "B:100NCZ_8/DSC_0003.JPG")) ++option;
    assert(option < photo_picker.option_count);
    input(17, FX_INPUT_CHANGE, option, photo_revision);
    assert(!strcmp(photo_text, "B:100NCZ_8/DSC_0003.JPG"));
    assert(strstr(status_text, "找到连续片边"));

    input(23, FX_INPUT_FOCUS, 0, 0);
    assert(preview_frames == 1u && preview_fingerprint);
    uint64_t normal = preview_fingerprint;
    input(23, FX_INPUT_BLUR, 0, 0);
    input(20, FX_INPUT_CHANGE, 4, 0);
    input(23, FX_INPUT_FOCUS, 0, 0);
    assert(preview_frames == 2u && preview_fingerprint != normal);
    input(23, FX_INPUT_BLUR, 0, 0);
    input(20, FX_INPUT_CHANGE, 2, 0);
    input(29, FX_INPUT_FOCUS, 0, 0);
    assert(preview_frames == 3u);
    input(29, FX_INPUT_BLUR, 0, 0);

    crop_verify_error = true;
    input(26, FX_INPUT_ACTIVATE, 0, 0);
    assert(!jpg_removed && strstr(crop_text, "裁切失败") && !(clean_dialog.flags & FX_UI_ENABLED));
    crop_exists = crop_verify_error = false;
    input(26, FX_INPUT_ACTIVATE, 0, 0);
    assert(!jpg_removed && strstr(crop_text, "裁切 JPG 已保存") && (clean_dialog.flags & FX_UI_ENABLED));
    assert(cropped[0] == 255u && cropped[1] == 216u && cropped[cropped_size - 1u] == 217u);
    if (output) {
        FILE *f = fopen(output, "wb");
        assert(f);
        assert(fwrite(cropped, 1, cropped_size, f) == cropped_size && fclose(f) == 0);
    }
    input(28, FX_INPUT_CANCEL, 1, clean_revision);
    input(28, FX_INPUT_ACCEPT, 0, clean_revision - 1u);
    assert(!jpg_removed);
    /* A replaced original must be preserved even when the selected path
     * still matches and the output JPEG has already been verified. */
    photo[1][photo_bytes[1] - 3u] ^= 1u;
    input(28, FX_INPUT_ACCEPT, 0, clean_revision);
    assert(!jpg_removed && strstr(crop_text, "原 JPG 已变化"));
    photo[1][photo_bytes[1] - 3u] ^= 1u;
    input(17, FX_INPUT_CHANGE, option, photo_revision);
    crop_exists = false;
    input(26, FX_INPUT_ACTIVATE, 0, 0);
    input(28, FX_INPUT_ACCEPT, 0, clean_revision);
    assert(jpg_removed && strstr(crop_text, "RAW 保留"));
    puts("Photo picker, RGB preview, tone adjustment, crop overlay, verified JPG output and safe cleanup PASS");
}

int main(int argc, char **argv)
{
    assert(argc >= 3 && argc <= 5);
    for (unsigned i = 0; i < 2; ++i) {
        FILE *f = fopen(argv[i + 1u], "rb");
        assert(f);
        photo_bytes[i] = fread(photo[i], 1, sizeof(photo[i]), f);
        assert(fclose(f) == 0 && photo_bytes[i] && photo_bytes[i] < sizeof(photo[i]));
    }

    until("开始检测");
    action = 3u;
    until("找到连续片边");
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
    photo_workflow(argc == 5 ? argv[4] : NULL);
    a_has_photo = true;
    action = 3u;
    until("正在查找 JPG");
    until("找到连续片边");
    assert(!strcmp(photo_text, "B:100NCZ_8/DSC_0008.JPG"));
    b_missing = true;
    action = 3u;
    until("正在查找 JPG");
    until("找到连续片边");
    assert(!strcmp(photo_text, "A:100NCZ_8/DSC_0008.JPG"));
    exists = false;
    action = 12u;
    until("已写入 Negative-Auto");
    assert(publishes == 2 && opens == closes);
    unsigned r, g, b;
    assert(sscanf(strstr((const char *)exported, "BASE "), "BASE %u,%u,%u", &r, &g, &b) == 3);
    assert(r >= 213u && r <= 223u && g >= 153u && g <= 163u && b >= 94u && b <= 104u);
    b_missing = false;
    a_has_photo = false;
    read_error = true;
    action = 3u;
    until("读卡失败");
    assert(opens == closes && publishes == 2);
    if (argc >= 4 && argv[3][0]) {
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

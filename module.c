#include "card.h"
#include "source.h"
#include "manage.h"
#include "crop.h"
#include "fenestra_scene_sdk.h"

enum { ROOT = 1, DEBUG, SCAN, STATUS, INPUT, SOURCE, PROFILE, BASE, PATCHES, EDGE, DENSITY, SAVE,
       MGR_PAGE, MGR_PICK, MGR_DELETE, MGR_STATUS, PHOTOS, TUNE, EXPOSURE, WARMTH, TINT, SATURATION,
       PREVIEW, CROP_PAGE, CROP_MODE, CROP_SAVE, CROP_STATUS, CLEAN_JPG, CROP_PREVIEW, LAST = CROP_PREVIEW };
_Static_assert(LAST < 32u, "dirty control bitset");
typedef enum { UI_INFO, UI_PUT, UI_INPUT, SOURCE_IO_REQUEST, SAVE_IO_REQUEST, MGR_IO_REQUEST,
               SCENE_OPEN, SCENE_QUERY, SCENE_DRAW, SCENE_HIDE } Pending;

static FxSdkClient client;
static NegSource source;
static NegCard card;
static NegCube cube;
static LutManager manager;
static NegCrop crop;
static bool manager_stale;
static Pending pending;
static uint32_t dirty, capabilities;
static uint32_t picker_revision, delete_revision, photos_revision, jpg_revision;
static unsigned first_photo, crop_mode;
static bool cropping, crop_started, crop_seen, cleanable, cleaning;
static char saved_jpg[21];
static int8_t tuning[4];
static uint64_t scene_binding;
static unsigned scene_row, scene_page;
static bool scene_requested, scene_supported, scene_queried, scene_visible, scene_unavailable;
static struct {
    FxSceneImage image;
    uint8_t rgba[NEG_PREVIEW_MAX_W * NEG_PREVIEW_MAX_H * 4];
} preview;
static FxSceneCommand preview_commands[6];
static uint64_t progress_at;
static unsigned progress_phase, progress_value;
enum {
    PROGRESS_NONE, PROGRESS_FILES, PROGRESS_HEADER, PROGRESS_DECODE, PROGRESS_SAMPLE,
    PROGRESS_PREPARE, PROGRESS_WRITE, PROGRESS_VERIFY
};
static unsigned next = ROOT, writing, source_choice, contrast = NEG_STANDARD;
static bool queried, save_started;

static void copy(char *out, const char *text, unsigned capacity)
{
    unsigned n = 0;
    while (n + 1u < capacity && text[n]) {
        out[n] = text[n];
        ++n;
    }
    out[n] = 0;
}

static char *number(char *out, unsigned value)
{
    char reverse[10];
    unsigned digits = 0;
    do {
        reverse[digits++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value);
    while (digits) {
        *out++ = reverse[--digits];
    }
    *out = 0;
    return out;
}

static bool exportable(void)
{
    return source.result == SOURCE_DONE &&
           (source.sample.rail || source.sample.rebate ||
            ((source.sample.quality == NEG_SAMPLE_STABLE || source.sample.quality == NEG_SAMPLE_ESTIMATED) &&
             source.sample.patches >= 8u));
}

static bool setup_cube(void)
{
    NegProfile profile = {.mode = NEG_COLOR, .contrast = (uint8_t)contrast,
        .span_q12 = source.sample.span_q12, .meter = source.sample.meter,
        .exposure = tuning[0], .warmth = tuning[1], .tint = tuning[2], .saturation = tuning[3]};
    for (unsigned c = 0; c < 3u; ++c) profile.base[c] = source.sample.base[c];
    return neg_cube_begin(&cube, &profile);
}

static void mark(unsigned id)
{
    dirty |= UINT32_C(1) << id;
}

static void progress(unsigned *phase, unsigned *value)
{
    *phase = PROGRESS_NONE;
    *value = 0;
    if (cropping) {
        *phase = card.stage >= IO_READ_VERIFY ? PROGRESS_VERIFY : PROGRESS_WRITE;
        *value = source.jpeg.info.m_height > 0 ?
            source.jpeg.y * 100u / (unsigned)source.jpeg.info.m_height : 0;
    } else if (source.result == SOURCE_ACTIVE && !cleaning) {
        if (source.phase != SOURCE_DECODE) {
            *phase = PROGRESS_FILES;
            *value = ((unsigned)source.drive << 24) | source.scanned_entries;
        } else if (source.stage == SRC_SAMPLE || (source.terminal == SOURCE_DONE && source.stage == SRC_CLOSE)) {
            *phase = PROGRESS_SAMPLE;
        } else if (source.jpeg.started) {
            *phase = PROGRESS_DECODE;
            unsigned width = (unsigned)source.jpeg.info.m_width;
            unsigned height = (unsigned)source.jpeg.info.m_height;
            unsigned done = (unsigned)(((uint64_t)source.jpeg.y * width + source.jpeg.x) * 100u /
                                       ((uint64_t)width * height));
            *value = done > 99u ? 99u : done;
        } else {
            *phase = PROGRESS_HEADER;
            *value = source.read_bytes / 1024u;
        }
    } else if (card.result == NEG_CARD_WRITING) {
        if (card.stage >= IO_CLOSE_TEMP) {
            *phase = PROGRESS_VERIFY;
        } else if (card.stage >= IO_COPY) {
            *phase = PROGRESS_WRITE;
            *value = card.rows_written * 99u / NEG_NODES;
        } else {
            *phase = PROGRESS_PREPARE;
        }
    }
}

static void refresh_progress(uint64_t now)
{
    unsigned phase, value;
    progress(&phase, &value);
    bool changed = phase != progress_phase;
    bool slot_changed = phase == PROGRESS_FILES && (value >> 24) != (progress_value >> 24);
    if (!changed && !slot_changed && (value == progress_value || now - progress_at < 180u)) {
        return;
    }
    if (changed && phase == PROGRESS_HEADER) dirty |= UINT32_C(1) << INPUT;
    progress_phase = phase;
    progress_value = value;
    progress_at = now;
    dirty |= UINT32_C(1) << STATUS;
    if (cropping) mark(CROP_STATUS);
}

static void show_progress(FxUiControl *ui)
{
    static const char *const labels[] = {
        "", "正在查找 JPG", "正在读取 JPG", "正在解码 JPG", "正在计算片基",
        "正在准备 LUT", "正在写出 LUT", "正在校验 LUT",
    };
    copy(ui->label, labels[progress_phase], sizeof(ui->label));
    char *out = ui->text;
    switch (progress_phase) {
    case PROGRESS_FILES:
        *out++ = (char)(progress_value >> 24);
        *out++ = ' ';
        out = number(out, source.folder_next);
        *out++ = '/';
        out = number(out, source.folder_count);
        *out++ = ' ';
        *out++ = '|';
        *out++ = ' ';
        out = number(out, progress_value & 0xffffffu);
        copy(out, " 条", 5u);
        break;
    case PROGRESS_HEADER:
        out = number(out, progress_value);
        copy(out, " KB", 4u);
        break;
    case PROGRESS_DECODE:
    case PROGRESS_WRITE:
        out = number(out, progress_value);
        *out++ = '%';
        *out = 0;
        break;
    default: break;
    }
}

static const char *status(void)
{
    if (cropping) return "正在裁切 JPG";
    if (save_started) {
        switch (card.result) {
        case NEG_CARD_WRITING: return "正在写出 LUT";
        case NEG_CARD_SAVED: return "已写入 Negative-Auto";
        case NEG_CARD_EXISTS: return "同参数 LUT 已存在";
        case NEG_CARD_SELECT: return "无法确定 LUT 卡槽";
        case NEG_CARD_ERROR: return "写卡失败";
        default: break;
        }
    }
    switch (source.result) {
    case SOURCE_ACTIVE: return "正在找照片和片基";
    case SOURCE_NO_PHOTO: return "DCIM 下没有找到 JPG";
    case SOURCE_BAD_JPEG: return "JPG 文件损坏或不完整";
    case SOURCE_FORMAT: return "JPG 编码格式暂不支持";
    case SOURCE_IO: return "读卡失败或扫描超限";
    case SOURCE_DONE:
        switch (source.sample.quality) {
        case NEG_SAMPLE_STABLE:
            return source.sample.rail ? "找到齿孔旁片基，可写出" :
                   source.sample.rebate ? "找到连续片边，可写出" :
                   exportable() ? "片基为边缘估计，可写出" : "片基为弱估计，未生成";
        case NEG_SAMPLE_ESTIMATED:
            return exportable() ? "片基为画内估计，可写出" : "片基为弱估计，未生成";
        default: return source.sample.perforated ? "找到齿孔，片边取样不足" : "片基证据不足，未生成";
        }
    default: return "拍完后按 OK 开始检测";
    }
}

static void update_result(void)
{
    for (unsigned id = STATUS; id <= SAVE; ++id) {
        dirty |= UINT32_C(1) << id;
    }
    mark(PHOTOS);
    mark(PREVIEW);
    mark(CROP_SAVE);
    mark(CROP_STATUS);
    mark(CLEAN_JPG);
    mark(CROP_PREVIEW);
}

static void photo_label(char out[32], const NegPhoto *photo)
{
    out[0] = (char)photo->drive;
    out[1] = ':';
    copy(out + 2, photo->folder, SRC_NAME);
    unsigned at = 2;
    while (out[at]) ++at;
    out[at++] = '/';
    copy(out + at, photo->name, SRC_NAME);
}

static unsigned photo_page_count(void)
{
    unsigned left = source.recent_count - first_photo;
    return left < 5u ? left : 5u;
}

static const char *crop_status(void)
{
    if (cleaning) {
        if (source.result == SOURCE_ACTIVE) return "正在核对原图 JPG";
        if (source.result == SOURCE_REMOVED) return "原 JPG 已删除，RAW 保留";
        if (source.result == SOURCE_CHANGED) return "原 JPG 已变化，保留原图";
        return "原 JPG 删除失败";
    }
    if (cropping) return source.result == SOURCE_CHANGED ? "原 JPG 已变化，停止写入" :
        card.stage >= IO_READ_VERIFY ? "正在回读校验 JPG" : "正在裁切和写入 JPG";
    if (crop_seen) {
        if (saved_jpg[0]) return "裁切 JPG 已保存并校验";
        if (card.result == NEG_CARD_EXISTS) return "同名裁切 JPG 已存在";
        if (card.result == NEG_CARD_ERROR) return "裁切失败，原图已保留";
    }
    return source.sample.crop_edges ? "已找到片边" : "暂未找到可靠裁切边界";
}

static void update_manager(void)
{
    dirty |= (UINT32_C(1) << MGR_PICK) | (UINT32_C(1) << MGR_DELETE) | (UINT32_C(1) << MGR_STATUS);
}

static bool busy(void)
{
    return source.result == SOURCE_ACTIVE || card.result == NEG_CARD_WRITING || lut_manager_busy(&manager);
}

static FxResult put(const FxServiceModule *api, unsigned id)
{
    static const char *const labels[] = {
        "机内负片 / Negative Auto", "取样调试", "检测最新 JPG", "", "照片", "照片卡槽", "反差",
        "片基 RGB", "保留窗口/取样单元", "边缘块 / 候选坐标", "RGB 密度跨度 Q12", "写出 LUT",
        "LUT 管理", "选择目录", "删除所选 LUT", "", "选择照片", "预览与色彩微调",
        "亮度", "冷暖", "绿 / 品红", "饱和度", "查看转正预览", "自动裁切",
        "裁切范围", "另存裁切 JPG", "", "删除原图 JPG", "查看裁切边框",
    };
    FxUiControl ui = {.abi = 1, .bytes = sizeof(ui), .id = id, .kind = FX_UI_ACTION,
                      .flags = FX_UI_ENABLED | FX_UI_VISIBLE, .parent = id <= DEBUG ? 0u : DEBUG};
    copy(ui.label, labels[id - 1u], sizeof(ui.label));
    switch (id) {
    case ROOT:
    case DEBUG:
        ui.kind = FX_UI_PAGE;
        ui.parent = id == DEBUG ? ROOT : 0u;
        if (id == ROOT && (capabilities & FX_UI_CAP_ROOT)) ui.flags |= FX_UI_ROOT;
        break;
    case SOURCE:
    case PROFILE: {
        static const char *const drives[] = {"自动查双卡", "A CFexpress", "B SD"};
        static const char *const contrasts[] = {"柔和", "标准", "高反差"};
        const char *const *options = id == SOURCE ? drives : contrasts;
        ui.kind = FX_UI_CHOICE;
        ui.value = id == SOURCE ? source_choice : contrast;
        ui.option_count = 3u;
        for (unsigned i = 0; i < 3u; ++i) {
            copy(ui.options[i], options[i], sizeof(ui.options[i]));
        }
        break;
    }
    case INPUT:
        ui.flags = FX_UI_VISIBLE;
        if (source.selected.name[0]) {
            ui.text[0] = (char)source.selected.drive;
            ui.text[1] = ':';
            unsigned i = 2;
            for (unsigned j = 0; source.selected.folder[j]; ++j) {
                ui.text[i++] = source.selected.folder[j];
            }
            ui.text[i++] = '/';
            copy(ui.text + i, source.selected.name, (unsigned)sizeof(ui.text) - i);
        }
        break;
    case BASE:
    case PATCHES:
    case EDGE:
    case DENSITY:
        ui.flags = FX_UI_VISIBLE;
        if (source.result == SOURCE_DONE && source.sample.patches) {
            if (id == BASE) neg_format_rgb(source.sample.base, ui.text);
            else if (id == PATCHES) {
                char *end = number(ui.text, source.sample.patches);
                *end++ = '/';
                number(end, source.sample.pixels);
            } else if (id == EDGE) {
                char *end = number(ui.text, source.sample.edge_patches);
                *end++ = '/';
                end = number(end, source.sample.x);
                *end++ = ',';
                number(end, source.sample.y);
            } else if (source.sample.meter.span[0]) {
                char *end = number(ui.text, source.sample.meter.span[0]);
                *end++ = '/';
                end = number(end, source.sample.meter.span[1]);
                *end++ = '/';
                number(end, source.sample.meter.span[2]);
            } else number(ui.text, source.sample.span_q12);
        }
        break;
    case STATUS:
        ui.flags = FX_UI_VISIBLE;
        if (progress_phase && !cropping) show_progress(&ui);
        else copy(ui.label, status(), sizeof(ui.label));
        break;
    case SAVE:
        if (busy() || !exportable()) {
            ui.flags = FX_UI_VISIBLE;
        } else if (card.result == NEG_CARD_SAVED || card.result == NEG_CARD_EXISTS) {
            copy(ui.text, card.filename, sizeof(ui.text));
        }
        break;
    case MGR_PAGE:
        ui.kind = FX_UI_PAGE;
        ui.parent = ROOT;
        break;
    case MGR_PICK:
        ui.parent = MGR_PAGE;
        lut_manager_choices(&manager, &ui);
        if (lut_manager_busy(&manager)) ui.flags = FX_UI_VISIBLE;
        break;
    case MGR_DELETE: {
        ui.parent = MGR_PAGE;
        const char *name = lut_manager_selection(&manager);
        if (!name) ui.flags = FX_UI_VISIBLE;
        if (capabilities & FX_UI_CAP_MODAL) {
            ui.kind = FX_UI_DIALOG;
            if (name) copy(ui.text, name, sizeof(ui.text));
        } else {
            ui.kind = FX_UI_CHOICE;
            ui.option_count = 2u;
            copy(ui.options[0], "取消", sizeof(ui.options[0]));
            copy(ui.options[1], "确认删除", sizeof(ui.options[1]));
            if (name) copy(ui.label, name, sizeof(ui.label));
        }
        break;
    }
    case MGR_STATUS:
        ui.parent = MGR_PAGE;
        ui.flags = FX_UI_VISIBLE;
        copy(ui.label, lut_manager_status(&manager), sizeof(ui.label));
        break;
    case PHOTOS: {
        ui.kind = FX_UI_CHOICE;
        copy(ui.options[0], "当前照片", sizeof(ui.options[0]));
        unsigned n = 1;
        if (first_photo) copy(ui.options[n++], "上一页", sizeof(ui.options[0]));
        unsigned count = photo_page_count();
        for (unsigned i = 0; i < count; ++i)
            photo_label(ui.options[n++], &source.recent[first_photo + i]);
        if (first_photo + count < source.recent_count) copy(ui.options[n++], "下一页", sizeof(ui.options[0]));
        ui.option_count = n;
        if (!source.recent_count || busy()) ui.flags = FX_UI_VISIBLE;
        break;
    }
    case TUNE:
    case CROP_PAGE:
        ui.kind = FX_UI_PAGE;
        ui.parent = ROOT;
        break;
    case EXPOSURE:
    case WARMTH:
    case TINT:
    case SATURATION: {
        static const char *const names[][5] = {
            {"-2", "-1", "标准", "+1", "+2"},
            {"更冷", "偏冷", "标准", "偏暖", "更暖"},
            {"偏绿 +2", "偏绿 +1", "标准", "品红 +1", "品红 +2"},
            {"-2", "-1", "标准", "+1", "+2"},
        };
        ui.parent = TUNE;
        ui.kind = FX_UI_CHOICE;
        ui.option_count = 5;
        ui.value = (uint32_t)(2 + tuning[id - EXPOSURE]);
        for (unsigned i = 0; i < 5u; ++i) copy(ui.options[i], names[id - EXPOSURE][i], sizeof(ui.options[i]));
        break;
    }
    case PREVIEW:
        ui.parent = TUNE;
        ui.kind = FX_UI_PAGE;
        if (!exportable() || scene_unavailable) ui.flags = FX_UI_VISIBLE;
        if (scene_unavailable) copy(ui.text, "当前无法显示", sizeof(ui.text));
        break;
    case CROP_MODE:
        ui.parent = CROP_PAGE;
        ui.kind = FX_UI_CHOICE;
        ui.option_count = 2;
        ui.value = crop_mode;
        copy(ui.options[0], "只保留画面", sizeof(ui.options[0]));
        copy(ui.options[1], "保留片边和齿孔", sizeof(ui.options[1]));
        break;
    case CROP_SAVE:
        ui.parent = CROP_PAGE;
        if (busy() || source.result != SOURCE_DONE || !source.sample.crop_edges) ui.flags = FX_UI_VISIBLE;
        if (saved_jpg[0]) copy(ui.text, saved_jpg, sizeof(ui.text));
        break;
    case CROP_STATUS:
        ui.parent = CROP_PAGE;
        ui.flags = FX_UI_VISIBLE;
        copy(ui.label, crop_status(), sizeof(ui.label));
        if (cropping && card.stage < IO_READ_VERIFY && source.jpeg.info.m_height > 0) {
            unsigned percent = source.jpeg.y * 100u / (unsigned)source.jpeg.info.m_height;
            char *end = number(ui.text, percent < 100u ? percent : 100u);
            *end++ = '%';
            *end = 0;
        } else if (saved_jpg[0]) {
            char *end = number(ui.text, crop.width);
            *end++ = 'x';
            number(end, crop.height);
        }
        break;
    case CLEAN_JPG:
        ui.parent = CROP_PAGE;
        ui.kind = FX_UI_DIALOG;
        ui.value = 1u;
        if (!cleanable || busy() || !(capabilities & FX_UI_CAP_MODAL)) ui.flags = FX_UI_VISIBLE;
        if (cleanable) {
            char label[32];
            photo_label(label, &source.selected);
            copy(ui.text, label, sizeof(ui.text));
        }
        break;
    case CROP_PREVIEW:
        ui.parent = CROP_PAGE;
        ui.kind = FX_UI_PAGE;
        if (source.result != SOURCE_DONE || !source.sample.crop_edges || scene_unavailable)
            ui.flags = FX_UI_VISIBLE;
        break;
    default: break;
    }
    return fx_sdk_ui(&client, api, &ui);
}

static void clear_photo_result(void)
{
    cleanable = cleaning = crop_seen = false;
    saved_jpg[0] = 0;
    save_started = false;
    card.result = NEG_CARD_IDLE;
}

static void choose_photo(unsigned option)
{
    if (!option) return;
    --option;
    if (first_photo && !option) {
        first_photo -= 5u;
        mark(PHOTOS);
        return;
    }
    if (first_photo) --option;
    unsigned n = photo_page_count();
    if (option == n && first_photo + n < source.recent_count) {
        first_photo += 5u;
        mark(PHOTOS);
    } else if (option < n) {
        clear_photo_result();
        neg_source_reopen(&source, source.recent[first_photo + option], 0, false);
        update_result();
    }
}

static void event(const FxServiceReply *reply)
{
    if (reply->bytes != sizeof(FxUiEvent) || busy()) {
        return;
    }
    FxUiEvent e;
    for (unsigned i = 0; i < sizeof(e); ++i) {
        ((uint8_t *)&e)[i] = reply->data[i];
    }
    if (e.control == PREVIEW || e.control == CROP_PREVIEW) {
        bool crop_view = e.control == CROP_PREVIEW && source.result == SOURCE_DONE && source.sample.crop_edges;
        if (e.event == FX_INPUT_FOCUS && (crop_view || (e.control == PREVIEW && exportable() && setup_cube()))) {
            scene_requested = true;
            scene_page = e.control;
            scene_row = 0;
        } else if (e.event == FX_INPUT_BLUR && scene_page == e.control) scene_requested = false;
        return;
    }
    if (e.control == PHOTOS && e.event == FX_INPUT_CHANGE && photos_revision && e.reserved == photos_revision) {
        choose_photo(e.value);
        return;
    }
    if (e.control >= EXPOSURE && e.control <= SATURATION && e.event == FX_INPUT_CHANGE && e.value < 5u) {
        tuning[e.control - EXPOSURE] = (int8_t)((int)e.value - 2);
        save_started = false;
        update_result();
        return;
    }
    if (e.control == CROP_MODE && e.event == FX_INPUT_CHANGE && e.value < 2u) {
        crop_mode = e.value;
        return;
    }
    if (e.control == CROP_SAVE && e.event == FX_INPUT_ACTIVATE && source.result == SOURCE_DONE) {
        clear_photo_result();
        crop_seen = true;
        if (neg_crop_prepare(&crop, &source.jpeg, crop_mode ? source.sample.strip : source.sample.picture)) {
            cropping = true;
            crop_started = false;
            neg_card_begin_photo(&card, (char)source.selected.drive, source.hash, &crop);
        } else card.result = NEG_CARD_ERROR;
        update_result();
        return;
    }
    if (e.control == CLEAN_JPG && e.event == FX_INPUT_ACCEPT && jpg_revision && e.reserved == jpg_revision &&
        cleanable && !source.selected.protected) {
        cleanable = false;
        cleaning = true;
        neg_source_reopen(&source, source.selected, 0, true);
        update_result();
        return;
    }
    if (e.control == MGR_PAGE && e.event == FX_INPUT_FOCUS) {
        if (manager.result == LUT_IDLE || manager_stale) {
            manager_stale = false;
            lut_manager_refresh(&manager);
            update_manager();
        }
        return;
    }
    if (e.control == MGR_PICK && e.event == FX_INPUT_CHANGE &&
        picker_revision && e.reserved == picker_revision) {
        lut_manager_pick(&manager, e.value);
        update_manager();
        return;
    }
    if (e.control == MGR_DELETE) {
        bool confirm = capabilities & FX_UI_CAP_MODAL ? e.event == FX_INPUT_ACCEPT :
                       e.event == FX_INPUT_CHANGE && e.value == 1u;
        if (confirm && delete_revision && e.reserved == delete_revision) {
            lut_manager_remove(&manager);
            update_manager();
        }
        return;
    }
    if (e.event == FX_INPUT_CHANGE && e.value < 3u) {
        if (e.control == SOURCE && e.value != source_choice) {
            source_choice = e.value;
            source.result = SOURCE_IDLE;
            source.selected.name[0] = 0;
            first_photo = source.recent_count = 0;
            clear_photo_result();
            update_result();
        } else if (e.control == PROFILE) {
            contrast = e.value;
            if (save_started) card.result = NEG_CARD_IDLE;
            save_started = false;
            update_result();
        }
    } else if (e.event == FX_INPUT_ACTIVATE && e.control == SCAN) {
        static const char drives[] = {0, 'A', 'B'};
        clear_photo_result();
        first_photo = 0;
        neg_source_begin(&source, drives[source_choice]);
        update_result();
    } else if (e.event == FX_INPUT_ACTIVATE && e.control == SAVE && exportable()) {
        if (setup_cube()) {
            save_started = true;
            neg_card_begin(&card, &cube.profile, 0);
            update_result();
        }
    }
}

static void consume(const FxServiceReply *reply)
{
    switch (pending) {
    case UI_INFO:
        if (reply->result != FX_BUSY) {
            queried = true;
            if (reply->result == FX_OK && reply->bytes == sizeof(FxUiInfo)) {
                FxUiInfo info;
                for (unsigned i = 0; i < sizeof(info); ++i) {
                    ((uint8_t *)&info)[i] = reply->data[i];
                }
                if (info.abi == 1u && info.bytes == sizeof(info)) capabilities = info.capabilities;
            }
        }
        break;
    case UI_PUT:
        if (reply->result != FX_BUSY) {
            unsigned id = next <= LAST ? next : writing;
            uint32_t revision = reply->result == FX_OK ? (uint32_t)reply->value[0] : 0;
            if (id == MGR_PICK) picker_revision = revision;
            if (id == MGR_DELETE) delete_revision = revision;
            if (id == PHOTOS) photos_revision = revision;
            if (id == CLEAN_JPG) jpg_revision = revision;
            if (next <= LAST) ++next;
            else dirty &= ~(UINT32_C(1) << writing);
        }
        break;
    case UI_INPUT:
        if (reply->result == FX_OK) event(reply);
        break;
    case SOURCE_IO_REQUEST:
        neg_source_reply(&source, reply);
        if (source.result != SOURCE_ACTIVE) {
            if (source.result == SOURCE_REMOVED) {
                neg_source_forget_selected(&source);
                if (first_photo && first_photo >= source.recent_count) first_photo -= 5u;
            }
            update_result();
        }
        break;
    case SAVE_IO_REQUEST:
        neg_card_reply(&card, reply);
        if (card.result != NEG_CARD_WRITING) {
            if (cropping) {
                cropping = false;
                if (source.result == SOURCE_ACTIVE) neg_source_abort(&source);
                if (card.result == NEG_CARD_SAVED && source.result == SOURCE_DONE) {
                    copy(saved_jpg, card.filename, sizeof(saved_jpg));
                    cleanable = !source.selected.protected;
                }
            } else if (card.result == NEG_CARD_SAVED) manager_stale = true;
            update_result();
        }
        break;
    case MGR_IO_REQUEST:
        lut_manager_reply(&manager, reply);
        if (!lut_manager_busy(&manager)) update_manager();
        break;
    case SCENE_OPEN:
        if (reply->result != FX_BUSY) {
            scene_binding = reply->result == FX_OK ? reply->value[0] : 0;
            scene_unavailable = !scene_binding;
        }
        break;
    case SCENE_QUERY:
        if (reply->result != FX_BUSY) {
            FxSceneInfo info = {0};
            if (reply->result == FX_OK && reply->bytes == sizeof(info)) {
                for (unsigned i = 0; i < sizeof(info); ++i) ((uint8_t *)&info)[i] = reply->data[i];
            }
            scene_queried = true;
            scene_supported = info.abi == FX_SCENE_ABI && (info.capabilities & FX_SCENE_CAP_IMAGE);
            scene_unavailable = !scene_supported;
        }
        break;
    case SCENE_DRAW:
        if (reply->result == FX_OK) {
            scene_visible = true;
            event(reply);
        } else if (reply->result != FX_BUSY) {
            scene_requested = false;
            scene_unavailable = reply->result != FX_STATE;
        }
        break;
    case SCENE_HIDE:
        if (reply->result != FX_BUSY) scene_visible = false;
        break;
    }
    if (scene_unavailable && scene_requested) {
        scene_requested = false;
        mark(PREVIEW);
        mark(CROP_PREVIEW);
    }
}

static FxResult submit_source(const FxServiceModule *api)
{
    neg_source_step(&source);
    pending = SOURCE_IO_REQUEST;
    return neg_source_submit(&source, &client, api);
}

static FxResult preview_step(const FxServiceModule *api)
{
    if (!scene_binding) {
        pending = SCENE_OPEN;
        return fx_sdk_open(&client, api, "camera.display.scene", 1u);
    }
    if (!scene_queried) {
        pending = SCENE_QUERY;
        return fx_sdk_platform(&client, api, FX_BIND_CALL, scene_binding, FX_SCENE_QUERY, 0, 0, 0);
    }
    const NegPreview *im = neg_source_preview();
    unsigned end = scene_row + 3u;
    if (end > im->height) end = im->height;
    for (; scene_row < end; ++scene_row) {
        for (unsigned x = 0; x < im->width; ++x) {
            unsigned i = scene_row * im->width + x;
            if (scene_page == CROP_PREVIEW) {
                for (unsigned c = 0; c < 3u; ++c) preview.rgba[4u * i + c] = im->rgb[3u * i + c];
            } else {
                uint16_t color[3];
                uint8_t input[3];
                for (unsigned c = 0; c < 3u; ++c) {
                    uint8_t code = im->rgb[3u * i + c];
                    input[c] = code < cube.profile.base[c] ? code : cube.profile.base[c];
                }
                neg_rgb(&cube, input, color);
                for (unsigned c = 0; c < 3u; ++c)
                    preview.rgba[4u * i + c] = (uint8_t)((color[c] * 255u + 5000u) / 10000u);
            }
            preview.rgba[4u * i + 3u] = 255;
        }
    }
    if (scene_row != im->height) {
        pending = UI_INPUT;
        return fx_sdk_events(&client, api);
    }
    preview.image = (FxSceneImage){im->width, im->height, 4u * im->width,
                                  FX_SCENE_RGBA8, sizeof(FxSceneImage), 0};
    unsigned height = 630u, width = height * im->width / im->height;
    if (width > 1024u) {
        width = 1024;
        height = width * im->height / im->width;
    }
    preview_commands[0] = fx_scene_clear(0);
    unsigned x = (1024u - width) / 2u, y = (682u - height) / 2u, count = 2;
    preview_commands[1] = fx_scene_image((uint16_t)x, (uint16_t)y, (uint16_t)width, height, 0);
    if (scene_page == CROP_PREVIEW) {
        const NegRect *b = crop_mode ? &source.sample.strip : &source.sample.picture;
        uint16_t left = (uint16_t)(x + width * b->left / im->width);
        uint16_t right = (uint16_t)(x + width * b->right / im->width - 2u);
        uint16_t top = (uint16_t)(y + height * b->top / im->height);
        uint16_t bottom = (uint16_t)(y + height * b->bottom / im->height - 2u);
        uint32_t cyan = UINT32_C(0x44ffee);
        preview_commands[count++] = fx_scene_rectangle(left, top, (uint16_t)(right - left + 2u), 2, cyan);
        preview_commands[count++] = fx_scene_rectangle(left, bottom, (uint16_t)(right - left + 2u), 2, cyan);
        preview_commands[count++] = fx_scene_rectangle(left, top, 2, (uint32_t)(bottom - top + 2), cyan);
        preview_commands[count++] = fx_scene_rectangle(right, top, 2, (uint32_t)(bottom - top + 2), cyan);
    }
    pending = SCENE_DRAW;
    return fx_sdk_scene_submit_images(&client, api, scene_binding, scene_page, 1024, 682, preview_commands,
                                      count, &preview, (uint32_t)sizeof(FxSceneImage) + 4u * im->width * im->height);
}

static FxResult submit(const FxServiceModule *api)
{
    if (!queried) {
        pending = UI_INFO;
        return fx_sdk_ui_query(&client, api, 0);
    }
    if (next <= LAST) {
        pending = UI_PUT;
        return put(api, next);
    }
    refresh_progress(api->time_ms);
    for (writing = STATUS; dirty && writing <= LAST; ++writing) {
        if (dirty & (UINT32_C(1) << writing)) {
            pending = UI_PUT;
            return put(api, writing);
        }
    }
    if (cropping && card.stage == IO_COPY && !card.size) {
        if (!crop_started) {
            crop_started = true;
            neg_source_reopen(&source, source.selected, &crop, false);
        }
        if (source.result != SOURCE_ACTIVE && source.result != SOURCE_DONE) neg_card_abort(&card);
        else if (crop.length >= NEG_CROP_FLUSH || source.result == SOURCE_DONE)
            neg_card_photo_chunk(&card, &crop, source.result == SOURCE_DONE && crop.complete);
        else return submit_source(api);
    }
    if (card.result == NEG_CARD_WRITING) {
        pending = SAVE_IO_REQUEST;
        return neg_card_submit(&card, &cube, &client, api);
    }
    if (source.result == SOURCE_ACTIVE) return submit_source(api);
    if (lut_manager_busy(&manager)) {
        pending = MGR_IO_REQUEST;
        return lut_manager_submit(&manager, &client, api);
    }
    if (!scene_requested && scene_visible && scene_binding) {
        pending = SCENE_HIDE;
        return fx_sdk_platform(&client, api, FX_BIND_CALL, scene_binding, FX_SCENE_HIDE, 0, 0, 0);
    }
    if (scene_requested && !scene_visible && !scene_unavailable) return preview_step(api);
    pending = UI_INPUT;
    return fx_sdk_events(&client, api);
}

int fenestra_module_entry(const FxModuleServices *base)
{
    if (!base || base->bytes != sizeof(FxServiceModule)) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (api->service_abi != FX_SERVICE_ABI || !api->exchange) return 2;
    if (client.pending) {
        FxServiceReply reply;
        FxResult result = fx_sdk_take(&client, api, &reply);
        if (result == FX_BUSY) return 0;
        if (result != FX_OK) return 3;
        consume(&reply);
    }
    FxResult result = submit(api);
    return result == FX_OK || result == FX_BUSY ? 0 : 4;
}

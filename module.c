#include "card.h"
#include "source.h"
#include "manage.h"

enum { ROOT = 1, DEBUG, SCAN, STATUS, INPUT, SOURCE, PROFILE, BASE, PATCHES, EDGE, DENSITY, SAVE, MGR_PAGE, MGR_PICK, MGR_DELETE, MGR_STATUS };
_Static_assert(MGR_STATUS <= FX_UI_CONTROLS, "inline menu capacity");
typedef enum { UI_INFO, UI_PUT, UI_INPUT, SOURCE_IO_REQUEST, SAVE_IO_REQUEST, MGR_IO_REQUEST } Pending;

static FxSdkClient client;
static NegSource source;
static NegCard card;
static NegCube cube;
static LutManager manager;
static bool manager_stale;
static Pending pending;
static uint32_t dirty, capabilities;
static uint32_t picker_revision, delete_revision;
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
           (source.sample.rail ||
            ((source.sample.quality == NEG_SAMPLE_STABLE || source.sample.quality == NEG_SAMPLE_ESTIMATED) &&
             source.sample.patches >= 8u));
}

static void progress(unsigned *phase, unsigned *value)
{
    *phase = PROGRESS_NONE;
    *value = 0;
    if (source.result == SOURCE_ACTIVE) {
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
        "LUT 管理", "选择目录", "删除所选 LUT", "",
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
        if (progress_phase) show_progress(&ui);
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
    default: break;
    }
    return fx_sdk_ui(&client, api, &ui);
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
            save_started = false;
            update_result();
        } else if (e.control == PROFILE) {
            contrast = e.value;
            if (save_started) card.result = NEG_CARD_IDLE;
            save_started = false;
            update_result();
        }
    } else if (e.event == FX_INPUT_ACTIVATE && e.control == SCAN) {
        static const char drives[] = {0, 'A', 'B'};
        save_started = false;
        card.result = NEG_CARD_IDLE;
        neg_source_begin(&source, drives[source_choice]);
        update_result();
    } else if (e.event == FX_INPUT_ACTIVATE && e.control == SAVE && exportable()) {
        NegProfile profile = {.mode = NEG_COLOR, .contrast = (uint8_t)contrast,
                              .span_q12 = source.sample.span_q12, .meter = source.sample.meter};
        for (unsigned c = 0; c < 3; ++c) {
            profile.base[c] = source.sample.base[c];
        }
        if (neg_cube_begin(&cube, &profile)) {
            save_started = true;
            neg_card_begin(&card, &profile, 0);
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
            unsigned id = next <= MGR_STATUS ? next : writing;
            uint32_t revision = reply->result == FX_OK ? (uint32_t)reply->value[0] : 0;
            if (id == MGR_PICK) picker_revision = revision;
            if (id == MGR_DELETE) delete_revision = revision;
            if (next <= MGR_STATUS) ++next;
            else dirty &= ~(UINT32_C(1) << writing);
        }
        break;
    case UI_INPUT:
        if (reply->result == FX_OK) event(reply);
        break;
    case SOURCE_IO_REQUEST:
        neg_source_reply(&source, reply);
        if (source.result != SOURCE_ACTIVE) update_result();
        break;
    case SAVE_IO_REQUEST:
        neg_card_reply(&card, reply);
        if (card.result != NEG_CARD_WRITING) {
            if (card.result == NEG_CARD_SAVED) manager_stale = true;
            update_result();
        }
        break;
    case MGR_IO_REQUEST:
        lut_manager_reply(&manager, reply);
        if (!lut_manager_busy(&manager)) update_manager();
        break;
    }
}

static FxResult submit(const FxServiceModule *api)
{
    if (!queried) {
        pending = UI_INFO;
        return fx_sdk_ui_query(&client, api, 0);
    }
    if (next <= MGR_STATUS) {
        pending = UI_PUT;
        return put(api, next);
    }
    refresh_progress(api->time_ms);
    for (writing = STATUS; dirty && writing <= MGR_STATUS; ++writing) {
        if (dirty & (UINT32_C(1) << writing)) {
            pending = UI_PUT;
            return put(api, writing);
        }
    }
    if (source.result == SOURCE_ACTIVE) {
        neg_source_step(&source);
        pending = SOURCE_IO_REQUEST;
        return neg_source_submit(&source, &client, api);
    }
    if (card.result == NEG_CARD_WRITING) {
        pending = SAVE_IO_REQUEST;
        return neg_card_submit(&card, &cube, &client, api);
    }
    if (lut_manager_busy(&manager)) {
        pending = MGR_IO_REQUEST;
        return lut_manager_submit(&manager, &client, api);
    }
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

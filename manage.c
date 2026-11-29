#include "manage.h"

enum { SLOTS, MEM, DIR_OPEN, DIR_NEXT, DIR_CLOSE };
enum { OUT = LUT_PATH, ENTRY = 128, ENTRY_BYTES = 0x220, BUFFER = ENTRY + ENTRY_BYTES + 32 };
enum { NO_SELECTION = LUT_ITEMS };

static const char *const bindings[] = {
    "slots.state", "core.memory", "camera.card.directory.open", "camera.card.directory.next",
    "camera.card.directory.close",
};

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

static int compare(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) {
        ++a;
        ++b;
    }
    return lower(*a) - lower(*b);
}

static char *append(char *dst, const char *src)
{
    while (*src) *dst++ = *src++;
    *dst = 0;
    return dst;
}

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool name_character(unsigned c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_';
}

static bool parse_name(const uint8_t *entry, bool category, char name[LUT_NAME])
{
    unsigned flags = entry[0x20e];
    if ((flags & 8u) || (bool)(flags & 16u) != category) return false;
    if (!category && !load32(entry + 0x218) && !load32(entry + 0x21c)) return false;
    bool long_name = entry[14] || entry[15];
    unsigned n = 0;
    for (; n < (long_name ? LUT_NAME - 1u : 12u); ++n) {
        unsigned c = long_name ? entry[14u + 2u * n] | (unsigned)entry[15u + 2u * n] << 8 : entry[n];
        if (!c) break;
        if (!name_character(c) && (category || c != '.')) return false;
        name[n] = (char)c;
    }
    unsigned tail = long_name ? entry[14u + 2u * n] | (unsigned)entry[15u + 2u * n] << 8 : entry[n];
    if (tail || !n) return false;
    name[n] = 0;
    if (category) return n <= 26u;
    if (n < 6u || compare(name + n - 5u, ".cube")) return false;
    for (unsigned i = 0; i < n - 5u; ++i)
        if (!name_character((unsigned char)name[i])) return false;
    return true;
}

static bool add(LutManager *m, const char *name)
{
    unsigned start = m->view == LUT_LIBRARY ? 1u : 0u;
    unsigned i = start;
    while (i < m->count && compare(m->items[i], name) < 0) ++i;
    if (i < m->count && !compare(m->items[i], name)) return true;
    if (m->count == LUT_ITEMS) return false;
    for (unsigned j = m->count; j > i; --j) append(m->items[j], m->items[j - 1u]);
    append(m->items[i], name);
    ++m->count;
    return true;
}

bool lut_manager_busy(const LutManager *m)
{
    return m->result == LUT_SCANNING || m->result == LUT_DELETING;
}

const char *lut_manager_status(const LutManager *m)
{
    switch (m->result) {
    case LUT_IDLE: return "选择文件或目录";
    case LUT_SCANNING: return "正在读取 LUT 目录";
    case LUT_READY: return m->count ? "先选文件，再删除" : "此目录没有 LUT";
    case LUT_DELETING: return "正在删除所选 LUT";
    case LUT_DELETED: return "LUT 已删除";
    case LUT_ACTIVE: return "先在选择 LUT 中选无LUT";
    case LUT_SLOT_CHANGED: return "卡槽已切换，请刷新";
    case LUT_LIMIT: return "目录项目太多，未列全";
    default: return "读取或删除失败，请刷新";
    }
}

const char *lut_manager_selection(const LutManager *m)
{
    return m->view != LUT_LIBRARY && m->selected < m->count && !lut_manager_busy(m) &&
           m->result != LUT_SLOT_CHANGED && m->result != LUT_IO_ERROR ? m->items[m->selected] : 0;
}

static void start_scan(LutManager *m, LutResult completion)
{
    m->count = m->first = m->entries = m->retries = m->bind = 0;
    m->selected = NO_SELECTION;
    m->fd = -1;
    m->result = LUT_SCANNING;
    m->after_close = LUT_READY;
    m->after_scan = completion;
    m->stage = LUT_BIND;
    if (m->view == LUT_LIBRARY) {
        append(m->items[0], "根目录 LUT");
        m->count = 1;
    }
    while (m->bind < sizeof(bindings) / sizeof(bindings[0]) && m->handles[m->bind]) ++m->bind;
    if (m->bind == sizeof(bindings) / sizeof(bindings[0]))
        m->stage = m->memory ? LUT_DRIVE : LUT_BUFFER;
}

void lut_manager_refresh(LutManager *m)
{
    if (!lut_manager_busy(m)) start_scan(m, LUT_READY);
}

static unsigned page_count(const LutManager *m)
{
    unsigned left = m->count - m->first;
    return left < LUT_PAGE ? left : LUT_PAGE;
}

void lut_manager_choices(const LutManager *m, FxUiControl *row)
{
    row->kind = FX_UI_CHOICE;
    char *label = row->label;
    if (m->drive) {
        *label++ = m->drive;
        *label++ = ' ';
    }
    append(label, m->view == LUT_CATEGORY ? m->category :
                  m->view == LUT_FLAT ? "根目录 LUT" : "选择目录");
    unsigned n = 0;
    append(row->options[n++], m->view == LUT_LIBRARY ? "刷新列表" : "返回目录");
    if (m->first) append(row->options[n++], "上一页");
    unsigned count = page_count(m);
    for (unsigned i = 0; i < count; ++i) {
        if (m->first + i == m->selected) row->value = n;
        append(row->options[n++], m->items[m->first + i]);
    }
    if (m->first + count < m->count) append(row->options[n++], "下一页");
    row->option_count = n;
}

void lut_manager_pick(LutManager *m, unsigned choice)
{
    if (lut_manager_busy(m)) return;
    if (!choice) {
        m->view = LUT_LIBRARY;
        start_scan(m, LUT_READY);
        return;
    }
    --choice;
    if (m->first && !choice) {
        m->first -= LUT_PAGE;
        m->selected = NO_SELECTION;
        return;
    }
    if (m->first) --choice;
    unsigned count = page_count(m);
    if (choice == count && m->first + count < m->count) {
        m->first += LUT_PAGE;
        m->selected = NO_SELECTION;
    } else if (choice < count) {
        unsigned i = m->first + choice;
        if (m->view == LUT_LIBRARY) {
            m->view = i ? LUT_CATEGORY : LUT_FLAT;
            if (i) append(m->category, m->items[i]);
            start_scan(m, LUT_READY);
        } else {
            m->selected = i;
            m->result = LUT_READY;
        }
    }
}

void lut_manager_remove(LutManager *m)
{
    const char *name = lut_manager_selection(m);
    if (!name) return;
    char *out = m->delete_relative;
    if (m->view == LUT_CATEGORY) {
        out = append(out, "LUTS\\");
        out = append(out, m->category);
        *out++ = '\\';
    }
    append(out, name);
    m->result = LUT_DELETING;
    m->retries = 0;
    m->stage = m->remove ? LUT_DELETE_PATH : LUT_DECLARE_REMOVE;
}

static FxResult put_path(LutManager *m, FxSdkClient *client, const FxServiceModule *api, bool deleting)
{
    struct {
        FxMemoryRequest memory;
        char path[LUT_PATH];
        uint8_t sentinel[4];
        uint8_t padding[4];
    } packet = {.memory = {.handle = m->memory, .offset = 0, .bytes = LUT_PATH + 8u},
                .path = "A:\\FENESTRA", .sentinel = {255, 255, 255, 255}};
    packet.path[0] = m->drive;
    if (deleting) {
        append(append(packet.path + 11u, "\\"), m->delete_relative);
    } else if (m->view != LUT_FLAT) {
        char *end = append(packet.path + 11u, "\\LUTS");
        if (m->view == LUT_CATEGORY) append(append(end, "\\"), m->category);
    }
    return fx_sdk_platform(client, api, FX_BIND_CALL, m->handles[MEM], FX_MEMORY_WRITE, 0,
                           &packet, sizeof(packet));
}

static FxResult get(LutManager *m, FxSdkClient *client, const FxServiceModule *api,
                    uint32_t offset, uint32_t bytes)
{
    FxMemoryRequest q = {.handle = m->memory, .offset = offset, .bytes = bytes};
    return fx_sdk_platform(client, api, FX_BIND_CALL, m->handles[MEM], FX_MEMORY_READ, 0, &q, sizeof(q));
}

FxResult lut_manager_submit(LutManager *m, FxSdkClient *client, const FxServiceModule *api)
{
    uint64_t ptr = m->native, fd = (uint32_t)m->fd;
    switch (m->stage) {
    case LUT_BIND: return fx_sdk_open(client, api, bindings[m->bind], 1u);
    case LUT_BUFFER: return fx_sdk_memory_allocate(client, api, m->handles[MEM], BUFFER, 1u);
    case LUT_DRIVE:
    case LUT_DELETE_STATE: return neg_lut_state(client, api, m->handles[SLOTS]);
    case LUT_DIR_PATH: return put_path(m, client, api, false);
    case LUT_DELETE_PATH: return put_path(m, client, api, true);
    case LUT_DIR_OPEN: return neg_native_call(client, api, m->handles[DIR_OPEN], ptr, ptr + OUT, 0, 0);
    case LUT_DIR_FD: return get(m, client, api, OUT, 4);
    case LUT_DIR_NEXT: return neg_native_call(client, api, m->handles[DIR_NEXT], fd, ptr + ENTRY, 0, 0);
    case LUT_DIR_ENTRY: return get(m, client, api, ENTRY, ENTRY_BYTES);
    case LUT_DIR_CLOSE: return neg_native_call(client, api, m->handles[DIR_CLOSE], fd, 0, 0, 0);
    case LUT_DECLARE_REMOVE: return neg_storage_declare(client, api, true);
    case LUT_BIND_REMOVE: return fx_sdk_open(client, api, NEG_FS_REMOVE, 1u);
    case LUT_DELETE_CALL: return neg_native_call(client, api, m->remove, ptr, 0, 0, 0);
    }
    return FX_ARGUMENT;
}

static void failure(LutManager *m)
{
    if (m->fd >= 0 && m->stage != LUT_DIR_CLOSE) {
        m->after_close = LUT_IO_ERROR;
        m->stage = LUT_DIR_CLOSE;
    } else {
        m->fd = -1;
        m->result = LUT_IO_ERROR;
    }
}

void lut_manager_reply(LutManager *m, const FxServiceReply *reply)
{
    if (reply->result == FX_BUSY && ++m->retries < 120u) return;
    m->retries = 0;
    if (m->stage == LUT_DECLARE_REMOVE && reply->result == FX_STATE) {
        m->stage = LUT_BIND_REMOVE;
        return;
    }
    if (reply->result != FX_OK) {
        failure(m);
        return;
    }
    uint32_t value = (uint32_t)reply->value[0];
    switch (m->stage) {
    case LUT_BIND:
        m->handles[m->bind] = reply->value[0];
        if (!m->handles[m->bind]) failure(m);
        else if (++m->bind == sizeof(bindings) / sizeof(bindings[0])) m->stage = LUT_BUFFER;
        break;
    case LUT_BUFFER:
        if (!reply->value[0] || !reply->value[1]) failure(m);
        else {
            m->memory = reply->value[0];
            m->native = reply->value[1];
            m->stage = LUT_DRIVE;
        }
        break;
    case LUT_DRIVE: {
        char drive = neg_lut_drive(reply);
        if (!drive) failure(m);
        else if (m->view != LUT_LIBRARY && m->drive && drive != m->drive) {
            m->result = LUT_SLOT_CHANGED;
        } else {
            m->drive = drive;
            m->stage = LUT_DIR_PATH;
        }
        break;
    }
    case LUT_DIR_PATH: m->stage = LUT_DIR_OPEN; break;
    case LUT_DIR_OPEN:
        if (!value) m->stage = LUT_DIR_FD;
        else if (value == UINT32_C(0x80000010)) m->result = m->after_scan;
        else failure(m);
        break;
    case LUT_DIR_FD:
        if (reply->bytes != 4u || (int32_t)load32(reply->data) < 0) failure(m);
        else {
            m->fd = (int32_t)load32(reply->data);
            m->stage = LUT_DIR_NEXT;
        }
        break;
    case LUT_DIR_NEXT:
        if (value == UINT32_C(0x80000030)) m->stage = LUT_DIR_CLOSE;
        else if (value || ++m->entries > 12000u) failure(m);
        else m->stage = LUT_DIR_ENTRY;
        break;
    case LUT_DIR_ENTRY: {
        char name[LUT_NAME];
        if (reply->bytes != ENTRY_BYTES) failure(m);
        else if (parse_name(reply->data, m->view == LUT_LIBRARY, name) && !add(m, name)) {
            m->after_close = LUT_LIMIT;
            m->stage = LUT_DIR_CLOSE;
        } else m->stage = LUT_DIR_NEXT;
        break;
    }
    case LUT_DIR_CLOSE:
        m->fd = -1;
        m->result = value ? LUT_IO_ERROR : m->after_close == LUT_READY ? m->after_scan : m->after_close;
        break;
    case LUT_DECLARE_REMOVE: m->stage = LUT_BIND_REMOVE; break;
    case LUT_BIND_REMOVE:
        m->remove = reply->value[0];
        if (!m->remove) failure(m);
        else m->stage = LUT_DELETE_PATH;
        break;
    case LUT_DELETE_PATH: m->stage = LUT_DELETE_STATE; break;
    case LUT_DELETE_STATE: {
        char drive = neg_lut_drive(reply);
        if (!drive || reply->data[167]) failure(m);
        else if (drive != m->drive) m->result = LUT_SLOT_CHANGED;
        else {
            const char *active = (const char *)reply->data + 104u;
            unsigned phase = load32(reply->data + 20u);
            if ((phase >= 1u && phase <= 3u) || phase == 11u ||
                (reply->data[16] && !active[0]) || !compare(active, m->delete_relative))
                m->result = LUT_ACTIVE;
            else m->stage = LUT_DELETE_CALL;
        }
        break;
    }
    case LUT_DELETE_CALL:
        if (value && value != UINT32_C(0x80000010)) failure(m);
        else start_scan(m, LUT_DELETED);
        break;
    }
}

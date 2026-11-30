#include "source.h"
#include "storage.h"
#include "crop.h"

enum { MEM, DIR_OPEN, DIR_NEXT, DIR_CLOSE, FILE_OPEN, FILE_READ, FILE_CLOSE };
enum { PATH = 0, OUT = 64, DATA = 128, DIR_BYTES = 0x220, DIR_LIMIT = 12000 };

static const char *const bindings[SRC_BINDINGS] = {
    "core.memory", "camera.card.directory.open", "camera.card.directory.next",
    "camera.card.directory.close", "camera.card.open", "camera.card.read", "camera.card.close",
};
static NegPreview image;
const NegPreview *neg_source_preview(void) { return &image; }
static bool later(const NegPhoto *a, const NegPhoto *b);

static uint32_t word(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static char upper(char ch)
{
    return ch >= 'a' && ch <= 'z' ? (char)(ch - ('a' - 'A')) : ch;
}

static unsigned length(const char *s)
{
    unsigned n = 0;
    while (s[n]) ++n;
    return n;
}

static void copy(char *to, const char *from)
{
    while ((*to++ = *from++)) {}
}

static int compare(const char *a, const char *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

void neg_source_forget_selected(NegSource *s)
{
    const NegPhoto *selected = &s->selected;
    for (unsigned i = 0; i < s->recent_count; ++i) {
        const NegPhoto *p = &s->recent[i];
        if (p->drive != selected->drive || compare(p->folder, selected->folder) ||
            compare(p->name, selected->name)) continue;
        --s->recent_count;
        for (; i < s->recent_count; ++i) s->recent[i] = s->recent[i + 1u];
        break;
    }
}

static bool entry_name(const uint8_t *entry, char name[SRC_NAME])
{
    for (unsigned i = 0; i < SRC_NAME; ++i) {
        unsigned ch = entry[i];
        if (entry[14] || entry[15]) {
            ch = entry[14u + 2u * i] | (unsigned)entry[15u + 2u * i] << 8;
        }
        if (!ch) {
            name[i] = 0;
            return i != 0;
        }
        if (i + 1u == SRC_NAME || !((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= 'a' && ch <= 'z') || ch == '_' || ch == '.')) return false;
        name[i] = (char)ch;
    }
    return false;
}

static unsigned number(const char *s, unsigned digits)
{
    unsigned n = 0;
    for (unsigned i = 0; i < digits; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        n = n * 10u + (unsigned)(s[i] - '0');
    }
    return n;
}

static void consider(NegSource *s, const uint8_t *entry)
{
    unsigned flags = entry[0x20eu];
    bool folder = s->phase == SOURCE_FOLDERS;
    if ((flags & 8u) || ((flags & 16u) != (folder ? 16u : 0u))) return;
    char name[SRC_NAME] = {0};
    if (!entry_name(entry, name)) return;
    unsigned n = length(name);
    if (folder) {
        if (n >= 4u && number(name, 3u) >= 100u && s->folder_count < SRC_FOLDERS)
            copy(s->folders[s->folder_count++], name);
        return;
    }
    if (n < 5u || name[n - 4u] != '.' || upper(name[n - 3u]) != 'J' ||
        upper(name[n - 2u]) != 'P' || upper(name[n - 1u]) != 'G' ||
        (!word(entry + 0x218u) && !word(entry + 0x21cu))) return;
    unsigned file_number = n >= 8u ? number(name + n - 8u, 4u) : 0u;
    NegPhoto *p = &s->current;
    NegPhoto photo = *p;
    photo.number = file_number;
    photo.protected = (flags & 1u) != 0;
    copy(photo.name, name);
    unsigned i = s->recent_count;
    while (i && later(&photo, &s->recent[i - 1u])) {
        if (i < SRC_RECENT) s->recent[i] = s->recent[i - 1u];
        --i;
    }
    if (i < SRC_RECENT) {
        s->recent[i] = photo;
        s->recent_count += s->recent_count < SRC_RECENT;
    }
    if (!p->name[0] || file_number > p->number ||
        (file_number == p->number && compare(name, p->name) > 0)) {
        *p = photo;
    }
}

static void reader_reset(NegSource *s)
{
    s->loaded = s->read_bytes = 0;
    s->final = s->draining = false;
    s->hash = UINT64_C(14695981039346656037);
    neg_jpeg_reset(&s->jpeg);
}

static void begin_slot(NegSource *s, char slot)
{
    s->drive = (uint8_t)slot;
    s->folder_count = s->folder_next = s->scanned_entries = 0;
    s->phase = SOURCE_FOLDERS;
    s->stage = SRC_PATH;
}

static void next_binding(NegSource *s)
{
    while (s->bind < SRC_BINDINGS && s->binding[s->bind]) ++s->bind;
    if (s->bind < SRC_BINDINGS) s->stage = SRC_BIND;
    else if (!s->memory) s->stage = SRC_ALLOC;
    else begin_slot(s, (char)s->drive);
}

void neg_source_begin(NegSource *s, char drive)
{
    s->result = SOURCE_ACTIVE;
    s->drive = (uint8_t)(drive ? drive : 'A');
    s->fd = -1;
    s->automatic = !drive;
    s->io_error = s->verify_only = false;
    s->recent_count = 0;
    s->selected = (NegPhoto){0};
    s->sample = (NegSample){0};
    s->bind = s->attempts = 0;
    next_binding(s);
}

void neg_source_reopen(NegSource *s, NegPhoto photo, NegCrop *crop, bool verify_only)
{
    s->current = s->selected = photo;
    s->drive = photo.drive;
    s->fd = -1;
    s->phase = SOURCE_DECODE;
    s->result = SOURCE_ACTIVE;
    s->stage = SRC_PATH;
    s->verify_only = verify_only;
    s->attempts = 0;
    s->expected_hash = s->hash;
    reader_reset(s);
    s->jpeg.crop = crop;
    s->draining = verify_only;
    if (!crop && !verify_only) s->sample = (NegSample){0};
}

void neg_source_abort(NegSource *s)
{
    if (s->fd >= 0) {
        s->terminal = SOURCE_IO;
        s->stage = SRC_CLOSE;
    } else s->result = SOURCE_IO;
}

static FxResult invoke(NegSource *s, FxSdkClient *client, const FxServiceModule *api,
                        unsigned slot, uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    const uint64_t args[8] = {a, b, c, d};
    return fx_sdk_platform(client, api, FX_BIND_CALL, s->binding[slot], 0, 0, args, sizeof(args));
}

static FxResult get(NegSource *s, FxSdkClient *client, const FxServiceModule *api,
                    uint32_t offset, uint32_t bytes)
{
    FxMemoryRequest request = {.handle = s->memory, .offset = offset, .bytes = bytes};
    return fx_sdk_platform(client, api, FX_BIND_CALL, s->binding[MEM], FX_MEMORY_READ,
                           0, &request, sizeof(request));
}

static FxResult prepare(NegSource *s, FxSdkClient *client, const FxServiceModule *api)
{
    struct {
        FxMemoryRequest request;
        char path[64];
        uint8_t initial[8];
    } packet = {.request = {.handle = s->memory, .bytes = 72u, .offset = PATH},
                .path = "A:\\DCIM", .initial = {255, 255, 255, 255, 255, 255, 255, 255}};
    packet.path[0] = (char)s->drive;
    if (s->phase != SOURCE_FOLDERS) {
        packet.path[7] = '\\';
        copy(packet.path + 8u, s->current.folder);
    }
    if (s->phase >= SOURCE_CANDIDATE) {
        unsigned i = length(packet.path);
        packet.path[i] = '\\';
        copy(packet.path + i + 1u, s->current.name);
    }
    return fx_sdk_platform(client, api, FX_BIND_CALL, s->binding[MEM], FX_MEMORY_WRITE,
                           0, &packet, sizeof(packet));
}

FxResult neg_source_submit(NegSource *s, FxSdkClient *client, const FxServiceModule *api)
{
    const uint64_t fd = (uint32_t)s->fd, native = s->native;
    switch (s->stage) {
    case SRC_BIND: return fx_sdk_open(client, api, bindings[s->bind], 1u);
    case SRC_ALLOC: return fx_sdk_memory_allocate(client, api, s->binding[MEM], DATA + SRC_BLOCK, 1u);
    case SRC_PATH: return prepare(s, client, api);
    case SRC_DIR_OPEN: return invoke(s, client, api, DIR_OPEN, native + PATH, native + OUT, 0, 0);
    case SRC_DIR_FD:
    case SRC_COUNT: return get(s, client, api, OUT, 4);
    case SRC_NEXT: return invoke(s, client, api, DIR_NEXT, fd, native + DATA, 0, 0);
    case SRC_ENTRY: return get(s, client, api, DATA, DIR_BYTES);
    case SRC_DIR_CLOSE: return invoke(s, client, api, DIR_CLOSE, fd, 0, 0, 0);
    case SRC_OPEN: return invoke(s, client, api, FILE_OPEN, native + PATH, 0, 0, 0);
    case SRC_READ:
        s->requested = SRC_BUFFER - s->loaded;
        if (s->requested > SRC_BLOCK) s->requested = SRC_BLOCK;
        return invoke(s, client, api, FILE_READ, fd, native + DATA, s->requested, native + OUT);
    case SRC_COPY: return fx_sdk_memory_module(client, api, s->binding[MEM], s->memory,
                           DATA, s->input + s->loaded, s->actual, 1u);
    case SRC_CLOSE: return invoke(s, client, api, FILE_CLOSE, fd, 0, 0, 0);
    case SRC_DECLARE_REMOVE: return neg_storage_declare(client, api, true);
    case SRC_BIND_REMOVE: return fx_sdk_open(client, api, NEG_FS_REMOVE, 1u);
    case SRC_REMOVE: return neg_native_call(client, api, s->remove, native + PATH, 0, 0, 0);
    case SRC_PROCESS:
    case SRC_SAMPLE: return FX_OK;
    }
    return FX_ARGUMENT;
}

static bool later(const NegPhoto *a, const NegPhoto *b)
{
    if (!b->name[0]) return true;
    if (a->time && b->time && a->time != b->time) return a->time > b->time;
    if (a->folder_number != b->folder_number) return a->folder_number > b->folder_number;
    if (a->number != b->number) return a->number > b->number;
    if (a->drive != b->drive) return a->drive < b->drive;
    return compare(a->name, b->name) > 0;
}

static void end_slot(NegSource *s)
{
    if (s->automatic && s->drive == 'A') {
        begin_slot(s, 'B');
    } else if (s->selected.name[0]) {
        s->current = s->selected;
        s->drive = s->current.drive;
        s->phase = SOURCE_DECODE;
        s->stage = SRC_PATH;
        reader_reset(s);
    } else {
        s->result = s->io_error ? SOURCE_IO : SOURCE_NO_PHOTO;
    }
}

static void next_folder(NegSource *s)
{
    if (s->folder_next == s->folder_count) {
        end_slot(s);
        return;
    }
    s->phase = SOURCE_FILES;
    s->stage = SRC_PATH;
    s->current = (NegPhoto){.drive = s->drive};
    copy(s->current.folder, s->folders[s->folder_next++]);
    s->current.folder_number = number(s->current.folder, 3u);
}

static void finish_file(NegSource *s, SourceResult result)
{
    if (s->phase == SOURCE_DECODE) {
        if ((s->jpeg.crop || s->verify_only) && result == SOURCE_DONE && s->hash != s->expected_hash) {
            s->result = SOURCE_CHANGED;
        } else if (s->verify_only && result == SOURCE_DONE) {
            s->stage = s->remove ? SRC_REMOVE : SRC_DECLARE_REMOVE;
        } else s->result = result;
    } else {
        s->current.time = s->jpeg.time;
        /* Even a damaged newest JPG remains the newest. Report its error
         * when reopened instead of silently calibrating from an old shot. */
        if (later(&s->current, &s->selected)) s->selected = s->current;
        next_folder(s);
    }
}

static void error(NegSource *s)
{
    if (s->stage == SRC_BIND || s->stage == SRC_ALLOC) {
        s->result = SOURCE_IO;
    } else if (s->phase >= SOURCE_CANDIDATE) {
        if (s->fd >= 0 && s->stage != SRC_CLOSE) {
            s->terminal = SOURCE_IO;
            s->stage = SRC_CLOSE;
        } else {
            s->fd = -1;
            finish_file(s, SOURCE_IO);
        }
    } else {
        s->io_error = true;
        if (s->fd >= 0 && s->stage != SRC_DIR_CLOSE) {
            s->terminal = SOURCE_IO;
            s->stage = SRC_DIR_CLOSE;
        } else {
            s->fd = -1;
            if (s->phase == SOURCE_FOLDERS) end_slot(s);
            else next_folder(s);
        }
    }
}

static void refill(NegSource *s)
{
    if (s->final || (!s->jpeg.position && s->loaded == SRC_BUFFER)) {
        s->terminal = SOURCE_BAD_JPEG;
        s->stage = SRC_CLOSE;
        return;
    }
    size_t keep = s->jpeg.position;
    if (s->jpeg.scan && keep) --keep;
    for (size_t i = keep; i < s->loaded; ++i) s->input[i - keep] = s->input[i];
    s->loaded -= (uint32_t)keep;
    s->jpeg.position -= keep;
    s->stage = SRC_READ;
}

void neg_source_step(NegSource *s)
{
    if (s->stage == SRC_SAMPLE) {
        s->sample = neg_sample(&image);
        s->terminal = SOURCE_DONE;
        s->stage = SRC_CLOSE;
        return;
    }
    if (s->stage != SRC_PROCESS) return;
    if (!s->jpeg.scan) {
        NegJpegResult result = neg_jpeg_header(&s->jpeg, s->input, s->loaded);
        if (result == JPEG_MORE) {
            refill(s);
            return;
        }
        if (result != JPEG_READY || s->phase == SOURCE_CANDIDATE) {
            s->terminal = result == JPEG_FORMAT ? SOURCE_FORMAT :
                           result == JPEG_READY ? SOURCE_DONE : SOURCE_BAD_JPEG;
            s->stage = SRC_CLOSE;
            return;
        }
    }
    NegJpegResult result = neg_jpeg_step(&s->jpeg, s->input, s->loaded, s->final, &image);
    if (result == JPEG_MORE) {
        refill(s);
    } else if (result != JPEG_PAUSE) {
        if (result == JPEG_READY) {
            s->draining = true;
            s->loaded = 0;
            s->stage = s->final ? (s->jpeg.crop ? SRC_CLOSE : SRC_SAMPLE) : SRC_READ;
            s->terminal = SOURCE_DONE;
        } else {
            s->terminal = result == JPEG_FORMAT ? SOURCE_FORMAT : SOURCE_BAD_JPEG;
            s->stage = SRC_CLOSE;
        }
    }
}

void neg_source_reply(NegSource *s, const FxServiceReply *reply)
{
    if (reply->result == FX_BUSY && ++s->attempts < 120u) return;
    s->attempts = 0;
    if (s->stage == SRC_DECLARE_REMOVE && reply->result == FX_STATE) {
        s->stage = SRC_BIND_REMOVE;
        return;
    }
    if (reply->result != FX_OK) {
        error(s);
        return;
    }
    uint32_t value = (uint32_t)reply->value[0];
    switch (s->stage) {
    case SRC_BIND:
        s->binding[s->bind] = reply->value[0];
        if (!s->binding[s->bind]) error(s);
        else next_binding(s);
        break;
    case SRC_ALLOC:
        s->memory = reply->value[0];
        s->native = reply->value[1];
        if (!s->memory || !s->native) {
            s->memory = 0;
            error(s);
        } else begin_slot(s, (char)s->drive);
        break;
    case SRC_PATH: s->stage = s->phase < SOURCE_CANDIDATE ? SRC_DIR_OPEN : SRC_OPEN; break;
    case SRC_DIR_OPEN:
        if (!value) s->stage = SRC_DIR_FD;
        else if (value == UINT32_C(0x80000010)) {
            if (s->phase == SOURCE_FOLDERS) end_slot(s);
            else next_folder(s);
        } else error(s);
        break;
    case SRC_DIR_FD:
        if (reply->bytes != 4u || (int32_t)word(reply->data) < 0) error(s);
        else {
            s->fd = (int32_t)word(reply->data);
            s->entries = 0;
            s->terminal = SOURCE_DONE;
            s->stage = SRC_NEXT;
        }
        break;
    case SRC_NEXT:
        if (value == UINT32_C(0x80000030)) s->stage = SRC_DIR_CLOSE;
        else if (value || ++s->entries > DIR_LIMIT) error(s);
        else {
            ++s->scanned_entries;
            s->stage = SRC_ENTRY;
        }
        break;
    case SRC_ENTRY:
        if (reply->bytes != DIR_BYTES) error(s);
        else {
            consider(s, reply->data);
            s->stage = SRC_NEXT;
        }
        break;
    case SRC_DIR_CLOSE:
        s->fd = -1;
        if (value) error(s);
        else if (s->phase == SOURCE_FILES && s->current.name[0] && s->terminal == SOURCE_DONE) {
            s->phase = SOURCE_CANDIDATE;
            s->stage = SRC_PATH;
            reader_reset(s);
        } else next_folder(s);
        break;
    case SRC_OPEN:
        if ((int32_t)value < 0 || value == 0x7fff0000u) error(s);
        else {
            s->fd = (int32_t)value;
            s->stage = SRC_READ;
        }
        break;
    case SRC_READ:
        if (value) error(s);
        else s->stage = SRC_COUNT;
        break;
    case SRC_COUNT:
        if (reply->bytes != 4u || word(reply->data) > s->requested) error(s);
        else if (!(s->actual = word(reply->data))) {
            s->final = true;
            s->stage = s->draining ? (s->verify_only || s->jpeg.crop ? SRC_CLOSE : SRC_SAMPLE) : SRC_PROCESS;
            if (s->draining) s->terminal = SOURCE_DONE;
        } else s->stage = SRC_COPY;
        break;
    case SRC_COPY:
        if (value != s->actual) error(s);
        else {
            if (s->phase == SOURCE_DECODE) {
                for (unsigned i = 0; i < s->actual; ++i) {
                    s->hash ^= s->input[s->loaded + i];
                    s->hash *= UINT64_C(1099511628211);
                }
            }
            s->loaded += s->actual;
            s->read_bytes += s->actual;
            if (s->draining) {
                s->loaded = 0;
                s->stage = SRC_READ;
            } else s->stage = SRC_PROCESS;
        }
        break;
    case SRC_CLOSE:
        s->fd = -1;
        finish_file(s, value ? SOURCE_IO : s->terminal);
        break;
    case SRC_DECLARE_REMOVE: s->stage = SRC_BIND_REMOVE; break;
    case SRC_BIND_REMOVE:
        s->remove = reply->value[0];
        if (s->remove) s->stage = SRC_REMOVE;
        else s->result = SOURCE_IO;
        break;
    case SRC_REMOVE: s->result = value ? SOURCE_IO : SOURCE_REMOVED; break;
    case SRC_PROCESS:
    case SRC_SAMPLE: break;
    }
}

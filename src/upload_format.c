#include "upload_format.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

struct writer {
    char *dst;
    size_t len, capacity;
};

static void append(struct writer *w, const char *data, size_t n)
{
    if (w->len > w->capacity || n > w->capacity - w->len) {
        w->len = SIZE_MAX;
        return;
    }
    if (w->dst)
        memcpy(w->dst + w->len, data, n);
    w->len += n;
}

#define LITERAL(w, text) append(w, text, sizeof(text) - 1)

/* Input is NUL-terminated. Validate one non-ASCII scalar without reading
 * past an incomplete sequence, excluding overlong encodings and surrogates. */
static size_t utf8_width(const unsigned char *p)
{
    if (*p < 0xc2 || *p > 0xf4)
        return 0;
    size_t n = *p < 0xe0 ? 2 : (*p < 0xf0 ? 3 : 4);
    for (size_t i = 1; i < n; i++)
        if ((p[i] & 0xc0) != 0x80)
            return 0;
    if ((*p == 0xe0 && p[1] < 0xa0) || (*p == 0xed && p[1] > 0x9f) ||
        (*p == 0xf0 && p[1] < 0x90) || (*p == 0xf4 && p[1] > 0x8f))
        return 0;
    return n;
}

static void write_name(struct writer *w, const char *name, int json)
{
    static const char hex[] = "0123456789ABCDEF";
    const unsigned char *p = (const unsigned char *)name;
    while (*p) {
        unsigned char c = *p;
        if (c >= 0x80) {
            size_t n = utf8_width(p);
            if (!n) {
                LITERAL(w, "\xef\xbf\xbd");
                p++;
            } else {
                append(w, (const char *)p, n);
                p += n;
            }
            continue;
        }
        if (c < 0x20 || c == 0x7f || (!json && (c == '%' || c == ';' || c == ':'))) {
            char digits[] = {hex[c >> 4], hex[c & 15]};
            if (json)
                LITERAL(w, "\\u00");
            else
                LITERAL(w, "%");
            append(w, digits, 2);
        } else {
            if (json && (c == '"' || c == '\\'))
                LITERAL(w, "\\");
            append(w, (const char *)p, 1);
        }
        p++;
    }
}

size_t upload_format_files(const struct mp_observer *s, enum upload_format format,
                           char *dst, size_t capacity)
{
    if (!dst || capacity > UPLOAD_MAX_OUTPUT)
        capacity = UPLOAD_MAX_OUTPUT;
    struct writer w = {dst, 0, capacity};
    int json = format == UPLOAD_JSON;
    size_t count = mp_loggable(s) ? s->nfiles : 0;
    if (json)
        LITERAL(&w, "[");
    for (size_t i = 0; i < count; i++) {
        const struct mp_file *file = &s->files[i];
        char size[21];
        int n = snprintf(size, sizeof(size), "%" PRIu64, file->size);
        if (n < 0 || (size_t)n >= sizeof(size))
            return SIZE_MAX;
        if (i)
            append(&w, json ? "," : ";", 1);
        if (json)
            LITERAL(&w, "{\"name\":\"");
        write_name(&w, file->name, json);
        if (json)
            LITERAL(&w, "\",\"filename\":\"");
        else
            LITERAL(&w, ":");
        write_name(&w, file->filename, json);
        if (json)
            LITERAL(&w, "\",\"size\":");
        else
            LITERAL(&w, ":");
        append(&w, size, (size_t)n);
        if (json)
            LITERAL(&w, "}");
    }
    if (json)
        LITERAL(&w, "]");
    return w.len;
}

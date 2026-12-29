#include "observer.h"

#include <string.h>
#include <strings.h>

struct span {
    const char *p, *end;
};

static const char media_type[] = "multipart/form-data";

static void skip_space(struct span *v)
{
    while (v->p != v->end && (*v->p == ' ' || *v->p == '\t'))
        v->p++;
}

static int token(unsigned char c)
{
    return c > 32 && c < 127 && !strchr("()<>@,;:\\\"/[]?=", c);
}

static int equal(struct span v, const char *word)
{
    size_t n = (size_t)(v.end - v.p);
    return n == strlen(word) && strncasecmp(v.p, word, n) == 0;
}

/* Consume one parameter, leaving quoted semicolons inside the value. */
static int parameter(struct span *v, struct span *key, struct span *value)
{
    if (v->p == v->end || *v->p++ != ';')
        return 0;
    skip_space(v);
    key->p = v->p;
    while (v->p != v->end && token((unsigned char)*v->p))
        v->p++;
    key->end = v->p;
    skip_space(v);
    if (key->p == key->end || v->p == v->end || *v->p++ != '=')
        return 0;
    skip_space(v);
    if (v->p != v->end && *v->p == '"') {
        value->p = ++v->p;
        while (v->p != v->end && *v->p != '"') {
            if (*v->p == '\\') {
                v->p++;
                if (v->p == v->end)
                    return 0;
            }
            unsigned char c = (unsigned char)*v->p++;
            if ((c < 32 && c != '\t') || c == 127)
                return 0;
        }
        if (v->p == v->end)
            return 0;
        value->end = v->p++;
    } else {
        value->p = v->p;
        while (v->p != v->end && token((unsigned char)*v->p))
            v->p++;
        value->end = v->p;
        if (value->p == value->end)
            return 0;
    }
    skip_space(v);
    return 1;
}

/* Some clients send a literal Windows path. Preserve its separators until
 * the basename is selected, while still decoding escaped quotes and slashes. */
static int decode(struct span v, char *dst, size_t max, int filename)
{
    size_t n = 0;
    while (v.p != v.end) {
        char c = *v.p++;
        if (c == '\\' && v.p != v.end &&
            (!filename || *v.p == '\\' || *v.p == '"'))
            c = *v.p++;
        if (n == max)
            return 0;
        dst[n++] = c;
    }
    dst[n] = '\0';
    return 1;
}

int mp_is_form_data(const char *type, size_t len)
{
    const size_t n = sizeof(media_type) - 1;
    return len >= n && !strncasecmp(type, media_type, n) &&
           (len == n || type[n] == ';' || type[n] == ' ' || type[n] == '\t');
}

void mp_fail(struct mp_observer *s, enum mp_status reason)
{
    if (s->status == MP_READING) {
        s->status = reason;
        s->nfiles = 0;
    }
}

void mp_start(struct mp_observer *s, const char *type, size_t len)
{
    memset(s, 0, sizeof(*s));
    s->status = MP_READING;
    s->phase = MP_FIRST;
    if (!mp_is_form_data(type, len)) {
        mp_fail(s, MP_UNSUPPORTED);
        return;
    }

    struct span v = {type + sizeof(media_type) - 1, type + len};
    char boundary[MP_MAX_BOUNDARY + 1];
    int seen = 0;
    skip_space(&v);
    while (v.p != v.end) {
        struct span key, value;
        if (!parameter(&v, &key, &value))
            goto malformed;
        if (equal(key, "boundary")) {
            if (seen || !decode(value, boundary, MP_MAX_BOUNDARY, 0))
                goto malformed;
            seen = 1;
        }
    }
    if (!seen || !boundary[0])
        goto malformed;
    size_t n = strlen(boundary);
    if (boundary[n - 1] == ' ' ||
        strspn(boundary, "0123456789abcdefghijklmnopqrstuvwxyz"
                         "ABCDEFGHIJKLMNOPQRSTUVWXYZ'()+_,-./:=? ") != n)
        goto malformed;
    memcpy(s->delimiter, "\r\n--", 4);
    memcpy(s->delimiter + 4, boundary, n);
    s->dlen = n + 4;
    s->matched = 2; /* The opening delimiter omits CRLF. */
    return;

malformed:
    mp_fail(s, MP_MALFORMED);
}

static enum mp_status disposition(struct mp_observer *s, struct span v)
{
    struct mp_file file = {0};
    int seen_name = 0, seen_filename = 0;
    if (v.end - v.p < 9 || strncasecmp(v.p, "form-data", 9))
        return MP_MALFORMED;
    v.p += 9;
    skip_space(&v);
    while (v.p != v.end) {
        struct span key, value;
        if (!parameter(&v, &key, &value))
            return MP_MALFORMED;
        if (equal(key, "name")) {
            if (seen_name)
                return MP_MALFORMED;
            seen_name = 1;
            if (!decode(value, file.name, MP_MAX_NAME, 0))
                return MP_LIMIT;
        } else if (equal(key, "filename")) {
            if (seen_filename)
                return MP_MALFORMED;
            seen_filename = 1;
            if (!decode(value, file.filename, MP_MAX_NAME, 1))
                return MP_LIMIT;
        } else if (equal(key, "filename*")) {
            return MP_UNSUPPORTED;
        }
    }
    if (!seen_name)
        return MP_MALFORMED;
    if (!file.filename[0])
        return MP_READING; /* Ordinary form value or empty file selector. */

    const char *base = file.filename;
    for (const char *p = base; *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    if (!*base)
        return MP_MALFORMED;
    if (base != file.filename)
        memmove(file.filename, base, strlen(base) + 1);

    if (s->nfiles == MP_MAX_FILES)
        return MP_LIMIT;
    s->files[s->nfiles++] = file;
    s->is_file = 1;
    return MP_READING;
}

static enum mp_status parse_headers(struct mp_observer *s)
{
    char *p = s->headers;
    int seen = 0;
    s->headers[s->hlen] = '\0';
    s->is_file = 0;
    while (*p) {
        char *end = strstr(p, "\r\n");
        if (!end)
            return MP_MALFORMED;
        if (end == p)
            break;
        const char *colon = p;
        while (colon != end && token((unsigned char)*colon))
            colon++;
        if (colon == p || colon == end || *colon != ':')
            return MP_MALFORMED;
        struct span key = {p, colon}, v = {colon + 1, end};
        skip_space(&v);
        for (const char *q = v.p; q < v.end; q++) {
            unsigned char c = (unsigned char)*q;
            if ((c < 32 && c != '\t') || c == 127)
                return MP_MALFORMED;
        }
        if (equal(key, "Content-Disposition")) {
            if (seen)
                return MP_MALFORMED;
            seen = 1;
            enum mp_status status = disposition(s, v);
            if (status != MP_READING)
                return status;
        } else if (equal(key, "Content-Transfer-Encoding") ||
                   equal(key, "Content-Encoding") ||
                   (equal(key, "Content-Type") && v.end - v.p >= 10 &&
                    !strncasecmp(v.p, "multipart/", 10))) {
            return MP_UNSUPPORTED;
        }
        p = end + 2;
    }
    return seen ? MP_READING : MP_MALFORMED;
}

static void count_bytes(struct mp_observer *s, size_t n)
{
    if (!s->is_file)
        return;
    struct mp_file *file = &s->files[s->nfiles - 1];
    if (n > UINT64_MAX - file->size)
        mp_fail(s, MP_LIMIT);
    else
        file->size += n;
}

/* The delimiter contains only one CR. On a mismatch, only a CR from
 * the unconfirmed suffix can start another match. Retry the current byte. */
static const unsigned char *payload(struct mp_observer *s,
                                    const unsigned char *p, const unsigned char *end)
{
    if (s->matched == 0) {
        const unsigned char *cr = memchr(p, '\r', (size_t)(end - p));
        if (cr == NULL) {
            count_bytes(s, (size_t)(end - p));
            return end;
        }
        count_bytes(s, (size_t)(cr - p));
        s->matched = 1;
        return cr + 1;
    }
    if (s->matched < s->dlen) {
        if (*p == s->delimiter[s->matched]) {
            s->matched++;
            return p + 1;
        }
    } else if (!s->suffix) {
        if (*p == '\r' || *p == '-') {
            s->suffix = *p;
            return p + 1;
        }
    } else if ((s->suffix == '\r' && *p == '\n') ||
               (s->suffix == '-' && *p == '-')) {
        s->phase = *p == '-' ? MP_ENDING : MP_HEADERS;
        s->matched = 0;
        s->suffix = 0;
        s->hlen = 0;
        return p + 1;
    }

    count_bytes(s, s->matched + (s->suffix == '-'));
    s->matched = s->suffix == '\r';
    s->suffix = 0;
    return p;
}

void mp_observe(struct mp_observer *s, const void *data, size_t len)
{
    if (!len || s->status != MP_READING)
        return;
    const unsigned char *p = data, *end = p + len;
    while (p != end && s->status == MP_READING) {
        switch (s->phase) {
        case MP_FIRST: {
            size_t m = s->matched;
            unsigned char want = m < s->dlen ? s->delimiter[m] : (m == s->dlen ? '\r' : '\n');
            if (*p++ != want) {
                mp_fail(s, MP_MALFORMED);
            } else if (++s->matched == s->dlen + 2) {
                s->matched = 0;
                s->phase = MP_HEADERS;
            }
            break;
        }
        case MP_HEADERS:
            if (s->hlen == MP_MAX_HEADER || s->nparts == MP_MAX_PARTS) {
                mp_fail(s, MP_LIMIT);
                return;
            }
            if (!*p) {
                mp_fail(s, MP_MALFORMED);
                return;
            }
            s->headers[s->hlen++] = (char)*p++;
            if (s->hlen >= 4 && !memcmp(s->headers + s->hlen - 4, "\r\n\r\n", 4)) {
                s->nparts++;
                enum mp_status status = parse_headers(s);
                if (status != MP_READING)
                    mp_fail(s, status);
                s->phase = MP_PAYLOAD;
            }
            break;
        case MP_PAYLOAD:
            p = payload(s, p, end);
            break;
        case MP_ENDING:
            if (s->matched == 2 || *p++ != (s->matched == 0 ? '\r' : '\n')) {
                mp_fail(s, MP_MALFORMED);
                return;
            }
            s->matched++;
            break;
        }
    }
}

void mp_finish(struct mp_observer *s)
{
    if (s->status != MP_READING)
        return;
    if (s->phase == MP_ENDING && (s->matched == 0 || s->matched == 2))
        s->status = MP_COMPLETE;
    else
        mp_fail(s, MP_INCOMPLETE);
}

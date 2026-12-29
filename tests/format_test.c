#include "upload_format.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TYPE "multipart/form-data; boundary=x"
#define START "--x\r\nContent-Disposition: form-data; "
#define NEXT "\r\n" START
#define END "\r\n--x--\r\n"
#define FEED(s, text) mp_observe(s, text, sizeof(text) - 1)

static void expect(const struct mp_observer *s, enum upload_format format, const char *text)
{
    char buf[1024];
    memset(buf, '#', sizeof(buf));
    size_t n = upload_format_files(s, format, NULL, 0);
    assert(n == strlen(text) && n < sizeof(buf));
    assert(upload_format_files(s, format, buf, n) == n);
    assert(!memcmp(buf, text, n) && buf[n] == '#');
    if (n) {
        memset(buf, '#', sizeof(buf));
        assert(upload_format_files(s, format, buf, n - 1) == SIZE_MAX);
        assert(buf[n - 1] == '#');
    }
}

static void empty(const struct mp_observer *s)
{
    assert(!mp_loggable(s));
    expect(s, UPLOAD_JSON, "[]");
    expect(s, UPLOAD_COMPACT, "");
}

static void examples(void)
{
    struct mp_observer s;
    const char type[] = "Multipart/Form-Data; charset=utf-8; BOUNDARY = \"x\"";
    const char form[] =
        START "filename=\"C:\\fakepath\\a;b:50%.txt\"; name=\"a:;b%\"\r\n\r\nabc"
        NEXT "name=\"files[]\"; filename=\"/tmp/a\\\"b.txt\"\r\n\r\n"
        NEXT "name=\"files[]\"; filename=\"/tmp/a\\\"b.txt\"\r\n\r\nz" END;
    mp_start(&s, type, sizeof(type) - 1);
    for (size_t i = 0; i < sizeof(form) - 1; i++)
        mp_observe(&s, form + i, 1);
    empty(&s); /* Receiving a closing delimiter alone is insufficient. */
    mp_finish(&s);
    assert(mp_loggable(&s));
    expect(&s, UPLOAD_JSON,
           "[{\"name\":\"a:;b%\",\"filename\":\"a;b:50%.txt\",\"size\":3},"
           "{\"name\":\"files[]\",\"filename\":\"a\\\"b.txt\",\"size\":0},"
           "{\"name\":\"files[]\",\"filename\":\"a\\\"b.txt\",\"size\":1}]");
    expect(&s, UPLOAD_COMPACT, "a%3A%3Bb%25:a%3Bb%3A50%25.txt:3;"
                               "files[]:a\"b.txt:0;files[]:a\"b.txt:1");

    s.nfiles = 1;
    s.files[0].size = UINT64_MAX;
    strcpy(s.files[0].name, "x\t\n\\");
    strcpy(s.files[0].filename, "雪%3B\xf0");
    expect(&s, UPLOAD_JSON,
           "[{\"name\":\"x\\u0009\\u000A\\\\\",\"filename\":\"雪%3B\xef\xbf\xbd\","
           "\"size\":18446744073709551615}]");
    expect(&s, UPLOAD_COMPACT, "x%09%0A\\:雪%253B\xef\xbf\xbd:18446744073709551615");
}

static void failures(void)
{
    static const char *types[] = {
        "multipart/form-data", TYPE "; boundary=x", TYPE ";", TYPE "; a=\"",
        "multipart/form-data; boundary=\"\"", "multipart/form-data; boundary=\"x \"",
        "multipart/form-data; boundary=\"bad\r\nx\"",
        "multipart/form-data; boundary=12345678901234567890123456789012345678901234567890123456789012345678901"
    };
    struct mp_observer s;
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        mp_start(&s, types[i], strlen(types[i]));
        assert(s.status == MP_MALFORMED);
    }
    static const struct {
        const char *tail;
        enum mp_status status;
    } cases[] = {
        {NEXT "name=f; NAME=f\r\n\r\n" END, MP_MALFORMED},
        {NEXT "filename=x\r\n\r\n" END, MP_MALFORMED},
        {NEXT "name=f; filename=a; Filename=b\r\n\r\n" END, MP_MALFORMED},
        {NEXT "name=f; filename=\"unterminated\r\n\r\n" END, MP_MALFORMED},
        {NEXT "name=f; filename*=a\r\n\r\n" END, MP_UNSUPPORTED},
        {NEXT "name=f\r\nContent-Type: multipart/mixed\r\n\r\n" END, MP_UNSUPPORTED},
        {NEXT "name=f\r\nContent-Transfer-Encoding: base64\r\n\r\n" END, MP_UNSUPPORTED},
        {NEXT "name=f; filename=y\r\n\r\nunfinished", MP_INCOMPLETE},
        {END "extra", MP_MALFORMED}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        mp_start(&s, TYPE, sizeof(TYPE) - 1);
        FEED(&s, START "name=f; filename=x\r\n\r\nabc");
        mp_observe(&s, cases[i].tail, strlen(cases[i].tail));
        mp_finish(&s);
        FEED(&s, END);
        mp_finish(&s);
        assert(s.status == cases[i].status);
        empty(&s);
    }
}

static void limits(void)
{
    struct mp_observer s;
    mp_start(&s, TYPE, sizeof(TYPE) - 1);
    FEED(&s, START "name=f; filename=file\r\n\r\n");
    s.files[0].size = UINT64_MAX;
    FEED(&s, "a");
    assert(s.status == MP_LIMIT);
    empty(&s);

    for (int extra = 0; extra <= 1; extra++) {
        mp_start(&s, TYPE, sizeof(TYPE) - 1);
        FEED(&s, START "name=f; filename=\"");
        for (int i = 0; i < MP_MAX_NAME + extra; i++)
            FEED(&s, "a");
        FEED(&s, "\"\r\n\r\n" END);
        mp_finish(&s);
        assert(s.status == (extra ? MP_LIMIT : MP_COMPLETE));

        mp_start(&s, TYPE, sizeof(TYPE) - 1);
        FEED(&s, START "name=f\r\n\r\n");
        for (int i = 1; i < MP_MAX_PARTS + extra; i++)
            FEED(&s, NEXT "name=f\r\n\r\n");
        FEED(&s, END);
        mp_finish(&s);
        assert(s.status == (extra ? MP_LIMIT : MP_COMPLETE));
        empty(&s);
    }
}

int main(void)
{
    examples();
    failures();
    limits();
    puts("PASS: fixed formats, escaping, partial input, failed requests and limits");
    return 0;
}

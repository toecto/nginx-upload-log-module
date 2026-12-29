#include "observer.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define B "ab-123"
#define TYPE "multipart/form-data; boundary=" B
#define FIRST_PART "--" B "\r\n"
#define NEXT_PART "\r\n--" B "\r\n"
#define LAST_PART "\r\n--" B "--\r\n"
#define FIELD "Content-Disposition: form-data; name=\"docs\""
#define FILE_HEADER(n)                                                                     \
    FIELD "; filename=\"" n "\"\r\nContent-Type: application/octet-stream\r\n\r\n"
#define HEAD FIRST_PART FILE_HEADER("big.bin")
#define BODY "\0\r\nA\r\r\n--" B "X\r\n--" B "-.\r\n--" B "\r\r\n--ab-12\r\r\n"
#define FORM                                                                               \
    FIRST_PART FIELD "\r\n\r\nignored" NEXT_PART FILE_HEADER("one;a.bin")                  \
        BODY NEXT_PART FILE_HEADER("empty.txt")                                            \
            NEXT_PART FILE_HEADER("number-3.txt") "end" LAST_PART
#define LEN(a) (sizeof(a) - 1)

static void check_files(struct mp_observer *s)
{
    mp_finish(s);
    assert(s->status == MP_COMPLETE && s->nparts == 4 && s->nfiles == 3);
    for (size_t i = 0; i < s->nfiles; i++)
        assert(!strcmp(s->files[i].name, "docs"));
    assert(!strcmp(s->files[0].filename, "one;a.bin") && s->files[0].size == LEN(BODY));
    assert(!strcmp(s->files[1].filename, "empty.txt") && s->files[1].size == 0);
    assert(!strcmp(s->files[2].filename, "number-3.txt") && s->files[2].size == 3);
}

static void small(void)
{
    struct mp_observer s;
    const char form[] = FORM;
    for (size_t split = 0; split <= LEN(form); ++split) {
        mp_start(&s, TYPE, LEN(TYPE));
        mp_observe(&s, form, split);
        mp_observe(&s, form + split, LEN(form) - split);
        check_files(&s);
    }
    for (size_t block = 1; block <= LEN(form); ++block) {
        mp_start(&s, TYPE, LEN(TYPE));
        for (size_t p = 0; p < LEN(form); p += block) {
            size_t n = LEN(form) - p;
            mp_observe(&s, form + p, n < block ? n : block);
        }
        check_files(&s);
    }
    printf("Repeated fields and binary, empty and text files, %zu split points + %zu block "
           "sizes passed\n",
           LEN(form) + 1, LEN(form));

    for (size_t n = 0; n < LEN(form) - 2; ++n) {
        mp_start(&s, TYPE, LEN(TYPE));
        mp_observe(&s, form, n);
        mp_finish(&s);
        assert(s.status == MP_INCOMPLETE);
    }
    mp_start(&s, TYPE, LEN(TYPE));
    mp_observe(&s, form, LEN(form) - 2);
    check_files(&s);
    printf("All %zu incomplete prefixes flagged, final delimiter with no CRLF accepted\n",
           LEN(form) - 2);

    mp_start(&s, TYPE, LEN(TYPE));
    mp_observe(&s, HEAD, LEN(HEAD));
    for (size_t i = 0; i < MP_MAX_FILES; ++i) {
        const char extra[] = NEXT_PART FILE_HEADER("x");
        mp_observe(&s, extra, LEN(extra));
    }
    assert(s.status == MP_LIMIT);
    mp_start(&s, TYPE, LEN(TYPE));
    mp_observe(&s, FIRST_PART, LEN(FIRST_PART));
    for (size_t i = 0; i < MP_MAX_HEADER + 20u; ++i)
        mp_observe(&s, "a", 1);
    assert(s.status == MP_LIMIT);
    mp_start(&s, TYPE, LEN(TYPE));
    const char malformed[] = FIRST_PART "invalid\r\n\r\n" LAST_PART;
    mp_observe(&s, malformed, LEN(malformed));
    mp_finish(&s);
    assert(s.status == MP_MALFORMED);
    const char quoted[] = FIRST_PART FILE_HEADER("two\\\"quotes") LAST_PART;
    mp_start(&s, TYPE, LEN(TYPE));
    mp_observe(&s, quoted, LEN(quoted));
    mp_finish(&s);
    assert(s.status == MP_COMPLETE && s.nfiles == 1 && !strcmp(s.files[0].filename, "two\"quotes"));

    static const char no_files[] =
        FIRST_PART FIELD "\r\n\r\ntext" NEXT_PART FILE_HEADER("") LAST_PART;
    mp_start(&s, TYPE, LEN(TYPE));
    mp_observe(&s, no_files, LEN(no_files));
    mp_finish(&s);
    assert(s.status == MP_COMPLETE && s.nfiles == 0);
    puts("Limits, malformed forms, quoted filenames and field-only forms passed");
}

static void large(void)
{
    static unsigned char block[65536];
    struct mp_observer s;
    uint32_t x = 123;
    for (size_t i = 0; i < sizeof block; ++i) {
        x = x * 1664525u + 1013904223u;
        block[i] = (unsigned char)(x >> 24);
    }
    /* Introduce partial boundary matches within and across buffers. */
    memcpy(block + 200, "\r\n--" B "Q", LEN("\r\n--" B "Q"));
    memcpy(block + sizeof block - 4, "\r\n--", 4);
    memcpy(block, B "!", LEN(B "!"));
    const uint64_t bytes = UINT64_C(5) * 1024 * 1024 * 1024;
    mp_start(&s, TYPE, LEN(TYPE));
    mp_observe(&s, HEAD, LEN(HEAD));
    for (uint64_t i = 0; i < bytes; i += sizeof block)
        mp_observe(&s, block, sizeof block);
    const char tail[] = NEXT_PART FILE_HEADER("small.bin") "xyz" LAST_PART;
    for (size_t i = 0; i < LEN(tail); ++i)
        mp_observe(&s, tail + i, 1);
    mp_finish(&s);
    assert(s.status == MP_COMPLETE && s.nfiles == 2);
    assert(!strcmp(s.files[0].filename, "big.bin") && s.files[0].size == bytes);
    assert(!strcmp(s.files[1].filename, "small.bin") && s.files[1].size == 3);
    printf("%s = %" PRIu64 " bytes, %s = %" PRIu64 " bytes\n", s.files[0].filename,
           s.files[0].size, s.files[1].filename, s.files[1].size);
    printf("Observer state %zu bytes, generator buffer %zu bytes\n", sizeof s,
           sizeof block);
}

int main(void)
{
    small();
    large();
    puts("PASS");
    return 0;
}

#ifndef UPLOAD_OBSERVER_H
#define UPLOAD_OBSERVER_H

#include <stddef.h>
#include <stdint.h>

enum {
    MP_MAX_FILES = 16,
    MP_MAX_PARTS = 256,
    MP_MAX_NAME = 255,
    MP_MAX_HEADER = 8192,
    MP_MAX_BOUNDARY = 70
};

enum mp_status {
    MP_READING, MP_COMPLETE, MP_INCOMPLETE, MP_MALFORMED,
    MP_UNSUPPORTED, MP_LIMIT, MP_ERROR
};

struct mp_file {
    char name[MP_MAX_NAME + 1];
    char filename[MP_MAX_NAME + 1];
    uint64_t size;
};

/* One per request. No pointers into the caller's buffers survive a call. */
struct mp_observer {
    struct mp_file files[MP_MAX_FILES];
    size_t nfiles, nparts;
    enum mp_status status;

    enum { MP_FIRST, MP_HEADERS, MP_PAYLOAD, MP_ENDING } phase;
    char headers[MP_MAX_HEADER + 1];
    unsigned char delimiter[4 + MP_MAX_BOUNDARY];
    size_t hlen, dlen, matched;
    unsigned char suffix;
    int is_file;
};

int mp_is_form_data(const char *type, size_t len);
void mp_start(struct mp_observer *s, const char *type, size_t len);
void mp_observe(struct mp_observer *s, const void *data, size_t len);
void mp_finish(struct mp_observer *s);
void mp_fail(struct mp_observer *s, enum mp_status reason);

static inline int mp_loggable(const struct mp_observer *s)
{
    return s->status == MP_COMPLETE && s->nfiles != 0;
}

#endif

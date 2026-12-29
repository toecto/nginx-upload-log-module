#ifndef UPLOAD_FORMAT_H
#define UPLOAD_FORMAT_H

#include "observer.h"

enum upload_format { UPLOAD_JSON, UPLOAD_COMPACT };
enum { UPLOAD_MAX_OUTPUT = 65536 };

/* Pass NULL to measure. Output is length-delimited, with no terminating NUL.
 * SIZE_MAX indicates failure. Discard any bytes written on failure. */
size_t upload_format_files(const struct mp_observer *s, enum upload_format format,
                           char *dst, size_t capacity);

#endif

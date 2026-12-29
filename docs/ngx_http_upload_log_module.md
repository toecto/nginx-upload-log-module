# Module ngx_http_upload_log_module

[Example configuration](#example-configuration) · [Directives](#directives) · [Embedded variables](#embedded-variables) · [Limits](#limits)

The `ngx_http_upload_log_module` module makes file metadata from flat
`multipart/form-data` requests available to the NGINX access log. It observes
the main request as NGINX reads its body. The module does not start a body
read, change the body or choose a destination for log records.

The module is built separately. See [Building and installing](build-and-install.md).

## Example configuration

This complete `nginx.conf` listens on loopback and proxies uploads to a backend
on port 9000. It writes the same file list in two formats from a single scan.
Keep either upload log or both.

```nginx
load_module modules/ngx_http_upload_log_module.so;

events {}

http {
    log_format upload_json    escape=none '$upload_log_json';
    log_format upload_compact escape=none '$upload_log_compact';
    log_format inspection '$status $upload_log_status $upload_loggable';

    server {
        listen 127.0.0.1:8080;

        access_log logs/access.log combined;
        access_log logs/inspection.log inspection;
        access_log logs/uploads.jsonl upload_json if=$upload_loggable;
        access_log logs/uploads.log upload_compact if=$upload_loggable;

        location /upload/ {
            upload_log on;
            client_max_body_size 6g;
            proxy_http_version 1.1;
            proxy_request_buffering off;
            proxy_pass http://127.0.0.1:9000;
        }
    }
}
```

The [access log module](https://nginx.org/en/docs/http/ngx_http_log_module.html)
writes each record in the location where request processing ends. If an
internal redirect changes the location, ensure the final location still uses
the intended logs. Keep any existing access log explicitly when adding a log
at a more specific level.

Use `escape=none` for the two file lists because the module already escapes
their contents. Keep raw client input, such as arbitrary request headers, out
of these formats. Filenames can contain sensitive information. Restrict log
access and set a retention period.

## Directives

### `upload_log`

| Parameter | Value |
| --- | --- |
| Syntax | `upload_log on \| off;` |
| Default | `upload_log off;` |
| Context | `http`, `server`, `location` |

Enables inspection of multipart uploads. The setting is inherited from the
enclosing configuration level unless overridden. The module uses the setting
in effect when body processing begins. Subrequests are ignored.

For example, to inspect uploads throughout a server except under `/private/`,
place the following block inside `http` and retain the log formats above.

```nginx
server {
    listen 127.0.0.1:8081;
    upload_log on;
    access_log logs/access.log combined;
    access_log logs/uploads.jsonl upload_json if=$upload_loggable;

    location / {
        proxy_pass http://127.0.0.1:9000;
    }

    location /private/ {
        upload_log off;
        proxy_pass http://127.0.0.1:9000;
    }
}
```

Enabling inspection alone does not create a log. Select variables in
[`log_format`](https://nginx.org/en/docs/http/ngx_http_log_module.html#log_format)
and a destination in
[`access_log`](https://nginx.org/en/docs/http/ngx_http_log_module.html#access_log).
The module works with request buffering on or off. The first example disables
[`proxy_request_buffering`](https://nginx.org/en/docs/http/ngx_http_proxy_module.html#proxy_request_buffering)
to start forwarding before the upload finishes. Once forwarding starts,
NGINX cannot retry that body on a different upstream.

## Embedded variables

Read these variables at access-log time. An early read can precede the final
body buffer. The module formats each requested list on demand and caches the
completed result for that request. Both lists preserve file order, repeated
names and named zero-byte files. Ordinary fields and empty file selectors
(`filename=""`) do not appear in the list.

Until inspection completes, on failure, or when there are no named files,
`$upload_log_json` returns `[]` and `$upload_log_compact` returns an empty
string. The module never returns a partial list.

### `$upload_log_json`

Returns an array of file objects on one physical line. Each object has three
members in the following order.

| Member | Type | Value |
| --- | --- | --- |
| `name` | String | Form field name from the part's `Content-Disposition` header. |
| `filename` | String | Client-supplied basename after removing directory components separated by `/` or `\`. |
| `size` | Integer | File payload bytes, excluding headers and multipart delimiters. The counter is an unsigned 64-bit integer. |

For example, two files uploaded under the same field produce one record.

```json
[{"name":"files","filename":"hello.txt","size":3},{"name":"files","filename":"empty.txt","size":0}]
```

Quotes, backslashes and control characters are escaped for JSON. Both
output formats replace invalid UTF-8 with U+FFFD.

### `$upload_log_compact`

Returns `name:filename:size` for each file, separated by a single semicolon.
There is no trailing semicolon.

```text
files:hello.txt:3;files:empty.txt:0
```

In both names the formatter encodes `%` as `%25`, `:` as `%3A`, `;` as `%3B`
and ASCII control bytes as uppercase `%HH`. For example, a 42-byte file named
`a;b:50%.txt` in the field `docs:2026` produces this entry.

```text
docs%3A2026:a%3Bb%3A50%25.txt:42
```

Split the list on `;`, split each entry on `:`, then percent-decode the two
names exactly once. Leave literal plus signs unchanged.

### `$upload_loggable`

Returns `1` when inspection is complete and the list contains at least one
named file. Returns `0` otherwise. Checking this variable does not format
either list. Use it as the condition for the upload log.

```nginx
access_log logs/uploads.jsonl upload_json if=$upload_loggable;
```

A backend error can still produce an upload record. Log `$status` separately
to distinguish the HTTP response from the inspection outcome.

### `$upload_log_status`

Reports the state of inspection. It remains unset for disabled locations,
non-multipart requests, subrequests and requests whose bodies NGINX never
passes to the filter.

| Value | Meaning |
| --- | --- |
| `complete` | The module saw a closing delimiter and the final buffer. There may be zero named files. |
| `incomplete` | Reading is in progress or the body ended without a complete closing delimiter. |
| `malformed` | Invalid boundary, malformed headers or duplicate `name` or `filename` parameters. |
| `unsupported` | Unsupported input such as nested multipart, content encoding, `filename*` or a file-only buffer. |
| `limit` | A part, file, header, name or byte-count limit was exceeded. |
| `error` | The request context could not be allocated. |

The example configuration records `$status $upload_log_status $upload_loggable`
in a separate diagnostic log. With default NGINX escaping, an unset status
appears as `-`. With `escape=none`, it appears as an empty field.

```text
204 complete 1
204 complete 0
502 complete 1
204 malformed 0
200 - 0
```

## Limits

These limits are fixed in the current implementation.

| Resource | Limit |
| --- | --- |
| Boundary | 1–70 ASCII bytes, subject to multipart boundary syntax |
| Parts | 256 per request, including ordinary fields |
| Named files | 16 per request |
| Part headers | 8 KiB per part, including the terminating blank line |
| Field name and filename | 255 bytes each after quoted-string decoding, before path removal |
| Formatted output | 64 KiB per format per request |

An invalid boundary yields `malformed`. A parser failure stops inspection
and suppresses the entire list. The filter still passes the original buffers
to NGINX. A formatting failure returns the empty value for the affected
format and leaves the inspection status unchanged.

The module imposes no separate upload size policy. Set
[`client_max_body_size`](https://nginx.org/en/docs/http/ngx_http_core_module.html#client_max_body_size)
for the entire request, including multipart overhead. Archives count as
individual files. Their contents are not inspected.

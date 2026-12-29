# NGINX upload logging

**Architecture proposal v0.4** · 29 December 2026 · `ngx_http_upload_log_module.so`

## 1. Architecture overview

Keep HTTPS termination, routing and upstream connections in NGINX. Load a C module that reads incoming multipart buffers, counts file bytes and passes each original buffer on immediately. The backend receives the original body without application changes.

```mermaid
flowchart TD
    C["Client"] -->|"HTTPS"| N["NGINX reads the request"]
    N --> F["C request body filter"]
    F -->|"Unchanged buffers"| P["Existing proxy handler"]
    P --> B["Backend"]
    F -.->|"File metadata"| R["Request context"]
    R -.->|"On access"| L["JSON or compact text"]
    L --> J["NGINX access log"]
```

### One list, two formats

For each request, collect the form field, filename and byte count of each named file in upload order. Keep duplicate names and named zero-byte files. The module exposes the same list through two variables. Each access log chooses its own format.

**JSON** uses `$upload_log_json` for an array of objects with the keys `name`, `filename` and `size`. **Compact text** uses `$upload_log_compact` for entries such as `files:a.pdf:1024;files:b.txt:3`. Both formats have a fixed field order. The module collects no general HTTP headers for logging.

### Why read the full stream

If the first file is 5 GiB, the next filename can appear more than 5 GiB into the request. The filter scans for each delimiter and counts payload bytes in the same pass. It keeps only parser state and metadata. It never saves file data, calculates checksums or opens a second connection for inspection.

### Scope of the first release

Support flat `multipart/form-data` requests on enabled HTTP locations. Treat an archive as one uploaded file. Leave raw PUTs, nested multipart and encoded bodies to the existing proxy policy. Never combine resumable uploads across requests. Section 6 covers incomplete and unsupported input.

> **Implementation status.** The standalone parser and formatters have passed separate tests. The parser still needs to retain field names. The NGINX adapter and package remain proposed. Section 8 defines the integration checks.

**References** [NGINX development guide](https://nginx.org/en/docs/dev/development_guide.html) · [RFC 7578, file parts](https://www.rfc-editor.org/rfc/rfc7578.html#section-4.3)

## 2. Request lifecycle

The module observes bytes that NGINX already reads. It never starts another body read, holds buffers between calls, changes routing or writes payloads to disk.

### Register the module

Use an NGINX `config` build file to link the adapter, parser and formatters into one shared object. In HTTP preconfiguration, register the log variables with `ngx_http_add_variable`. In postconfiguration, save `ngx_http_top_request_body_filter` as the next handler and install the observer at the head of that chain. Use a separate getter for each output format.

### Process each callback

```text
on_body(request, chain):
    if main request and multipart inspection applies:
        state = find or start the request's observer
        for each buffer in chain, if state is active:
            feed readable memory bytes to the parser
            if buffer.last_buf: finish the parser
    return next_filter(request, chain)
```

A parse failure stops inspection for that request. Forward the original chain exactly once and return the next filter's result, including any error it reports. Leave `filter_need_buffering` untouched. A null chain does not signal end of input. An empty buffer can still carry `last_buf`.

| Component | Ownership and lifetime |
| --- | --- |
| HTTP adapter (`ngx_http_upload_log_module.c`) | Select the main request once. Freeze location settings at first body read. Ignore subrequests and avoid counting retries twice. |
| Parser (`observer.c`) | Wrap the standalone `mp_start`, `mp_observe` and `mp_finish` calls in request-local state. Read each buffer from `pos` to `last` without mutating it or retaining pointers. |
| Formatters (`upload_format.c`) | Read the completed list only when a variable is used. Cache JSON and compact text independently in request memory. NGINX handles log destinations and rotation. |

### Preserve state across internal redirects

NGINX clears module contexts when an internal redirect changes location. Cache the pointer in `r->ctx` and keep a recoverable reference in a module-tagged main-request pool cleanup entry. Reuse the original capture policy after a redirect. Ensure the final location inherits the upload log. Pool cleanup releases the state.

**References** [Filter chain and variables](https://nginx.org/en/docs/dev/development_guide.html) · [Final logging location](https://nginx.org/en/docs/http/ngx_http_log_module.html)

## 3. Multipart parsing

The parser consumes the body bytes that NGINX supplies after HTTP transfer framing. A network read, an HTTP chunk and a multipart part can all end at different positions. The parser must return the same result for every division of the same body into buffers.

```mermaid
flowchart TD
    A["Opening delimiter"] --> B["Read part headers"]
    B --> C["Scan payload"]
    C --> D{"Valid delimiter?"}
    D -->|"No, keep scanning"| C
    D -->|"Next part"| B
    D -->|"Closing delimiter"| E["Wait for last buffer"]
    E --> F["Complete"]
```

### Identify the file

Parse the top-level media type and a single boundary parameter, including quoted values. Require a boundary of 1 to 70 ASCII bytes and the opening `--boundary` line. At each part, parse `Content-Disposition: form-data` and its parameters, respecting quoted strings and escapes. Treat ambiguous duplicate parameters as a logging error.

When `filename` is nonempty, keep the `name` parameter from `Content-Disposition` as the form field name. Strip paths from `filename` using either slash style and keep the basename. Preserve repeated field names, including `files[]`. Ignore ordinary form values and empty file selectors. A named file with no data has size zero.

### Count only payload bytes

Search for `\r\n--` followed by the boundary. Retain the length of an unresolved prefix between callbacks. Confirm the suffix before committing a match. A false match returns to the payload count exactly once, preserving any possible overlapping prefix.

The delimiter and its leading CRLF are outside the file. A `\r\n` suffix starts the next part. A `--` suffix marks the closing delimiter, with an optional final CRLF. Require a valid ending and the final NGINX buffer before marking the observation complete. Count each file with a checked unsigned 64-bit integer.

### Keep memory bounded

Use `memchr` to find carriage returns in a linear scan. Allocate the parser once per eligible request. Memory stays bounded as file size grows. Replace the prototype’s `SKIPPED` state with the outcomes in section 6.

> **Example.** A named 5 GiB file followed by a named 3-byte file produces two entries and a total of 5,368,709,123 bytes. Request headers, boundaries and text fields contribute zero bytes to that total.

**References** [RFC 2046, delimiter syntax](https://www.rfc-editor.org/rfc/rfc2046.html#section-5.1.1) · [RFC 7578, filenames](https://www.rfc-editor.org/rfc/rfc7578.html#section-4.2)

## 4. NGINX configuration

This proposed configuration writes one JSON array per completed upload request. The second destination is commented out. Enable it for compact text, or enable both to write each format from a single multipart scan.

```nginx
load_module modules/ngx_http_upload_log_module.so;
events {}

http {
    log_format files_json    escape=none '$upload_log_json';
    log_format files_compact escape=none '$upload_log_compact';

    server {
        listen 127.0.0.1:8080;

        access_log /var/log/nginx/uploads.jsonl files_json if=$upload_loggable;
        # access_log /var/log/nginx/uploads.log files_compact if=$upload_loggable;

        location /upload/ {
            upload_log on;

            client_max_body_size 12g;
            proxy_http_version 1.1;
            proxy_request_buffering off;
            proxy_pass http://127.0.0.1:9000;
        }
    }
}
```

### Enable upload logging

`upload_log` is the only module directive. It defaults to `off` and inherits from `http` to `server` to `location`. Set `upload_log on;` where NGINX should inspect uploads. Both formats always include the form field name, filename and byte count.

Preserve the regular access log explicitly when adding destinations at a new level. Use `escape=none` only for these self-contained, pre-escaped values. Adding raw client input to these formats could corrupt the log.

### Streaming is a separate proxy decision

The filter supports either buffering policy. To stream, check that earlier handlers do not read the full body and that the upstream accepts chunked requests. Once forwarding starts, NGINX cannot retry the body on another upstream. The 12 GiB test limit includes multipart overhead.

**References** [Module loading](https://nginx.org/en/docs/ngx_core_module.html#load_module) · [Proxy buffering](https://nginx.org/en/docs/http/ngx_http_proxy_module.html#proxy_request_buffering) · [Body limit](https://nginx.org/en/docs/http/ngx_http_core_module.html#client_max_body_size) · [Log format](https://nginx.org/en/docs/http/ngx_http_log_module.html#log_format)

## 5. File list variables

These two examples describe the same request. The first two files share the field `files`. The third is a named empty file. Sizes are integer byte counts. Both outputs preserve upload order and duplicates.

### JSON array

`$upload_log_json` returns an array on one log line. Each object contains the form field name (`name`), the file basename (`filename`) and the payload byte count (`size`).

```json
[
  {"name":"files","filename":"big.bin","size":5368709120},
  {"name":"files","filename":"small.bin","size":3},
  {"name":"extra","filename":"empty.txt","size":0}
]
```

### Compact text

`$upload_log_compact` returns one `name:filename:size` entry per file. The values follow the same order as the JSON keys, with `size` in decimal bytes. Separate entries with a single semicolon and never append a trailing semicolon.

```text
files:big.bin:5368709120;files:small.bin:3;extra:empty.txt:0
```

In both names, encode `%`, `:` and `;` as `%25`, `%3A` and `%3B`. Encode control bytes as uppercase `%HH`. Split entries on `;` and fields on `:` before percent-decoding each name once. For example, field `a:;b%` and file `a;b:50%.txt` with 42 bytes produce `a%3A%3Bb%25:a%3Bb%3A50%25.txt:42`.

### Conditional logging

| Variable | Contract |
| --- | --- |
| `$upload_loggable` | Return `1` only for a complete multipart body with at least one named file. Otherwise return `0`. This check never formats the list. |
| `$upload_log_status` | Report the inspection outcome separately (section 6). Leave unset for unobserved requests. |

### Evaluate each format on demand

Parse the stream once. The log condition runs before formatting. A JSON-only log never invokes the compact formatter. Mark the getters with `NGX_HTTP_VAR_NOCACHEABLE` so early reads can be refreshed. Cache only completed output in the request context, once per requested format. Never reparse the body.

**References** [NGINX variables](https://nginx.org/en/docs/dev/development_guide.html) · [Conditional logging and escaping](https://nginx.org/en/docs/http/ngx_http_log_module.html#access_log)

## 6. Failure handling and limits

Inspection is best effort. A parser or metadata error must leave NGINX free to continue its normal request handling. Keep the first error code for that request. Never emit a partial list.

| `$upload_log_status` | When it applies | Example reason |
| --- | --- | --- |
| `complete` | Valid closing delimiter and final buffer. A complete read does not imply backend acceptance. | Omitted |
| `incomplete` | The read ended before a valid close, or logging began without a final buffer. | `body_incomplete` |
| `malformed` | Invalid boundary or ambiguous part headers. | `bad_header` |
| `unsupported` | Encoded or nested multipart, unsupported syntax or a file-only input buffer. | `encoded_body` |
| `limit` | Too many files or parts, or an oversized field name, filename or part header. | `too_many_files` |
| `error` | Internal failure while collecting metadata. | `observer_failed` |

Before completion, on failure or when there are no named files, return `[]` for JSON and an empty string for compact text. The conditional logs skip these requests. The regular access log can use `$upload_log_status` for diagnostics. Disabled locations, non-multipart bodies and requests rejected before inspection leave it unset.

### Initial limits for testing

| Resource | Initial limit | Behavior |
| --- | --- | --- |
| Parts and files | 256 parts, 16 files | Exceeding either limit produces `limit`. |
| Part headers | 8 KiB per part | Use a bounded buffer, reused across parts. |
| Names | 255 bytes each for `name` and `filename` | Stop inspection on overflow. Never silently truncate a name. |
| Formatted output | 64 KiB per format | Check length before allocation. On failure return the empty output for that format and issue a rate-limited diagnostic. |

### Privacy and reliability

Only the form field name, filename and size enter the output. Exclude ordinary field values and archive contents. Replace invalid UTF-8 before encoding either format. Escape JSON strings, including quotes, backslashes and control characters. Restrict access to filenames and rotate logs.

The filter performs no disk or network I/O. Normal access logging can still block or lose records if its destination fails. A native code defect can crash a worker, so test parser safety and monitor worker exits.

**References** [NGINX access log](https://nginx.org/en/docs/http/ngx_http_log_module.html) · [RFC 7578, security considerations](https://www.rfc-editor.org/rfc/rfc7578.html#section-7)

## 7. Packaging and upgrades

Ship `nginx-module-upload-log` as a separate DEB through the local APT repository. Build once for each target architecture and compatible NGINX build. The installed NGINX executable can stay vendor-provided.

### Build a matched pair

1. Capture `nginx -V`, the installed package version, architecture and package source. Use the matching NGINX source, distribution patches and compatible configure flags in a clean build environment.
2. Configure with `--add-dynamic-module=/src/upload-log` and run `make modules`. Use `--with-compat` where appropriate for the target. It does not remove NGINX's version check.
3. Package the shared object in the target's module directory. Set an exact dependency on the full NGINX binary package version, including any epoch and revision, or use the distribution's matching `nginx-abi-*` dependency. Give each published module build a higher DEB version.
4. Test installation, the loaded module, upgrade and rollback against the target packages. Publish the DEB and signed repository metadata. Retain the previous NGINX package, module and configuration together.

### Check the upgrade before deployment

```sh
sudo apt-get update
apt-cache policy nginx nginx-module-upload-log
sudo apt-get -s --no-remove install --only-upgrade \
    nginx nginx-module-upload-log
```

| Repository state | Operator action |
| --- | --- |
| Matching pair available | Confirm both target versions in the simulation. Test `nginx -t` against the staged pair, then upgrade a canary host and verify an upload. |
| Module build missing | An incompatible NGINX package is normally held back by `apt upgrade`. A targeted install or full upgrade may propose removing the module. Keep `--no-remove` and alert on delayed security updates. |
| Regression | For an observer issue, disable `upload_log` and test the configuration before reloading. For a load or ABI failure, restore the last working package pair and configuration before restarting. |

Use the distribution's service upgrade procedure to activate a new binary. A configuration reload alone keeps the current master binary. Verify the running service, upload logs and backend response before wider rollout.

**References** [NGINX packaging](https://blog.nginx.org/blog/creating-installable-packages-dynamic-modules) · [Build flags](https://nginx.org/en/docs/configure.html) · [APT](https://manpages.debian.org/trixie/apt/apt.8.en.html) · [apt-get](https://manpages.debian.org/trixie/apt/apt-get.8.en.html)

## 8. Verification and rollout

### What has been tested

The standalone parser in `nginx-upload-study.zip` processed a synthetic 5 GiB file followed by 3 bytes. It reused a 64 KiB generator buffer. Its state structure occupied 12,552 bytes on arm64. This figure excludes NGINX, request buffers, the proposed field storage and both output formats.

The parser passed 499 split points, 498 block sizes and 496 incomplete prefixes. Optimized and sanitizer builds passed for the parser and formatters. The archived JSON formatter predates the `name` key. These tests did not run through NGINX or measure production throughput.

### Integration checks before release

| Test | Required result |
| --- | --- |
| Multi-file accuracy | Match both examples in section 5 after minifying JSON. Check repeated names, named empty files, ordinary fields and no trailing semicolon. |
| Boundary handling | Split delimiters, quotes and CRLF at every byte. Exercise false prefixes, missing endings, overflow and malformed input. Fuzz the standalone C parser under ASan and UBSan. |
| Transparent forwarding | Compare the bytes received by the same test backend with logging on and off. Check HTTP/1.1 with a known length, chunked HTTP/1.1 and HTTP/2 clients. |
| Streaming under load | Run simultaneous 5 GiB uploads. With buffering off, confirm the backend receives bytes before client completion. Compare temporary files, worker memory, CPU per GiB and latency against stock NGINX. |
| Interruption and rejection | Disconnect midway, trigger a body-size rejection and simulate an upstream error. Preserve NGINX behavior and distinguish incomplete reads from complete reads followed by HTTP errors. |
| Logging safety | Round-trip quotes, Unicode, control bytes, percent signs and separators in both names. Exclude unrelated headers and form values. Test limits, disk failure, redirects and retries. |
| Lazy evaluation | Read both variables before and after completion. Check that a skipped log does no formatting and repeated reads reuse the final value. |
| Deployment | Test a missing build, an incompatible binary, a matched upgrade, reload during upload and rollback. Verify both normal access logs and upload events. |

### Release decision

Start with one upload location on a canary host. Confirm the chosen output formats, file limit, retention period and acceptable overhead against actual traffic. Verify that memory per active request stays bounded as file size grows and that inspection creates no new body files. Expand only after these checks pass.

**References** [NGINX command switches](https://nginx.org/en/docs/switches.html) · [Reload and upgrade behavior](https://nginx.org/en/docs/control.html)

# NGINX upload log module

> [!WARNING]
> **This module is not ready for use yet.**
> The project is still in the design stage. No installable NGINX module is available.

`ngx_http_upload_log_module` is a proposed dynamic C module for logging individual
files in multipart HTTP uploads while preserving the original request body.

## Planned features

- Streaming multipart inspection with bounded memory.
- Multiple files per request, including files larger than 5 GiB.
- Form field name, filename and exact payload size in bytes.
- JSON and compact text output.
- No additional body reads, file storage or checksums.
- Backend-independent operation.

## Example output

Each file has three values in a fixed order. `name` is the multipart form field
name, `filename` is the uploaded file's basename and `size` is the payload
size in bytes. In this request, two files share the `files` field and `extra`
contains a named empty file.

**JSON — `$upload_log_json`**

```json
[
  {"name":"files","filename":"big.bin","size":5368709120},
  {"name":"files","filename":"small.bin","size":3},
  {"name":"extra","filename":"empty.txt","size":0}
]
```

**Compact — `$upload_log_compact`**

```text
files:big.bin:5368709120;files:small.bin:3;extra:empty.txt:0
```

Compact entries use `name:filename:size` with semicolons only between files.

`$upload_loggable` is `1` only for a complete multipart body with at least one
named file. `$upload_log_status` reports the inspection outcome independently
of the backend response.

## Project status

Architecture proposal v0.4. The standalone parser and formatters have passed
separate tests. NGINX integration and Debian packaging are still planned.

See the [architecture document](docs/nginx-upload-log-architecture.md) for
implementation details, configuration and verification plans.

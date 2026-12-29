# NGINX upload log module

> [!WARNING]
> **This module is not ready for production use.** It is a working prototype.
> Build it from source for testing. There is no release package yet.

`ngx_http_upload_log_module` records the form field name, filename and size in
bytes of each file in a `multipart/form-data` request. It reads the body once
as NGINX forwards it, without changing the request or storing file contents.

## Usage

[Build and load the module](docs/build-and-install.md), then add this example
to the `http` block. It keeps the regular access log and writes one JSON array
per complete upload to a separate file.

```nginx
log_format uploads escape=none '$upload_log_json';

server {
    listen 127.0.0.1:8080;
    access_log logs/access.log combined;
    access_log logs/uploads.jsonl uploads if=$upload_loggable;

    location /upload/ {
        upload_log on;
        client_max_body_size 6g;
        proxy_http_version 1.1;
        proxy_request_buffering off;
        proxy_pass http://127.0.0.1:9000;
    }
}
```

One request with a 5 GiB file, a 3-byte file and a named empty file produces
the following log entry, expanded here for readability.

```json
[
  {"name":"files","filename":"big.bin","size":5368709120},
  {"name":"files","filename":"small.bin","size":3},
  {"name":"extra","filename":"empty.txt","size":0}
]
```

For compact text, use `$upload_log_compact` in the format instead.

```text
files:big.bin:5368709120;files:small.bin:3;extra:empty.txt:0
```

Use `$upload_log_status` to diagnose skipped uploads. A complete body does
not guarantee that the backend accepted the files.

## Documentation

- [Build, install and verify a local upload](docs/build-and-install.md)
  - [macOS](docs/build-and-install.md#macos) · [Native Windows](docs/build-and-install.md#windows) · [FreeBSD](docs/build-and-install.md#freebsd)
  - [Debian and Ubuntu](docs/build-and-install.md#debian-and-ubuntu) · [Fedora and RHEL](docs/build-and-install.md#fedora-and-rhel) · [Arch Linux](docs/build-and-install.md#arch-linux)
- [Module reference, configuration examples and limits](docs/ngx_http_upload_log_module.md)
- [Memory leak and code vulnerability report](docs/memory-and-security.md)
- [Automated tests](tests/README.md)
- [Architecture proposal](docs/nginx-upload-log-architecture.md)

# Build and install the upload log module

Use the [local installation](#local-installation) for evaluation. It keeps the
server, module and logs under `build/` and leaves any system NGINX untouched.
The [existing server](#existing-nginx-server) procedure is for a matching
test installation. There is no published Debian package yet.

## Build from source

Start in the module directory containing `config`, `Makefile` and `src/`.
Use a C11 compiler, GNU Make and a disposable, unpacked copy of the
[NGINX source](https://nginx.org/en/download.html). The build runs
`./configure` and `make` inside that source tree. The module uses the NGINX
API and the system C library. It requires no separate multipart or JSON library.

The following commands assume NGINX 1.30.9, the version used for local tests.
Change the source path to match your machine.

```sh
make test
make nginx NGINX_SRC=/path/to/nginx-1.30.9
build/nginx -V
```

The [Makefile](../Makefile) produces a matched pair.

| File | Purpose |
| --- | --- |
| `build/nginx` | Local test server with HTTP/2 enabled and the rewrite and gzip modules disabled. |
| `build/ngx_http_upload_log_module.so` | Dynamic module for that server. |

Run [the integration tests](../tests/README.md) with `make integration`.
Use `make check` for the full suite, including sanitizers and a 5 GiB loopback
upload. The suite requires Python 3.9 or newer, sanitizer support and curl
with HTTP/2 support for the HTTP/2 case.

## Local installation

Use the same shell for the following steps. Start with an unused prefix and
free loopback ports 8080 and 9000. If either port is busy, change 8080 in
both `listen` and the curl URL, or 9000 in both `proxy_pass` and the Python
backend. NGINX resolves relative module and log paths against the prefix
supplied with `-p`.

```sh
prefix="$PWD/build/demo"
mkdir -p "$prefix/conf" "$prefix/logs" "$prefix/modules"
install -m 755 build/ngx_http_upload_log_module.so "$prefix/modules/"
```

Save the complete [example configuration](ngx_http_upload_log_module.md#example-configuration)
as `build/demo/conf/nginx.conf`. Test the configuration and start only if
the test succeeds.

```sh
build/nginx -p "$prefix/" -c conf/nginx.conf -t &&
    build/nginx -p "$prefix/" -c conf/nginx.conf
```

### Send a test upload

The configuration forwards `POST /upload/` to `127.0.0.1:9000`. Use a local
backend that accepts multipart uploads. If you do not have one, run this
one-request Python backend in a second terminal. It accepts the small,
known-length request below, discards its body and exits.

```sh
python3 - <<'PY'
from http.server import BaseHTTPRequestHandler, HTTPServer

class Sink(BaseHTTPRequestHandler):
    def do_POST(self):
        size = int(self.headers.get("Content-Length", "0"))
        if not 0 < size <= 65536:
            self.send_error(400)
            return
        self.rfile.read(size)
        self.send_response(204)
        self.end_headers()

with HTTPServer(("127.0.0.1", 9000), Sink) as server:
    server.handle_request()
PY
```

In the first terminal, send two files and an ordinary field. The sample
backend returns HTTP 204. Only the files appear in the upload logs.

```sh
printf 'abc' > "$prefix/hello.txt"
touch "$prefix/empty.txt"
curl --noproxy '*' -i -F "files=@$prefix/hello.txt" \
    -F "files=@$prefix/empty.txt" -F 'note=example' \
    http://127.0.0.1:8080/upload/
tail -n 1 "$prefix/logs/uploads.jsonl"
tail -n 1 "$prefix/logs/uploads.log"
tail -n 1 "$prefix/logs/inspection.log"
```

The last three commands should print the following lines in order.

```text
[{"name":"files","filename":"hello.txt","size":3},{"name":"files","filename":"empty.txt","size":0}]
files:hello.txt:3;files:empty.txt:0
204 complete 1
```

Stop the local server when finished.

```sh
build/nginx -p "$prefix/" -c conf/nginx.conf -s quit
```

### Troubleshooting

| Symptom | Check |
| --- | --- |
| `dlopen()` fails | Check the module path, read permissions, CPU architecture and NGINX version. |
| Unknown directive or variable | Place `load_module` at the top level before `http`. Confirm the binary and configuration path with `-V` and `-t`. |
| HTTP 502 | Check that the backend is listening on port 9000. Restart the sample backend for each request. |
| HTTP 413 | Check `client_max_body_size` against the full request size, including multipart overhead. |
| No upload entry | Check [inspection status](ngx_http_upload_log_module.md#upload_log_status), the final location's access logs and whether the request handler reads the body. |

## Existing NGINX server

Use an isolated test server. The development binary above has its own build
options. A module built for it may fail to load into a packaged NGINX.

1. Run `nginx -V 2>&1` on the target. Record its version, architecture,
   package revision and configure arguments. Obtain the matching source
   and distribution patches.
2. In that source tree, reproduce the target's build options and add
   `--add-dynamic-module=/absolute/path/to/nginx-upload-log-module`.
   Retain `--with-compat` when the target uses it. Compatibility mode still
   requires the same NGINX version. Run `make modules`.
3. Install `objs/ngx_http_upload_log_module.so` into the target's module
   directory. The following example assumes a fresh installation using
   `/usr/lib/nginx/modules`. Use the target's actual directory and keep
   the previous binary and configuration for rollback.

```sh
sudo install -m 755 objs/ngx_http_upload_log_module.so /usr/lib/nginx/modules/
```

4. Add the following line once, before the `events` and `http` blocks of the
   main configuration. If the package already loads this module, skip this line.

```nginx
load_module /usr/lib/nginx/modules/ngx_http_upload_log_module.so;
```

5. Merge the [log formats and location settings](ngx_http_upload_log_module.md#example-configuration)
   into your existing `http` and `server` blocks. Keep the correct backend
   address and use log directories available to your service. For a Debian
   test host managed by systemd, validate with the service's NGINX binary
   and configuration before reloading.

```sh
sudo nginx -t && sudo systemctl reload nginx
```

Repeat the test upload against your test endpoint. To stop inspection, set
`upload_log off;` and reload after validation. To unload the module, remove
all configuration references to its directive and variables as well as its
`load_module` line. Test the restored configuration before reloading. Rebuild
and test a matching module before upgrading NGINX.

See the NGINX documentation for [build options](https://nginx.org/en/docs/configure.html),
[dynamic module compatibility](https://blog.nginx.org/blog/creating-installable-packages-dynamic-modules),
[`load_module`](https://nginx.org/en/docs/ngx_core_module.html#load_module)
and [command-line options](https://nginx.org/en/docs/switches.html).

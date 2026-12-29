# Build and install the upload log module

Build the server and module together for evaluation. Choose your
[prerequisites](#prerequisites), [get the source](#build-from-source) and
follow the steps for [macOS, Linux and FreeBSD](#macos-linux-and-freebsd)
or [native Windows](#native-windows). Both builds use the same
[local installation](#local-installation) under `build/` and leave any system
NGINX untouched. To use a packaged server, see [Existing NGINX server](#existing-nginx-server).

The module uses the NGINX API and the system C library. It needs no separate
multipart or JSON library. Both test builds enable HTTP/2 and disable the
rewrite and gzip modules, so you can build without PCRE and zlib.

## Prerequisites

The builds use a C11 compiler and GNU Make. Install the tools for your
system, then [build from source](#build-from-source) as a regular user.
Use a 64-bit system and a checkout path without spaces.

### macOS

Install the [Command Line Tools for Xcode](https://developer.apple.com/documentation/xcode/installing-the-command-line-tools/)
if they are missing. Wait for the installer to finish.

```sh
xcode-select --install
```

Check that `clang`, GNU Make and Python 3.9 or newer are available.

```sh
clang --version
make --version
python3 --version
```

### Windows

For [native NGINX for Windows](https://nginx.org/en/docs/windows.html),
install [MSYS2](https://www.msys2.org/) and open its
[CLANG64 terminal](https://www.msys2.org/docs/environments/) on x64 Windows.
Use this terminal throughout the guide. [Update MSYS2](https://www.msys2.org/docs/updating/)
first. If the terminal closes, reopen CLANG64 and repeat the update.

```sh
pacman -Syu
```

Install GNU Make and the [MinGW-w64 Clang toolchain](https://packages.msys2.org/packages/mingw-w64-clang-x86_64-clang).
Check that the compiler target is `x86_64-w64-windows-gnu`.

```sh
pacman -S --needed make git curl tar gzip python mingw-w64-clang-x86_64-clang
clang -dumpmachine
```

### Debian and Ubuntu

Use these commands on Debian 12 or newer and Ubuntu 22.04 or newer.
They also apply to these distributions under [WSL 2](https://learn.microsoft.com/en-us/windows/wsl/install)
when the target is Linux. For `nginx.exe`, use [Windows](#windows).

```sh
sudo apt-get update
sudo apt-get install build-essential ca-certificates curl git tar gzip python3
```

### Fedora and RHEL

Use these commands on Fedora and Red Hat Enterprise Linux (RHEL) 9 or newer.
On RHEL, enable access to the [BaseOS and AppStream repositories](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/9/html/package_manifest/repositories).

```sh
sudo dnf install gcc make git ca-certificates tar gzip python3 libxcrypt-devel libasan libubsan
command -v curl >/dev/null || sudo dnf install curl
```

### Arch Linux

On an up-to-date Arch Linux system, install the build tools and libraries.

```sh
sudo pacman -S --needed base-devel libxcrypt git curl ca-certificates python tar gzip
```

### FreeBSD

Use the base system's Clang and tar. Install GNU Make and the remaining
tools with [pkg](https://docs.freebsd.org/en/books/handbook/ports/) as root.
Run the remaining steps as a regular user in `sh`. GNU Make is named `gmake`
on FreeBSD.

```sh
pkg install gmake git curl python3
```

## Build from source

Start in the module checkout containing `config`, `Makefile` and `src/`.
If you need a checkout, clone it with LF line endings.

```sh
git -c core.autocrlf=false clone https://github.com/toecto/nginx-upload-log-module.git
cd nginx-upload-log-module
```

Download the [NGINX source archive](https://nginx.org/en/download.html)
into a fresh directory. The examples use NGINX 1.30.9. Keep the same shell
and choose one of the two builds below.

```sh
version=1.30.9
mkdir -p build
srcdir=$(mktemp -d "$PWD/build/nginx-src.XXXXXXXX")
curl -fSL "https://nginx.org/download/nginx-$version.tar.gz" -o "$srcdir/nginx.tar.gz"
tar -xzf "$srcdir/nginx.tar.gz" -C "$srcdir"
nginx_src="$srcdir/nginx-$version"
```

### macOS, Linux and FreeBSD

macOS, Debian, Ubuntu, Fedora, RHEL, Arch Linux and FreeBSD use the same
[Makefile](../Makefile). It configures NGINX inside the new source tree and
copies the server and dynamic module into `build/`.

```sh
make_cmd=make
if [ "$(uname -s)" = FreeBSD ]; then make_cmd=gmake; fi
"$make_cmd" nginx NGINX_SRC="$nginx_src"
build/nginx -V
"$make_cmd" check
```

The [full suite](../tests/README.md) runs C tests, AddressSanitizer,
UndefinedBehaviorSanitizer and live NGINX tests including a 5 GiB loopback
upload. It requires Python 3.9 or newer and compiler sanitizer support.
Check `curl --version` for `HTTP2`. Without it, the HTTP/2 test is skipped.

The build and full suite passed on macOS with NGINX 1.30.9. The Linux and
FreeBSD instructions have not been run on those systems. Continue to
[local installation](#local-installation).

### Native Windows

This experimental build produces a matched `nginx.exe` and Windows DLL.
NGINX names the DLL `ngx_http_upload_log_module.so`. Keep the filename and
use it with the executable built here. A Linux module cannot load into
`nginx.exe`. Compatibility with the prebuilt Windows ZIP is unverified.

In CLANG64, run the standalone tests and build the server first.
`--crossbuild=win32` selects the native Windows target explicitly. The
[Win32 build](https://github.com/nginx/nginx/blob/release-1.30.9/auto/os/win32)
creates `objs/libnginx.a`, which the module needs at link time. The relative
module path below assumes the source directory created above.

```sh
make test CC=clang
cd "$nginx_src"
./configure --crossbuild=win32 --prefix= --sbin-path=nginx.exe \
    --with-cc=clang --with-cc-opt=-DFD_SETSIZE=1024 \
    --with-compat --with-http_v2_module --without-http_rewrite_module \
    --without-http_gzip_module --add-dynamic-module=../../..
make -f objs/Makefile binary
```

Export the three tables that [NGINX looks up when loading a module](https://github.com/nginx/nginx/blob/release-1.30.9/src/core/nginx.c).
The default Clang linker command can omit `ngx_modules` and `ngx_module_names`.
Apply the export list only when linking the DLL.

```sh
printf '%s\n' EXPORTS 'ngx_modules DATA' 'ngx_module_names DATA' \
    'ngx_module_order DATA' > objs/upload_log.def
printf '%s\n' 'LINK = $(CC) objs/upload_log.def' | make -f objs/Makefile -f - modules
llvm-readobj --coff-exports objs/ngx_http_upload_log_module.so
cd ../../..
cp "$nginx_src/objs/nginx.exe" "$nginx_src/objs/ngx_http_upload_log_module.so" build/
build/nginx.exe -V
```

Check that all three names appear in the export list. The x64 files were
cross-compiled with LLVM-MinGW and their imports and exports checked.
Loading the DLL and serving requests on Windows remain unverified. Use
the configuration check and upload below to test both on a Windows host.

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
as `build/demo/conf/nginx.conf`. Keep the `load_module` line on all platforms.

On macOS, Linux and FreeBSD, test the configuration and start the server.

```sh
build/nginx -p "$prefix/" -c conf/nginx.conf -t &&
    build/nginx -p "$prefix/" -c conf/nginx.conf
```

On native Windows, use CLANG64 to pass a Windows path with forward slashes
and run the console application in the background.

```sh
win_prefix=$(cygpath -m "$prefix")
if build/nginx.exe -p "$win_prefix/" -c conf/nginx.conf -t; then
    build/nginx.exe -p "$win_prefix/" -c conf/nginx.conf &
fi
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

Stop the local server from the first terminal when finished.

```sh
if [ -n "${win_prefix:-}" ]; then
    build/nginx.exe -p "$win_prefix/" -c conf/nginx.conf -s quit
else
    build/nginx -p "$prefix/" -c conf/nginx.conf -s quit
fi
```

### Troubleshooting

| Symptom | Check |
| --- | --- |
| `dlopen()` or `LoadLibrary()` fails | Check the module path, read permissions, operating system, CPU architecture and NGINX version. |
| `GetProcAddress()` fails on Windows | Check the DLL exports and repeat the [native Windows build](#native-windows) with a fresh source directory. |
| Unknown directive or variable | Place `load_module` at the top level before `http`. Confirm the binary and configuration path with `-V` and `-t`. |
| HTTP 502 | Check that the backend is listening on port 9000. Restart the sample backend for each request. |
| HTTP 413 | Check `client_max_body_size` against the full request size, including multipart overhead. |
| No upload entry | Check [inspection status](ngx_http_upload_log_module.md#upload_log_status), the final location's access logs and whether the request handler reads the body. |

## Existing NGINX server

These steps apply to macOS, Linux and FreeBSD. Use an isolated test server.
The development binary above has its own build options. A module built for
it may fail to load into a packaged NGINX. There is no published Debian
package for this module yet.

1. Run `nginx -V 2>&1` on the target. Record its version, architecture,
   package revision and configure arguments. Obtain the matching source
   and distribution patches.
2. In that source tree, reproduce the target's build options and add
   `--add-dynamic-module=/absolute/path/to/nginx-upload-log-module`.
   Retain `--with-compat` when the target uses it. Compatibility mode still
   requires the same NGINX version. Run `make modules` (`gmake modules` on FreeBSD).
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

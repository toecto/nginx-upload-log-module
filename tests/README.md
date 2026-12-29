# Testing the upload log module

Run these commands from the project root. The standalone C tests use a reusable
64 KiB block to simulate a 5 GiB file. They require a C11 compiler.

```sh
make test
make sanitize
```

## Local NGINX integration

Use a disposable, unpacked NGINX source tree. The development build runs
`./configure` and `make` inside that tree, then copies the server and dynamic
module into the project's ignored `build/` directory. It does not install
anything. This configuration was tested with NGINX 1.30.9.

```sh
make nginx NGINX_SRC=/path/to/nginx-1.30.9
make integration
make check
```

Rebuild with `make nginx` after changing the module. The integration tests use
Python 3.9 or newer and temporary loopback ports for NGINX and a backend. The
HTTP/2 test requires curl with HTTP/2 support.

`make integration` checks buffered and streaming requests, internal redirects,
errors, byte-for-byte forwarding and log output. `make check` also runs both C
builds and streams the full README example through NGINX. The backend compares
the 5 GiB upload one block at a time. No large input file is required.

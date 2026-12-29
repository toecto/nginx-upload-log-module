# Memory leak and code vulnerability report

**29 December 2026 · Development build · macOS 26.7.3 on arm64**

**Result.** No leaked bytes were reported at any of four checkpoints during
5,100 uploads. The compiler and runtime checks below reported no memory
safety or undefined behavior findings in the exercised module code.
These results apply to the tested build and workload. They do not establish
that the module is free of vulnerabilities or ready for production.

## Scope

The review covers the [request body filter and variable getters](../src/ngx_http_upload_log_module.c),
[streaming parser](../src/observer.c) and [formatters](../src/upload_format.c).
NGINX 1.30.9 hosted the module. This report excludes vulnerability assessments
of NGINX, third-party dependencies and the operating system.

The tests used Apple Clang 21, a local backend and loopback networking. The
source snapshot is identified by the [digest below](#source-snapshot). The
implementation had no Git commit at the time of testing.

## Leak measurements

Apple's `leaks` reported zero leaks and zero leaked bytes at exit for both
standalone test executables. The live-server run then sent 5,100 small,
sequential multipart requests through one NGINX process. Each group of five
used three regular proxy requests, one buffered request and one internal
redirect. The test harness compared the bytes received by the backend with
the original request body. Both the diagnostic log and the conditional
upload log contained 5,100 records.

| Completed uploads | Resident memory | Live heap nodes | Reported heap size | Leaked bytes |
| ---: | ---: | ---: | ---: | ---: |
| 100 | 2,704 KiB | 342 | 266 KB | 0 |
| 1,100 | 2,704 KiB | 342 | 266 KB | 0 |
| 3,100 | 2,704 KiB | 342 | 266 KB | 0 |
| 5,100 | 2,704 KiB | 342 | 266 KB | 0 |

These are process-wide snapshots taken between batches. The node counts
describe allocations still live at each checkpoint. They do not measure
allocation churn or peak memory under concurrency. The separate 5 GiB test
verified streaming and file sizes. It was outside this 5,100-request run.

The standalone observer occupied 16,648 bytes on this platform. That figure
excludes NGINX buffers, request-pool overhead and formatted output. The
module keeps per-request state in the request pool. It retains the parser
state across buffer boundaries and allocates a completed list only for each
format requested. See the [fixed limits](ngx_http_upload_log_module.md#limits).

## Code security checks

| Area | Evidence | Result |
| --- | --- | --- |
| Memory and resource lifetime | Apple `leaks` on standalone programs and the live test server. Clang Static Analyzer with the malloc checker on all three C files. | Zero reported leaks. No analyzer diagnostics. |
| Runtime memory safety | AddressSanitizer and UndefinedBehaviorSanitizer on the standalone tests, then on a separate NGINX and module build with `NGX_DEBUG_PALLOC=1`. | All eight integration tests passed. No sanitizer report. The instrumented server exited with code 0. |
| Parser state and bounds | 499 split points, 498 block sizes and 496 incomplete prefixes. Tests include malformed and duplicate parameters, name and part limits, a simulated counter overflow and a named empty file. | Expected outcomes. Failed inspection suppressed partial lists. |
| Output handling | Exact capacity and short buffers, control bytes, quotes, delimiters, invalid UTF-8 and maximum unsigned 64-bit values. | Expected escaping, replacement and capacity errors. |
| Forwarding and logging | HTTP/1.1, HTTP/2, chunked and buffered bodies, disabled inspection, internal redirects, upstream errors and a streamed 5 GiB file followed by 3-byte and empty files. | Backend body checks passed. The large request matched both README outputs. |

### Interpretation and remaining work

- The module observes uploads. It does not authenticate clients, validate
  file contents or reject requests when inspection fails. Use backend
  controls for upload policy.
- Client-provided names may contain private information. Restrict log access.
  Use `escape=none` only with the module's preformatted lists or other values
  whose escaping is controlled.
- The results do not cover Debian/Linux builds, sustained concurrent traffic,
  allocation failure injection or a comprehensive independent security
  assessment. Repeat the measurements on the intended deployment build.

## Repeating the checks

Follow the [build guide](build-and-install.md) to create a matching local
server and module, then run the following from the repository root.

```sh
make check
leaks --noContent --atExit -- build/observer_test
leaks --noContent --atExit -- build/format_test
```

`make check` sanitizes the standalone tests and runs the integration suite
against the existing build. The additional instrumented server run required
a separate build of both NGINX and the module with
`-fsanitize=address,undefined` at compile and link time, plus
`-O1 -g -fno-omit-frame-pointer -DNGX_DEBUG_PALLOC=1` at compile time.
Apple's AddressSanitizer did not support leak detection on this platform,
so leak counts came from the separate macOS tool.

The live-server measurements were a separate manual run using the
[integration test harness](../tests/test_nginx.py). Keep the same test
process running for all batches. At each checkpoint, wait for requests to
finish and run the following against the test process ID.

```sh
ps -o rss= -p "$pid"
leaks -q --noContent "$pid"
```

## Source snapshot

Run this command from the project root to identify the five module files
used in this report. The digest includes file paths in the order shown.

```sh
shasum -a 256 src/ngx_http_upload_log_module.c src/observer.c src/observer.h \
    src/upload_format.c src/upload_format.h | shasum -a 256
```

Expected SHA-256 digest

```text
e703561d8daa19f5f5d9a61c780f308a7879d32ce9448fa41d1e56b13f6e7219
```

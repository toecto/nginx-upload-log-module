CC ?= cc
PYTHON ?= python3
WARN = -std=c11 -Isrc -Wall -Wextra -Wpedantic -Werror
SAN = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
CORE = src/observer.c src/upload_format.c
HEADERS = src/observer.h src/upload_format.h
TESTS = build/observer_test build/format_test

.PHONY: test sanitize nginx integration check check-module

test: $(TESTS)
	@for test in $^; do ./$$test || exit 1; done

sanitize: $(addsuffix -san,$(TESTS))
	@for test in $^; do ./$$test || exit 1; done

build:
	mkdir -p $@

build/%_test: tests/%_test.c $(CORE) $(HEADERS) | build
	$(CC) $(CFLAGS) $(WARN) -O2 $< $(CORE) -o $@

build/%_test-san: tests/%_test.c $(CORE) $(HEADERS) | build
	$(CC) $(CFLAGS) $(WARN) $(SAN) $< $(CORE) -o $@

# Use a disposable NGINX source tree. No installation or system configuration.
nginx: | build
	@test -n "$(NGINX_SRC)" || { echo 'Set NGINX_SRC to an unpacked NGINX source tree'; exit 1; }
	cd "$(NGINX_SRC)" && ./configure --prefix="$(CURDIR)/build/run" \
	    --with-compat --with-http_v2_module --without-http_rewrite_module \
	    --without-http_gzip_module --add-dynamic-module="$(CURDIR)"
	$(MAKE) -C "$(NGINX_SRC)"
	cp "$(NGINX_SRC)/objs/nginx" "$(NGINX_SRC)/objs/ngx_http_upload_log_module.so" build/

check-module: config src/ngx_http_upload_log_module.c $(CORE) $(HEADERS)
	@test -x build/nginx && test -f build/ngx_http_upload_log_module.so || \
	    { echo 'Build the test server first with make nginx NGINX_SRC=/path/to/nginx'; exit 1; }
	@for file in $^; do if test "$$file" -nt build/ngx_http_upload_log_module.so; then \
	    echo "Module is older than $$file. Rebuild with make nginx NGINX_SRC=/path/to/nginx"; exit 1; fi; done

integration: check-module
	$(PYTHON) tests/test_nginx.py

check: test sanitize check-module
	UPLOAD_LARGE_TEST=1 $(PYTHON) tests/test_nginx.py

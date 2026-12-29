#include <ngx_config.h>
#include <ngx_core.h>
#include <ngx_http.h>

#include "upload_format.h"

typedef struct {
    ngx_flag_t enabled;
} upload_conf_t;

typedef struct {
    struct mp_observer observer;
    ngx_str_t output[2];
} upload_ctx_t;

static ngx_int_t register_variables(ngx_conf_t *cf);
static ngx_int_t install_filter(ngx_conf_t *cf);
static void *create_conf(ngx_conf_t *cf);
static char *merge_conf(ngx_conf_t *cf, void *parent, void *child);

static ngx_command_t commands[] = {
    { ngx_string("upload_log"),
      NGX_HTTP_MAIN_CONF|NGX_HTTP_SRV_CONF|NGX_HTTP_LOC_CONF|NGX_CONF_FLAG,
      ngx_conf_set_flag_slot, NGX_HTTP_LOC_CONF_OFFSET,
      offsetof(upload_conf_t, enabled), NULL },
    ngx_null_command
};

static ngx_http_module_t module_ctx = {
    register_variables, install_filter,
    NULL, NULL, /* main */
    NULL, NULL, /* server */
    create_conf, merge_conf
};

ngx_module_t ngx_http_upload_log_module = {
    NGX_MODULE_V1,
    &module_ctx, commands, NGX_HTTP_MODULE,
    NULL, NULL, NULL, NULL, NULL, NULL, NULL,
    NGX_MODULE_V1_PADDING
};

static ngx_http_request_body_filter_pt next_body_filter;
static upload_ctx_t allocation_error = { .observer = { .status = MP_ERROR } };

static void *create_conf(ngx_conf_t *cf)
{
    upload_conf_t *conf = ngx_palloc(cf->pool, sizeof(*conf));
    if (conf)
        conf->enabled = NGX_CONF_UNSET;
    return conf;
}

static char *merge_conf(ngx_conf_t *cf, void *parent, void *child)
{
    upload_conf_t *prev = parent, *conf = child;
    ngx_conf_merge_value(conf->enabled, prev->enabled, 0);
    return NGX_CONF_OK;
}

/* Identity tag for the pool entry. The request pool owns all storage. */
static void upload_cleanup(void *data)
{
    (void)data;
}

static upload_ctx_t *find_ctx(ngx_http_request_t *r)
{
    upload_ctx_t *ctx = ngx_http_get_module_ctx(r, ngx_http_upload_log_module);
    if (ctx || !r->internal)
        return ctx;

    /* An internal redirect clears the fast pointer in r->ctx. */
    for (ngx_pool_cleanup_t *c = r->pool->cleanup; c; c = c->next) {
        if (c->handler == upload_cleanup) {
            ngx_http_set_ctx(r, c->data, ngx_http_upload_log_module);
            return c->data;
        }
    }
    return NULL;
}

static int encoded(ngx_http_request_t *r)
{
    for (ngx_list_part_t *part = &r->headers_in.headers.part; part; part = part->next) {
        ngx_table_elt_t *h = part->elts;
        for (ngx_uint_t i = 0; i < part->nelts; i++) {
            if (h[i].hash && h[i].key.len == sizeof("Content-Encoding") - 1 &&
                ngx_strncasecmp(h[i].key.data, (u_char *)"Content-Encoding",
                                h[i].key.len) == 0)
                return 1;
        }
    }
    return 0;
}

static upload_ctx_t *begin_request(ngx_http_request_t *r)
{
    upload_conf_t *conf = ngx_http_get_module_loc_conf(r, ngx_http_upload_log_module);
    ngx_table_elt_t *type = r->headers_in.content_type;
    if (!conf->enabled || !type ||
        !mp_is_form_data((char *)type->value.data, type->value.len))
        return NULL;

    ngx_pool_cleanup_t *entry = ngx_pool_cleanup_add(r->pool, sizeof(upload_ctx_t));
    if (entry == NULL) {
        ngx_http_set_ctx(r, &allocation_error, ngx_http_upload_log_module);
        return &allocation_error;
    }
    upload_ctx_t *ctx = entry->data;
    entry->handler = upload_cleanup;
    ngx_http_set_ctx(r, ctx, ngx_http_upload_log_module);
    ngx_memzero(ctx->output, sizeof(ctx->output));
    mp_start(&ctx->observer, (char *)type->value.data, type->value.len);
    if (encoded(r))
        mp_fail(&ctx->observer, MP_UNSUPPORTED);
    return ctx;
}

static ngx_int_t body_filter(ngx_http_request_t *r, ngx_chain_t *in)
{
    if (r == r->main) {
        upload_ctx_t *ctx = find_ctx(r);
        if (!ctx)
            ctx = begin_request(r);
        if (ctx) {
            struct mp_observer *s = &ctx->observer;
            for (ngx_chain_t *cl = in; cl && s->status == MP_READING; cl = cl->next) {
                ngx_buf_t *b = cl->buf;
                if (ngx_buf_in_memory(b) && b->last > b->pos)
                    mp_observe(s, b->pos, (size_t)(b->last - b->pos));
                else if (b->in_file && b->file_last > b->file_pos)
                    mp_fail(s, MP_UNSUPPORTED);
                if (b->last_buf)
                    mp_finish(s);
            }
        }
    }
    return next_body_filter(r, in);
}

static ngx_int_t install_filter(ngx_conf_t *cf)
{
    next_body_filter = ngx_http_top_request_body_filter;
    ngx_http_top_request_body_filter = body_filter;
    return NGX_OK;
}

static ngx_str_t empty[] = { ngx_string("[]"), ngx_string("") };
static ngx_str_t statuses[] = {
    [MP_READING] = ngx_string("incomplete"),
    [MP_COMPLETE] = ngx_string("complete"),
    [MP_INCOMPLETE] = ngx_string("incomplete"),
    [MP_MALFORMED] = ngx_string("malformed"),
    [MP_UNSUPPORTED] = ngx_string("unsupported"),
    [MP_LIMIT] = ngx_string("limit"),
    [MP_ERROR] = ngx_string("error")
};

static ngx_str_t file_list(ngx_http_request_t *r, upload_ctx_t *ctx,
                           enum upload_format format)
{
    if (!ctx || !mp_loggable(&ctx->observer))
        return empty[format];

    ngx_str_t *cached = &ctx->output[format];
    if (!cached->data) {
        size_t len = upload_format_files(&ctx->observer, format, NULL, 0);
        u_char *data = len <= UPLOAD_MAX_OUTPUT ? ngx_pnalloc(r->pool, len) : NULL;
        if (data && upload_format_files(&ctx->observer, format, (char *)data, len) == len) {
            cached->data = data;
            cached->len = len;
        } else {
            static time_t last_report;
            *cached = empty[format];
            if (last_report != ngx_time()) {
                last_report = ngx_time();
                ngx_log_error(NGX_LOG_ERR, r->connection->log, 0,
                              "could not format upload metadata");
            }
        }
    }
    return *cached;
}

enum { LOGGABLE = UPLOAD_COMPACT + 1, STATUS };

static ngx_int_t get_variable(ngx_http_request_t *r, ngx_http_variable_value_t *v,
                              uintptr_t id)
{
    upload_ctx_t *ctx = r == r->main ? find_ctx(r) : NULL;
    ngx_str_t value;
    *v = ngx_http_variable_null_value;
    if (id == STATUS) {
        if (!ctx) {
            v->valid = 0;
            v->not_found = 1;
            return NGX_OK;
        }
        value = statuses[ctx->observer.status];
    } else if (id == LOGGABLE) {
        value.len = 1;
        value.data = (u_char *)((ctx && mp_loggable(&ctx->observer)) ? "1" : "0");
    } else {
        value = file_list(r, ctx, (enum upload_format)id);
    }
    v->data = value.data;
    v->len = value.len;
    return NGX_OK;
}

static ngx_int_t register_variables(ngx_conf_t *cf)
{
    static ngx_str_t names[] = {
        [UPLOAD_JSON] = ngx_string("upload_log_json"),
        [UPLOAD_COMPACT] = ngx_string("upload_log_compact"),
        [LOGGABLE] = ngx_string("upload_loggable"),
        [STATUS] = ngx_string("upload_log_status")
    };
    for (ngx_uint_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        ngx_http_variable_t *v = ngx_http_add_variable(cf, &names[i], NGX_HTTP_VAR_NOCACHEABLE);
        if (!v)
            return NGX_ERROR;
        v->get_handler = get_variable;
        v->data = i;
    }
    return NGX_OK;
}

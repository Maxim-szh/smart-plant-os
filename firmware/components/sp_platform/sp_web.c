#include "sp_web.h"
#include "sp_sessions.h"
#include "sp_text.h"
#include "sp_web_address.h"
#include "sdkconfig.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#if CONFIG_IDF_TARGET_ESP32S3
#include "esp_https_server.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
extern const uint8_t page_start[] asm("_binary_index_html_start");
extern const uint8_t page_end[] asm("_binary_index_html_end");
extern const uint8_t app_start[] asm("_binary_app_js_start");
extern const uint8_t app_end[] asm("_binary_app_js_end");
extern const uint8_t script_start[] asm("_binary_live_js_start");
extern const uint8_t script_end[] asm("_binary_live_js_end");
extern const uint8_t setup_start[] asm("_binary_setup_html_start");
extern const uint8_t setup_end[] asm("_binary_setup_html_end");
extern const uint8_t setup_js_start[] asm("_binary_setup_js_start");
extern const uint8_t setup_js_end[] asm("_binary_setup_js_end");
extern const uint8_t pairing_js_start[] asm("_binary_pairing_js_start");
extern const uint8_t pairing_js_end[] asm("_binary_pairing_js_end");
extern const uint8_t api_js_start[] asm("_binary_api_js_start");
extern const uint8_t api_js_end[] asm("_binary_api_js_end");
extern const uint8_t style_start[] asm("_binary_style_css_start");
extern const uint8_t style_end[] asm("_binary_style_css_end");
#ifdef CONFIG_SP_WEB_DEMO
extern const uint8_t demo_start[] asm("_binary_demo_html_start");
extern const uint8_t demo_end[] asm("_binary_demo_html_end");
extern const uint8_t demo_js_start[] asm("_binary_demo_js_start");
extern const uint8_t demo_js_end[] asm("_binary_demo_js_end");
#endif
extern const uint8_t updates_start[] asm("_binary_updates_js_start");
extern const uint8_t updates_end[] asm("_binary_updates_js_end");
extern const uint8_t system_js_start[] asm("_binary_system_js_start");
extern const uint8_t system_js_end[] asm("_binary_system_js_end");
extern const uint8_t manifest_webmanifest_start[] asm("_binary_manifest_webmanifest_start");
extern const uint8_t manifest_webmanifest_end[] asm("_binary_manifest_webmanifest_end");
extern const uint8_t icon_192_png_start[] asm("_binary_icon_192_png_start");
extern const uint8_t icon_192_png_end[] asm("_binary_icon_192_png_end");
extern const uint8_t icon_512_png_start[] asm("_binary_icon_512_png_start");
extern const uint8_t icon_512_png_end[] asm("_binary_icon_512_png_end");
extern const uint8_t apple_touch_icon_png_start[] asm("_binary_apple_touch_icon_png_start");
extern const uint8_t apple_touch_icon_png_end[] asm("_binary_apple_touch_icon_png_end");
extern const uint8_t plant_data_js_start[] asm("_binary_plant_data_js_start");
extern const uint8_t plant_data_js_end[] asm("_binary_plant_data_js_end");
extern const uint8_t garden_js_start[] asm("_binary_garden_js_start");
extern const uint8_t garden_js_end[] asm("_binary_garden_js_end");
extern const uint8_t boot_js_start[] asm("_binary_boot_js_start");
extern const uint8_t boot_js_end[] asm("_binary_boot_js_end");
extern const uint8_t care_js_start[] asm("_binary_care_js_start");
extern const uint8_t care_js_end[] asm("_binary_care_js_end");
extern const uint8_t home_js_start[] asm("_binary_home_js_start");
extern const uint8_t home_js_end[] asm("_binary_home_js_end");
extern const uint8_t faces_css_start[] asm("_binary_faces_css_start");
extern const uint8_t faces_css_end[] asm("_binary_faces_css_end");
extern const uint8_t onest_latin_woff2_start[] asm("_binary_onest_latin_woff2_start");
extern const uint8_t onest_latin_woff2_end[] asm("_binary_onest_latin_woff2_end");
extern const uint8_t onest_cyrillic_woff2_start[] asm("_binary_onest_cyrillic_woff2_start");
extern const uint8_t onest_cyrillic_woff2_end[] asm("_binary_onest_cyrillic_woff2_end");
extern const uint8_t literata_latin_woff2_start[] asm("_binary_literata_latin_woff2_start");
extern const uint8_t literata_latin_woff2_end[] asm("_binary_literata_latin_woff2_end");
extern const uint8_t literata_cyrillic_woff2_start[] asm("_binary_literata_cyrillic_woff2_start");
extern const uint8_t literata_cyrillic_woff2_end[] asm("_binary_literata_cyrillic_woff2_end");
extern const uint8_t plants_js_start[] asm("_binary_plants_js_start");
extern const uint8_t plants_js_end[] asm("_binary_plants_js_end");
extern const uint8_t views_js_start[] asm("_binary_views_js_start");
extern const uint8_t views_js_end[] asm("_binary_views_js_end");
extern const uint8_t network_js_start[] asm("_binary_network_js_start");
extern const uint8_t network_js_end[] asm("_binary_network_js_end");
#include "sp_http_assets.h"
#include "sp_web_assets.h"
static const char *asset_csp(bool demo) {
    return demo ? "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; connect-src "
                  "'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"
                : "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; connect-src "
                  "'self' https://api.github.com; frame-ancestors 'none'; base-uri 'none'; form-action 'self'";
}
static esp_err_t send_asset(httpd_req_t *r, const uint8_t *data, size_t size) {
    const sp_web_asset_t *asset = NULL;
    for (unsigned i = 0; i < sizeof(sp_web_assets) / sizeof(sp_web_assets[0]); i++)
        if (sp_web_assets[i].raw == data) {
            asset = &sp_web_assets[i];
            break;
        }
    if (!asset)
        return httpd_resp_send(r, (const char *)data, size);
    char accept[160], condition[256];
    bool gzip = asset->gzip &&
                httpd_req_get_hdr_value_str(r, "Accept-Encoding", accept, sizeof(accept)) == ESP_OK &&
                sp_http_accepts_gzip(accept);
    const char *tag = gzip ? asset->gzip_tag : asset->raw_tag;
    httpd_resp_set_hdr(r, "Cache-Control", "public, no-cache");
    httpd_resp_set_hdr(r, "ETag", tag);
    httpd_resp_set_hdr(r, "Vary", "Accept-Encoding");
    if (httpd_req_get_hdr_value_str(r, "If-None-Match", condition, sizeof(condition)) == ESP_OK &&
        sp_http_etag_matches(condition, tag)) {
        /* IDF 5.3 resp_send always emits Content-Length: 0, invalid for a
           non-empty cached representation. Send a body-free 304 without CL. */
        bool demo = false;
#ifdef CONFIG_SP_WEB_DEMO
        demo = data == demo_start;
#endif
        char header[512];
        int n = snprintf(
            header, sizeof(header),
            "HTTP/1.1 304 Not Modified\r\nCache-Control: public, no-cache\r\nETag: %s\r\nVary: "
            "Accept-Encoding\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: %s\r\n\r\n",
            tag, asset_csp(demo));
        if (n < 0 || (size_t)n >= sizeof(header))
            return ESP_FAIL;
        for (size_t sent = 0; sent < (size_t)n;) {
            int count = httpd_send(r, header + sent, n - sent);
            if (count <= 0)
                return ESP_FAIL;
            sent += (size_t)count;
        }
        return ESP_OK;
    }
    if (gzip) {
        httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
        return httpd_resp_send(r, (const char *)asset->gzip, asset->gzip_size);
    }
    return httpd_resp_send(r, (const char *)data, size);
}
static QueueHandle_t incoming, outgoing;
static char password[65];
static sp_sessions_t sessions;
static int64_t attempt_window;
static unsigned attempts;
static uint32_t serial;

#ifdef CONFIG_SP_WEB_LOCAL_HTTP
#define SP_WEB_SCHEME "http"
#define SP_WEB_DEFAULT_PORT ":80"
#define SP_WEB_COOKIE "sp_http_session"
#define SP_WEB_COOKIE_SECURITY ""
#else
#define SP_WEB_SCHEME "https"
#define SP_WEB_DEFAULT_PORT ":443"
#define SP_WEB_COOKIE "sp_session"
#define SP_WEB_COOKIE_SECURITY "; Secure"
#endif

static bool origin_allowed(httpd_req_t *r) {
    size_t origin_len = httpd_req_get_hdr_value_len(r, "Origin");
    if (!origin_len)
        return true;
    char origin[96], host[64], expected[80];
    if (origin_len >= sizeof(origin) ||
        httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof(origin)) != ESP_OK ||
        httpd_req_get_hdr_value_str(r, "Host", host, sizeof(host)) != ESP_OK)
        return false;
    size_t host_len = strlen(host);
    size_t port_len = strlen(SP_WEB_DEFAULT_PORT);
    if (host_len > port_len && !strcmp(host + host_len - port_len, SP_WEB_DEFAULT_PORT))
        host[host_len - port_len] = 0;
    if (snprintf(expected, sizeof(expected), SP_WEB_SCHEME "://%s", host) >= (int)sizeof(expected))
        return false;
    return !strcmp(origin, expected);
}
typedef struct {
    uint32_t id;
    int status;
    char *json;
} response_t;
static char *setting(nvs_handle_t h, const char *name) {
    size_t size = 0;
    if (nvs_get_str(h, name, NULL, &size) != ESP_OK || size > 8192)
        return NULL;
    char *p = malloc(size);
    if (p && nvs_get_str(h, name, p, &size) != ESP_OK) {
        free(p);
        p = NULL;
    }
    return p;
}
bool sp_web_ap(unsigned channel) {
    nvs_handle_t h;
    if (nvs_open("web", NVS_READONLY, &h) != ESP_OK)
        return false;
    char *admin = setting(h, "admin");
    size_t ap_size = 0;
    bool legacy = nvs_get_str(h, "ap_pass", NULL, &ap_size) == ESP_ERR_NVS_NOT_FOUND;
    char *ap_pass = legacy ? NULL : setting(h, "ap_pass");
    nvs_close(h);
    size_t admin_len = admin ? strlen(admin) : 0;
    bool valid = admin && (admin_len == 32 || admin_len == 64) &&
                 (legacy || (ap_pass && strlen(ap_pass) >= 8 && strlen(ap_pass) <= 63));
    if (valid) {
        wifi_config_t c = {0};
        snprintf((char *)c.ap.ssid, sizeof(c.ap.ssid), "SmartPlantOS");
        snprintf((char *)c.ap.password, sizeof(c.ap.password), "%s", ap_pass ? ap_pass : SP_SETUP_AP_PASSWORD);
        c.ap.channel = channel;
        c.ap.max_connection = 3;
        c.ap.authmode = WIFI_AUTH_WPA2_PSK;
        valid = esp_netif_create_default_wifi_ap() && esp_wifi_set_mode(WIFI_MODE_APSTA) == ESP_OK &&
                esp_wifi_set_config(WIFI_IF_AP, &c) == ESP_OK;
        if (valid)
            snprintf(password, sizeof(password), "%s", admin);
    }
    free(admin);
    free(ap_pass);
    if (!valid)
        (void)esp_wifi_set_mode(WIFI_MODE_STA);
    return valid;
}
static bool equal(const char *a, const char *b) {
    size_t len = strlen(a);
    if (len != strlen(b) || (len != 32 && len != 64))
        return false;
    unsigned diff = 0;
    for (size_t i = 0; i < len; i++)
        diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return !diff;
}
static esp_err_t send_json(httpd_req_t *r, int status, const char *s) {
    char code[24];
    snprintf(code, sizeof(code), "%d Response", status);
    httpd_resp_set_status(r, code);
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    return httpd_resp_sendstr(r, s);
}
static esp_err_t fail(httpd_req_t *r, int status, const char *why) {
    char text[180];
    snprintf(text, sizeof(text), "{\"schema_version\":1,\"error\":{\"code\":\"%s\",\"message\":\"%s\"}}", why,
             why);
    return send_json(r, status, text);
}
static bool body(httpd_req_t *r, char *out) {
    if (r->content_len > SP_API_BODY_MAX)
        return false;
    size_t n = 0;
    while (n < r->content_len) {
        int got = httpd_req_recv(r, out + n, r->content_len - n);
        if (got <= 0)
            return false;
        n += (size_t)got;
    }
    if (memchr(out, 0, n))
        return false;
    out[n] = 0;
    return true;
}
/* Decide by the accepted socket, never by an untrusted Host header.
 * The setup AP always serves the wizard, including during recovery. */
static bool home_interface(httpd_req_t *r) {
    struct sockaddr_storage local = {0};
    socklen_t length = sizeof(local);
    esp_netif_ip_info_t ip = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!sta || esp_netif_get_ip_info(sta, &ip) != ESP_OK || !ip.ip.addr ||
        getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&local, &length) != 0)
        return false;
    if (local.ss_family == AF_INET && length >= sizeof(struct sockaddr_in)) {
        const struct sockaddr_in *v4 = (const struct sockaddr_in *)&local;
        return sp_web_home_address((const uint8_t *)&v4->sin_addr, 4, (const uint8_t *)&ip.ip.addr);
    }
#if CONFIG_LWIP_IPV6
    if (local.ss_family == AF_INET6 && length >= sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)&local;
        return sp_web_home_address((const uint8_t *)&v6->sin6_addr, 16, (const uint8_t *)&ip.ip.addr);
    }
#endif
    return false;
}
#ifndef CONFIG_SP_WEB_LOCAL_HTTP
/* Never accept a grant previously sent over plain HTTP, including via Bearer. */
static int browser_load(void *ctx, void *out, size_t size) {
    (void)ctx;
    nvs_handle_t h;
    esp_err_t e = nvs_open("web_access", NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND)
        return 0;
    if (e != ESP_OK)
        return -1;
    size_t n = size;
    e = nvs_get_blob(h, "tls_v2", out, &n);
    nvs_close(h);
    return e == ESP_ERR_NVS_NOT_FOUND ? 0 : e == ESP_OK && n == size ? 1 : -1;
}
static bool browser_save(void *ctx, const void *data, size_t size) {
    (void)ctx;
    nvs_handle_t h;
    if (nvs_open("web_access", NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool ok = nvs_set_blob(h, "tls_v2", data, size) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
#endif
static void browser_random(void *ctx, void *out, size_t size) {
    (void)ctx;
    esp_fill_random(out, size);
}
static int browser_auth(httpd_req_t *r, uint64_t now) {
    char auth[80], cookie[512];
    int slot = -1;
    if (httpd_req_get_hdr_value_str(r, "Authorization", auth, sizeof(auth)) == ESP_OK &&
        !strncmp(auth, "Bearer ", 7))
        slot = sp_sessions_check(&sessions, auth + 7, now);
    if (slot >= 0)
        return slot;
    if (httpd_req_get_hdr_value_str(r, "Cookie", cookie, sizeof(cookie)) != ESP_OK)
        return -1;
    for (char *p = cookie; *p;) {
        while (*p == ' ' || *p == ';')
            p++;
        char *end = strchr(p, ';');
        if (end)
            *end = 0;
        if (!strncmp(p, SP_WEB_COOKIE "=", sizeof(SP_WEB_COOKIE)))
            slot = sp_sessions_check(&sessions, p + sizeof(SP_WEB_COOKIE), now);
        if (slot >= 0 || !end)
            break;
        p = end + 1;
    }
    return slot;
}
/* ESP-IDF retains header pointers until send; the caller owns this request-scope buffer. */
static void browser_cookie(httpd_req_t *r, const char *secret, unsigned age, char cookie[180]) {
    snprintf(cookie, 180, SP_WEB_COOKIE "=%s; Path=/; Max-Age=%u; HttpOnly" SP_WEB_COOKIE_SECURITY "; SameSite=Strict", secret,
             age);
    httpd_resp_set_hdr(r, "Set-Cookie", cookie);
}
static esp_err_t object_reply(httpd_req_t *r, cJSON *o) {
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!text)
        return fail(r, 503, "busy");
    esp_err_t e = send_json(r, 200, text);
    free(text);
    return e;
}
static esp_err_t browser_manage(httpd_req_t *r, const char *body, int current, uint64_t now,
                                char cookie_header[180]) {
    if (r->method == HTTP_GET && !strcmp(r->uri, "/api/v1/sessions")) {
        cJSON *out = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(out, "devices");
        cJSON_AddNumberToObject(out, "schema_version", 1);
        cJSON_AddBoolToObject(out, "persistent_available", sessions.persistent_ready);
        for (unsigned i = 0; i < SP_TRUSTED_MAX + SP_TEMP_MAX; i++) {
            const sp_browser_grant_t *g = sp_sessions_grant(&sessions, i);
            if (!g->id[0] || (i >= SP_TRUSTED_MAX && now >= sessions.until[i - SP_TRUSTED_MAX]))
                continue;
            cJSON *row = cJSON_CreateObject();
            cJSON_AddStringToObject(row, "id", g->id);
            cJSON_AddStringToObject(row, "name", g->name);
            cJSON_AddBoolToObject(row, "trusted", i < SP_TRUSTED_MAX);
            cJSON_AddBoolToObject(row, "current", (int)i == current);
            if (i < SP_TRUSTED_MAX)
                cJSON_AddNullToObject(row, "expires_in");
            else
                cJSON_AddNumberToObject(row, "expires_in", (sessions.until[i - SP_TRUSTED_MAX] - now) / 1000);
            cJSON_AddItemToArray(list, row);
        }
        return object_reply(r, out);
    }
    if (r->method == HTTP_DELETE && !strcmp(r->uri, "/api/v1/session")) {
        if (!sp_sessions_revoke(&sessions, (unsigned)current))
            return fail(r, 503, "storage_fault");
        browser_cookie(r, "", 0, cookie_header);
        return send_json(r, 200, "{\"schema_version\":1}");
    }
    if (r->method == HTTP_DELETE && !strcmp(r->uri, "/api/v1/sessions")) {
        cJSON *j = cJSON_ParseWithOpts(body, NULL, true);
        bool confirmed = cJSON_IsObject(j) && cJSON_GetArraySize(j) == 1 &&
                         cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "confirm"));
        cJSON_Delete(j);
        if (!confirmed)
            return fail(r, 422, "confirmation_required");
        if (!sp_sessions_clear(&sessions))
            return fail(r, 503, "storage_fault");
        browser_cookie(r, "", 0, cookie_header);
        return send_json(r, 200, "{\"schema_version\":1,\"current_revoked\":true}");
    }
    if (strncmp(r->uri, "/api/v1/sessions/", 17))
        return fail(r, 405, "method_not_allowed");
    const char *id = r->uri + strlen("/api/v1/sessions/");
    unsigned slot = SP_TRUSTED_MAX + SP_TEMP_MAX;
    for (unsigned i = 0; i < SP_TRUSTED_MAX + SP_TEMP_MAX; i++)
        if (!strcmp(sp_sessions_grant(&sessions, i)->id, id))
            slot = i;
    if (slot == SP_TRUSTED_MAX + SP_TEMP_MAX)
        return fail(r, 404, "device_not_found");
    if (r->method == HTTP_DELETE) {
        if (!sp_sessions_revoke(&sessions, slot))
            return fail(r, 503, "storage_fault");
        if ((int)slot == current)
            browser_cookie(r, "", 0, cookie_header);
        return send_json(r, 200,
                         (int)slot == current ? "{\"schema_version\":1,\"current_revoked\":true}"
                                              : "{\"schema_version\":1,\"current_revoked\":false}");
    }
    if (r->method == HTTP_PUT) {
        cJSON *j = cJSON_ParseWithOpts(body, NULL, true);
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "name"));
        bool valid = !strstr(body, "\\u0000") && cJSON_IsObject(j) && cJSON_GetArraySize(j) == 1 && name &&
                     sp_text_valid(name, 1, 48);
        bool ok = valid && sp_sessions_rename(&sessions, slot, name);
        cJSON_Delete(j);
        return ok ? send_json(r, 200, "{\"schema_version\":1}")
                  : fail(r, valid ? 503 : 422, valid ? "storage_fault" : "device_name_invalid");
    }
    return fail(r, 405, "method_not_allowed");
}
static esp_err_t handle(httpd_req_t *r) {
    char cookie_header[180];
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    bool demo_request = r->method == HTTP_GET && (!strcmp(r->uri, "/demo") || !strcmp(r->uri, "/demo.html"));
    httpd_resp_set_hdr(r, "Content-Security-Policy", asset_csp(demo_request));
#ifdef CONFIG_SP_WEB_DEMO
    if (demo_request) {
        httpd_resp_set_type(r, "text/html; charset=utf-8");
        return send_asset(r, demo_start, demo_end - demo_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/demo.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, demo_js_start, demo_js_end - demo_js_start);
    }
#else
    if (demo_request || !strcmp(r->uri, "/demo.js"))
        return fail(r, 404, "not_found");
#endif
    if (r->method == HTTP_GET && !strcmp(r->uri, "/api.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, api_js_start, api_js_end - api_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/style.css")) {
        httpd_resp_set_type(r, "text/css; charset=utf-8");
        return send_asset(r, style_start, style_end - style_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/setup")) {
        httpd_resp_set_type(r, "text/html; charset=utf-8");
        return send_asset(r, setup_start, setup_end - setup_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/setup.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, setup_js_start, setup_js_end - setup_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/")) {
        if (!home_interface(r)) {
            httpd_resp_set_hdr(r, "Cache-Control", "no-store");
            httpd_resp_set_status(r, "303 See Other");
            httpd_resp_set_hdr(r, "Location", "/setup");
            return httpd_resp_sendstr(r, "");
        }
        httpd_resp_set_type(r, "text/html; charset=utf-8");
        return send_asset(r, page_start, page_end - page_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/live.js")) {
        httpd_resp_set_type(r, "application/javascript");
        return send_asset(r, script_start, script_end - script_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/pairing.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, pairing_js_start, pairing_js_end - pairing_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/app.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, app_start, app_end - app_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/updates.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, updates_start, updates_end - updates_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/system.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, system_js_start, system_js_end - system_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/manifest.webmanifest")) {
        httpd_resp_set_type(r, "application/manifest+json; charset=utf-8");
        return send_asset(r, manifest_webmanifest_start,
                          manifest_webmanifest_end - manifest_webmanifest_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/icon-192.png")) {
        httpd_resp_set_type(r, "image/png");
        return send_asset(r, icon_192_png_start, icon_192_png_end - icon_192_png_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/icon-512.png")) {
        httpd_resp_set_type(r, "image/png");
        return send_asset(r, icon_512_png_start, icon_512_png_end - icon_512_png_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/apple-touch-icon.png")) {
        httpd_resp_set_type(r, "image/png");
        return send_asset(r, apple_touch_icon_png_start,
                          apple_touch_icon_png_end - apple_touch_icon_png_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/plant-data.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, plant_data_js_start, plant_data_js_end - plant_data_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/garden.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, garden_js_start, garden_js_end - garden_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/boot.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, boot_js_start, boot_js_end - boot_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/care.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, care_js_start, care_js_end - care_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/home.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, home_js_start, home_js_end - home_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/fonts/faces.css")) {
        httpd_resp_set_type(r, "text/css; charset=utf-8");
        return send_asset(r, faces_css_start, faces_css_end - faces_css_start);
    }
#define FONT_ROUTE(name, path)                                                                               \
    if (r->method == HTTP_GET && !strcmp(r->uri, path)) {                                                    \
        httpd_resp_set_type(r, "font/woff2");                                                                \
        return send_asset(r, name##_start, name##_end - name##_start);                                       \
    }
    FONT_ROUTE(onest_latin_woff2, "/fonts/onest-latin.woff2")
    FONT_ROUTE(onest_cyrillic_woff2, "/fonts/onest-cyrillic.woff2")
    FONT_ROUTE(literata_latin_woff2, "/fonts/literata-latin.woff2")
    FONT_ROUTE(literata_cyrillic_woff2, "/fonts/literata-cyrillic.woff2")
#undef FONT_ROUTE
    if (r->method == HTTP_GET && !strcmp(r->uri, "/plants.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, plants_js_start, plants_js_end - plants_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/views.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, views_js_start, views_js_end - views_js_start);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/network.js")) {
        httpd_resp_set_type(r, "application/javascript; charset=utf-8");
        return send_asset(r, network_js_start, network_js_end - network_js_start);
    }
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    if (!origin_allowed(r))
        return fail(r, 403, "origin_rejected");
    if (r->method != HTTP_GET && r->method != HTTP_DELETE) {
        char type[48];
        if (httpd_req_get_hdr_value_str(r, "Content-Type", type, sizeof(type)) != ESP_OK ||
            strcmp(type, "application/json"))
            return fail(r, 415, "json_required");
    }
    sp_api_request_t *q = calloc(1, sizeof(*q));
    if (!q)
        return fail(r, 503, "busy");
    if (!body(r, q->body)) {
        free(q);
        return fail(r, 400, "invalid_body");
    }
    int64_t now = esp_timer_get_time() / 1000;
    if (r->method == HTTP_POST && !strcmp(r->uri, "/api/v1/session")) {
        if (now - attempt_window >= 60000) {
            attempt_window = now;
            attempts = 0;
        }
        if (attempts++ >= 5) {
            free(q);
            return fail(r, 429, "login_rate_limit");
        }
        cJSON *j = cJSON_ParseWithOpts(q->body, NULL, true);
        const char *p = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "password"));
        const cJSON *remember_item = cJSON_GetObjectItemCaseSensitive(j, "remember"),
                    *name_item = cJSON_GetObjectItemCaseSensitive(j, "device_name");
        bool remember = cJSON_IsTrue(remember_item);
#ifdef CONFIG_SP_WEB_LOCAL_HTTP
        remember = false;
#endif
        const char *name = name_item ? cJSON_GetStringValue(name_item) : "Мой браузер";
        bool fields = cJSON_IsObject(j) &&
                      cJSON_GetArraySize(j) == 1 + (remember_item ? 1 : 0) + (name_item ? 1 : 0) &&
                      (!remember_item || cJSON_IsBool(remember_item)) && name && sp_text_valid(name, 1, 48) &&
                      !strstr(q->body, "\\u0000");
        bool ok = fields && p && equal(p, password);
        if (!ok) {
            cJSON_Delete(j);
            free(q);
            return fail(r, fields ? 401 : 400, fields ? "unauthorized" : "invalid_body");
        }
        char secret[65] = {0};
        int slot = -1, previous = browser_auth(r, (uint64_t)now);
        ok = sp_sessions_issue(&sessions, remember, name, previous, (uint64_t)now, secret, &slot);
        cJSON_Delete(j);
        free(q);
        if (!ok)
            return fail(r, 503, "sessions_unavailable");
        unsigned lifetime = remember ? SP_BROWSER_COOKIE_SECONDS : 900;
        browser_cookie(r, secret, lifetime, cookie_header);
        cJSON *result = cJSON_CreateObject();
        cJSON_AddNumberToObject(result, "schema_version", 1);
        if (remember)
            cJSON_AddNullToObject(result, "token");
        else
            cJSON_AddStringToObject(result, "token", secret);
        cJSON_AddNumberToObject(result, "expires_in", lifetime);
        cJSON_AddBoolToObject(result, "trusted", remember);
        memset(secret, 0, sizeof(secret));
        return object_reply(r, result);
    }
    int current = browser_auth(r, (uint64_t)now);
    if (current < 0) {
        free(q);
        return fail(r, 401, "unauthorized");
    }
    if (!strcmp(r->uri, "/api/v1/session") || !strcmp(r->uri, "/api/v1/sessions") ||
        !strncmp(r->uri, "/api/v1/sessions/", 17)) {
        esp_err_t e = browser_manage(r, q->body, current, (uint64_t)now, cookie_header);
        free(q);
        return e;
    }
    if (strlen(r->uri) >= sizeof(q->path)) {
        free(q);
        return fail(r, 414, "path_too_long");
    }
    strcpy(q->path, r->uri);
    snprintf(q->method, sizeof(q->method), "%s",
             r->method == HTTP_GET    ? "GET"
             : r->method == HTTP_POST ? "POST"
             : r->method == HTTP_PUT  ? "PUT"
                                      : "DELETE");
    if (httpd_req_get_hdr_value_len(r, "If-Match") &&
        httpd_req_get_hdr_value_str(r, "If-Match", q->if_match, sizeof(q->if_match)) != ESP_OK) {
        free(q);
        return fail(r, 400, "invalid_revision");
    }
    q->id = ++serial;
    if (!q->id)
        q->id = ++serial;
    uint32_t id = q->id;
    response_t previous;
    while (xQueueReceive(outgoing, &previous, 0) == pdTRUE)
        free(previous.json);
    bool queued = xQueueSend(incoming, q, 0) == pdTRUE;
    free(q);
    if (!queued)
        return fail(r, 503, "busy");
    int64_t deadline = now + 1000;
    while (esp_timer_get_time() / 1000 < deadline) {
        response_t result;
        if (xQueueReceive(outgoing, &result, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (result.id != id) {
                free(result.json);
                continue;
            }
            esp_err_t err = send_json(r, result.status, result.json);
            free(result.json);
            return err;
        }
    }
    return fail(r, 503, "request_outcome_unknown");
}
bool sp_web_start(void) {
    if (!password[0])
        return false;
    sp_sessions_io_t io = {.random = browser_random};
#ifndef CONFIG_SP_WEB_LOCAL_HTTP
    io.load = browser_load;
    io.save = browser_save;
#endif
    sp_sessions_init(&sessions, password, io);
    nvs_handle_t h;
    if (nvs_open("web", NVS_READONLY, &h) != ESP_OK)
        return false;
    char *cert = setting(h, "cert"), *key = setting(h, "key");
    nvs_close(h);
    if (!cert || !key) {
        free(cert);
        free(key);
        return false;
    }
    incoming = xQueueCreate(2, sizeof(sp_api_request_t));
    outgoing = xQueueCreate(2, sizeof(response_t));
    if (!incoming || !outgoing) {
        free(cert);
        free(key);
        return false;
    }
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
#ifdef CONFIG_SP_WEB_LOCAL_HTTP
    config.transport_mode = HTTPD_SSL_TRANSPORT_INSECURE;
    config.port_insecure = 80;
#endif
    config.servercert = (const unsigned char *)cert;
    config.servercert_len = strlen(cert) + 1;
    config.prvtkey_pem = (const unsigned char *)key;
    config.prvtkey_len = strlen(key) + 1;
    config.httpd.stack_size = 12288;
    config.httpd.max_open_sockets = 3;
    config.httpd.lru_purge_enable = true;
    config.httpd.recv_wait_timeout = 2;
    config.httpd.uri_match_fn = httpd_uri_match_wildcard;
    httpd_handle_t server;
    esp_err_t err = httpd_ssl_start(&server, &config);
    /* Server config keeps certificate pointers for future TLS connections. */
    if (err != ESP_OK) {
        free(cert);
        free(key);
        return false;
    }
    const httpd_method_t methods[] = {HTTP_GET, HTTP_POST, HTTP_PUT, HTTP_DELETE};
    for (unsigned i = 0; i < 4; i++) {
        httpd_uri_t uri = {.uri = "/*", .method = methods[i], .handler = handle};
        if (httpd_register_uri_handler(server, &uri) != ESP_OK)
            return false;
    }
    return true;
}
bool sp_web_take(sp_api_request_t *r) {
    return incoming && xQueueReceive(incoming, r, 0) == pdTRUE;
}
void sp_web_reply(void *ctx, uint32_t id, int status, cJSON *o) {
    (void)ctx;
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!json)
        return;
    if (strlen(json) > SP_API_REPLY_MAX) {
        free(json);
        return;
    }
    response_t r = {.id = id, .status = status, .json = json};
    if (!outgoing || xQueueSend(outgoing, &r, 0) != pdTRUE)
        free(json);
}
#else
bool sp_web_ap(unsigned channel) {
    (void)channel;
    return false;
}
bool sp_web_start(void) {
    return false;
}
bool sp_web_take(sp_api_request_t *r) {
    (void)r;
    return false;
}
void sp_web_reply(void *ctx, uint32_t id, int status, cJSON *o) {
    (void)ctx;
    (void)id;
    (void)status;
    cJSON_Delete(o);
}
#endif

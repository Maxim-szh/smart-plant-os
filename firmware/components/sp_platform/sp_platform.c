#include "sp_platform.h"
#include "sp_internal.h"
#include "sp_service.h"
#include "sp_web.h"
#include "sp_setup.h"
#include "sp_pairing.h"
#include "sp_release.h"
#include "sp_soil_policy.h"
#include "sp_catalog.h"
#include "sp_maintenance.h"
#include "sp_update.h"
#include "sp_system.h"
#include "sp_diary.h"
#include "sp_measurements.h"
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif
#include "esp_system.h"
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static sp_core_t core;
static sp_identity_t identity;
static nvs_handle_t journal;
static sp_registry_entry_t registry[SP_PEER_MAX];
static uint32_t observed_boot[SP_PEER_MAX];
static sp_ram_history_t *history;
static sp_history_store_t history_store;
static uint64_t event_cursor[SP_PEER_MAX];
static uint64_t hub_utc, hub_mono;
static sp_api_t *api;
static sp_api_request_t *web_request;
static sp_sensor_registry_t sensors;
typedef struct {
    bool active;
    sp_message_t request;
    unsigned attempts;
    uint64_t due;
} pending_t;
static pending_t pending[SP_PEER_MAX];
static bool maintenance_idle(void *ctx) {
    (void)ctx;
    if (!api)
        return false;
    for (unsigned i = 0; i < identity.count; i++)
        if (pending[i].active || api->nodes[i].request_id)
            return false;
    return true;
}
static bool maintenance_remove(void *ctx, unsigned slot) {
    (void)ctx;
    if (slot >= identity.count)
        return false;
    unsigned tail = identity.count - slot - 1;
    if (sp_radio_remove_peer(slot) != ESP_OK)
        return false;
    memmove(&registry[slot], &registry[slot + 1], tail * sizeof(registry[0]));
    memmove(&pending[slot], &pending[slot + 1], tail * sizeof(pending[0]));
    memmove(&observed_boot[slot], &observed_boot[slot + 1], tail * sizeof(observed_boot[0]));
    memmove(&event_cursor[slot], &event_cursor[slot + 1], tail * sizeof(event_cursor[0]));
    memmove(&api->nodes[slot], &api->nodes[slot + 1], tail * sizeof(api->nodes[0]));
    memset(&api->nodes[identity.count], 0, sizeof(api->nodes[0]));
    memset(&registry[identity.count], 0, sizeof(registry[0]));
    memset(&pending[identity.count], 0, sizeof(pending[0]));
    observed_boot[identity.count] = 0;
    event_cursor[identity.count] = 0;
    api->count = identity.count;
    return true;
}
static uint64_t now_ms(void) {
    return (uint64_t)esp_timer_get_time() / 1000;
}
static unsigned reset_kind(void) {
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
        return 1;
    case ESP_RST_SW:
        return 2;
    case ESP_RST_PANIC:
        return 3;
    case ESP_RST_INT_WDT:
        return 4;
    case ESP_RST_TASK_WDT:
        return 5;
    case ESP_RST_WDT:
        return 6;
    case ESP_RST_DEEPSLEEP:
        return 7;
    case ESP_RST_BROWNOUT:
        return 8;
    case ESP_RST_USB:
        return 9;
    case ESP_RST_UNKNOWN:
        return 0;
    default:
        return 10;
    }
}
static int garden_load(void *ctx, void *out, size_t size) {
    (void)ctx;
    nvs_handle_t h;
    esp_err_t e = nvs_open("care", NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND)
        return 0;
    if (e != ESP_OK)
        return -1;
    size_t n = size;
    e = nvs_get_blob(h, "state_v1", out, &n);
    nvs_close(h);
    return e == ESP_ERR_NVS_NOT_FOUND ? 0 : e == ESP_OK && n == size ? 1 : -1;
}
static bool garden_save(void *ctx, const void *data, size_t size) {
    (void)ctx;
    nvs_handle_t h;
    if (nvs_open("care", NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool ok = nvs_set_blob(h, "state_v1", data, size) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
static bool garden_plant(void *ctx, const uint8_t id[16]) {
    (void)ctx;
    return sp_catalog_contains(id);
}
static int measurements_load(void *ctx, const char *key, void *out, size_t size) {
    (void)ctx;
    nvs_handle_t h;
    esp_err_t e = nvs_open("measurements", NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND)
        return 0;
    if (e != ESP_OK)
        return -1;
    size_t n = size;
    e = nvs_get_blob(h, key, out, &n);
    nvs_close(h);
    return e == ESP_ERR_NVS_NOT_FOUND ? 0 : e == ESP_OK && n == size ? 1 : -1;
}
static bool measurements_save(void *ctx, const char *key, const void *data, size_t size) {
    (void)ctx;
    nvs_handle_t h;
    if (nvs_open("measurements", NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool ok = nvs_set_blob(h, key, data, size) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
static const sp_system_io_t system_io = {.now_ms = now_ms,
                                         .free_heap = esp_get_free_heap_size,
                                         .min_heap = esp_get_minimum_free_heap_size,
                                         .reset_reason = reset_kind,
                                         .idle = maintenance_idle,
                                         .network_json = sp_radio_network_json,
                                         .radio_json = sp_radio_diagnostics_json,
                                         .update_json = sp_update_status_json,
                                         .scan_begin = sp_radio_scan_begin,
                                         .scan_json = sp_radio_scan_json,
                                         .recovery_open = sp_radio_setup_window};
static uint64_t utc_ms(uint64_t now) {
    return hub_utc ? hub_utc + now - hub_mono : 0;
}
static bool api_send(void *ctx, unsigned peer, const sp_message_t *m) {
    (void)ctx;
    bool stop = m->value[0] == SP_COMMAND && m->value[3] == SP_STOP;
    if (peer >= identity.count || (pending[peer].active && !stop))
        return false;
    pending[peer] = (pending_t){.active = true, .request = *m, .due = now_ms()};
    return true;
}
static bool api_time(void *ctx, uint64_t value) {
    (void)ctx;
    uint64_t now = now_ms(), expected = utc_ms(now);
    if (value < SP_MIN_EPOCH_MS || value > SP_MAX_EPOCH_MS ||
        (expected && (value > expected ? value - expected : expected - value) > 5000))
        return false;
    hub_utc = value < expected ? expected : value;
    hub_mono = now;
    return true;
}
static bool api_save_plant(void *ctx, const uint8_t device[6], const sp_plant_meta_t *meta) {
    (void)ctx;
    return sp_catalog_save(device, meta);
}
static void pause_key(const uint8_t device[6], char key[13]) {
    snprintf(key, 13, "%02x%02x%02x%02x%02x%02x", device[0], device[1], device[2], device[3], device[4],
             device[5]);
}
static int api_load_care_pause(void *ctx, const uint8_t device[6], const uint8_t plant[16]) {
    (void)ctx;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("care_pause", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return 0;
    if (err != ESP_OK)
        return -1;
    char key[13];
    pause_key(device, key);
    uint8_t blob[18];
    size_t size = sizeof(blob);
    err = nvs_get_blob(handle, key, blob, &size);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return 0;
    if (err != ESP_OK || size != sizeof(blob) || blob[0] != 1 || blob[17] > 1)
        return -1;
    return memcmp(blob + 1, plant, 16) ? 0 : blob[17];
}
static bool api_save_care_pause(void *ctx, const uint8_t device[6], const uint8_t plant[16], bool requested) {
    (void)ctx;
    nvs_handle_t handle;
    if (nvs_open("care_pause", NVS_READWRITE, &handle) != ESP_OK)
        return false;
    uint8_t blob[18] = {1};
    memcpy(blob + 1, plant, 16);
    blob[17] = requested;
    char key[13];
    pause_key(device, key);
    bool ok = nvs_set_blob(handle, key, blob, sizeof(blob)) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}
static bool save_core(void *ctx, const sp_persist_t *p) {
    (void)ctx;
    return nvs_set_blob(journal, "state_v1", p, sizeof(*p)) == ESP_OK && nvs_commit(journal) == ESP_OK;
}
static void print_message(unsigned peer, const sp_message_t *m) {
    /* USB diagnostics are not /api/v1 JSON. No secret material is printed. */
    uint8_t buf[SP_CBOR_MAX];
    size_t len;
    if (!sp_cbor_encode(m, buf, sizeof(buf), &len))
        return;
    printf("SPP peer=%u cbor=", peer);
    for (size_t i = 0; i < len; i++)
        printf("%02x", buf[i]);
    puts("");
}
static void hello(unsigned peer) {
    sp_message_t m;
    sp_message_init(&m, SP_HELLO);
    sp_message_bytes(&m, SP_K_DEVICE, identity.self);
    sp_message_bytes(&m, SP_K_PLANT, identity.plant);
    sp_message_set(&m, SP_K_FLAGS, identity.hub ? 0 : (sp_board_capabilities() | 32 | 16u | 64u));
    if (!identity.hub)
        sp_message_set(&m, SP_K_DEADLINE, SP_TELEMETRY_MS); /* HELLO: planned STATE interval */
    sp_message_set(&m, SP_K_REVISION, 1); /* hardware descriptor version */
    sp_message_set(&m, SP_K_RPC, SP_FIRMWARE_NUMBER);
    (void)sp_radio_send(peer, &m);
}
static bool hex_id(const char *text, uint8_t out[16]) {
    if (strlen(text) != 32)
        return false;
    for (size_t i = 0; i < 16; i++) {
        unsigned v = 0;
        for (unsigned j = 0; j < 2; j++) {
            char ch = text[i * 2 + j];
            unsigned n = ch >= '0' && ch <= '9'   ? (unsigned)(ch - '0')
                         : ch >= 'a' && ch <= 'f' ? (unsigned)(ch - 'a' + 10)
                                                  : 16;
            if (n > 15)
                return false;
            v = (v << 4) | n;
        }
        out[i] = (uint8_t)v;
    }
    return (out[6] & 0xf0) == 0x40 && (out[8] & 0xc0) == 0x80;
}
static bool number(const char *s, uint64_t *v) {
    if (!s || !*s || strlen(s) > 19)
        return false;
    for (const char *p = s; *p; p++)
        if (*p < '0' || *p > '9')
            return false;
    char *end;
    *v = strtoull(s, &end, 10);
    return !*end;
}
static void submit(unsigned peer, const sp_message_t *m) {
    if (!identity.hub) {
        sp_message_t out;
        if (sp_node_dispatch(&core, m, &out))
            print_message(0, &out);
        else
            puts("ERR invalid_message");
        return;
    }
    if (peer >= identity.count || !sp_registry_online(&registry[peer], now_ms())) {
        puts("ERR node_offline");
        return;
    }
    if (pending[peer].active) {
        puts("ERR request_pending; query its ID before issuing another water command");
        return;
    }
    pending[peer] = (pending_t){.active = true, .request = *m, .due = now_ms()};
    puts("QUEUED locally; success requires Node response");
}
static void command(char *line) {
    char *args[16], *save = NULL;
    unsigned argc = 0;
    for (char *p = strtok_r(line, " \r\t", &save); p; p = strtok_r(NULL, " \r\t", &save)) {
        if (argc == 16) {
            puts("ERR too_many_arguments");
            return;
        }
        args[argc++] = p;
    }
    if (!argc)
        return;
    if (argc == 2 && !strcmp(args[0], "soil-input")) {
        /* Physical USB opt-in for the verified C3 input. No actuator pins inferred. */
        if (identity.hub || strcmp(args[1], "3") || core.saved.config.automatic || core.active_slot >= 0 ||
            core.soak_pending || (sp_board_capabilities() & 6u)) {
            puts("ERR soil_input_requires_manual_sensor_only_C3_gpio3");
            return;
        }
        nvs_handle_t h;
        if (nvs_open("provision", NVS_READWRITE, &h) != ESP_OK) {
            puts("ERR soil_input_storage");
            return;
        }
        esp_err_t e = nvs_set_i32(h, "soil_pin", 3);
        if (e == ESP_OK)
            e = nvs_commit(h);
        nvs_close(h);
        puts(e == ESP_OK ? "OK soil_input_saved_gpio3; restarting" : "ERR soil_input_storage");
        if (e == ESP_OK) {
            fflush(stdout);
            vTaskDelay(pdMS_TO_TICKS(200));
            esp_restart();
        }
        return;
    }
    if (argc == 1 && !strcmp(args[0], "soil-status")) {
        if (identity.hub) {
            puts("ERR node_only");
            return;
        }
        printf("{\"kind\":\"soil_status\",\"firmware\":\"%s\",\"raw\":%u,"
               "\"quality\":\"%s\",\"index\":%u,\"interval_ms\":%" PRIu32 ","
               "\"response_pending\":%s,\"paired\":%s,\"hardware_flags\":%" PRIu32 "}\n",
               SP_FIRMWARE_VERSION, core.soil.raw_adc, sp_quality_name(core.soil.quality),
               core.soil.index_pct, sp_soil_poll_interval(&core, now_ms()),
               core.soak_pending ? "true" : "false", identity.count ? "true" : "false",
               sp_board_capabilities());
        return;
    }
    if (argc == 1 && !strcmp(args[0], "status")) {
        if (identity.hub)
            for (unsigned i = 0; i < identity.count; i++) {
                printf("peer=%u online=%u age_ms=%" PRIu64 "\n", i,
                       sp_registry_online(&registry[i], now_ms()), now_ms() - registry[i].received_ms);
                if (registry[i].have_state)
                    print_message(i, &registry[i].state);
            }
        else {
            sp_message_t m;
            sp_node_state(&core, &m);
            print_message(0, &m);
            sp_config_message(&core.saved.config, &m);
            print_message(0, &m);
        }
        return;
    }
    if (argc == 1 && !strcmp(args[0], "setup-ap")) {
        puts(sp_radio_setup_window() ? "OK setup-ap: recovery window opened"
                                     : "ERR setup-ap: Hub provisioning required");
        return;
    }
    uint64_t value;
    if (argc == 2 && !strcmp(args[0], "time") && number(args[1], &value)) {
        bool ok = value >= SP_MIN_EPOCH_MS && value <= SP_MAX_EPOCH_MS;
        if (identity.hub && ok) {
            uint64_t now = now_ms(), expected = utc_ms(now);
            if (expected && (value > expected ? value - expected : expected - value) > 5000)
                ok = false;
            if (ok) {
                hub_utc = value < expected ? expected : value;
                hub_mono = now;
            }
        } else if (ok)
            ok = sp_core_set_time(&core, value, now_ms());
        puts(ok ? "OK time" : "ERR time");
        return;
    }
    if (argc == 1 && !strcmp(args[0], "ack-fault") && !identity.hub) {
        puts(sp_core_acknowledge_fault(&core) ? "OK fault_acknowledged; limits retained"
                                              : "ERR fault_acknowledgement");
        return;
    }
    uint64_t peer;
    if (argc < 3 || !number(args[1], &peer) || peer >= identity.count)
        goto usage;
    sp_message_t m;
    if ((argc == 4 && !strcmp(args[0], "water")) || (argc == 4 && !strcmp(args[0], "stop")) ||
        (argc == 3 && !strcmp(args[0], "query"))) {
        bool water = !strcmp(args[0], "water"), query = !strcmp(args[0], "query");
        uint8_t id[16];
        sp_message_init(&m, query ? SP_QUERY : SP_COMMAND);
        if (!hex_id(args[2], id))
            goto usage;
        sp_message_bytes(&m, SP_K_ID, id);
        if (!query)
            sp_message_set(&m, SP_K_ACTION, water ? SP_WATER : SP_STOP);
        if (water) {
            if (!number(args[3], &value) || value < 10 || value > 300)
                goto usage;
            uint64_t utc = identity.hub ? utc_ms(now_ms()) : sp_core_utc(&core, now_ms());
            if (!utc) {
                puts("ERR clock_unset");
                return;
            }
            sp_message_set(&m, SP_K_ML, value);
            sp_message_set(&m, SP_K_DEADLINE, utc + 10000);
        } else if (!query) {
            if (!hex_id(args[3], id))
                goto usage;
            sp_message_bytes(&m, SP_K_TARGET, id);
        }
        /* A stop is allowed to replace an unanswered request; it names the exact water ID. */
        if (!water && !query)
            pending[peer].active = false;
        submit((unsigned)peer, &m);
        return;
    }
    if (argc == 13 && !strcmp(args[0], "config")) {
        /* expected revision, dry, wet, ul/s, auto, threshold, portion, daily, maxrun, interval, maxage */
        uint64_t v[11];
        for (unsigned i = 0; i < 11; i++)
            if (!number(args[i + 2], &v[i]))
                goto usage;
        sp_message_init(&m, SP_CONFIG);
        uint8_t id[16];
        esp_fill_random(id, 16);
        id[6] = (id[6] & 15) | 0x40;
        id[8] = (id[8] & 63) | 0x80;
        sp_message_bytes(&m, SP_K_ID, id);
        const unsigned keys[] = {1, 8, 9, 19, 3, 10, 4, 11, 12, 13, 14};
        for (unsigned i = 0; i < 11; i++)
            sp_message_set(&m, keys[i], v[i]);
        submit((unsigned)peer, &m);
        return;
    }
usage:
    puts("status | time <UTC-ms> | water <peer> <UUIDv4-32hex> <ml> | stop <peer> <new-UUID> <water-UUID> | "
         "query <peer> <UUID>");
    puts("config <peer> <expected-rev> <dry-ADC> <wet-ADC> <flow-ul/s> <auto-0/1> <threshold> <portion-ml> "
         "<daily-ml> <maxrun-s> <interval-min> <maxage-s>");
    puts("Node USB only: ack-fault (after physical inspection; never resets water budget)");
}
static bool console_byte(char *ch) {
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    /* Explicit zero timeout: console input must never stop sensors, radio or cutoff checks. */
    return usb_serial_jtag_read_bytes(ch, 1, 0) == 1;
#else
    return read(STDIN_FILENO, ch, 1) == 1;
#endif
}
static void poll_console(void) {
    static char line[320];
    static size_t len;
    static bool overflow;
    static uint64_t allowed_at;
    char ch;
    for (unsigned i = 0; i < 64 && console_byte(&ch); i++) {
        if (ch == '\n' || ch == '\r') {
            if (len || overflow) {
                line[len] = 0;
                if (overflow)
                    puts("ERR line_too_long");
                else if (now_ms() < allowed_at)
                    puts("ERR rate_limit");
                else {
                    command(line);
                    allowed_at = now_ms() + 100;
                }
            }
            len = 0;
            overflow = false;
        } else if (!overflow) {
            if (len + 1 < sizeof(line))
                line[len++] = ch;
            else
                overflow = true;
        }
    }
}
static void hub_receive(const sp_received_t *r, uint64_t now) {
    const sp_message_t *m = &r->message;
    unsigned i = r->peer;
    if (sp_maintenance_receive(i, m))
        return;
    if (api && m->value[0] == SP_HELLO && sp_message_has(m, SP_K_PLANT))
        (void)sp_catalog_claim(&api->nodes[i], m->bytes[SP_K_PLANT - 24]);
    if (api) {
        sp_api_receive(api, i, identity.peers[i].boot, m);
        if (r->have_rssi) {
            api->nodes[i].have_rssi = true;
            api->nodes[i].rssi = r->rssi;
            api->nodes[i].rssi_at_ms = now;
        }
    }
    if (m->value[0] == SP_CONFIG && pending[i].active && pending[i].request.value[0] == SP_CONFIG_GET)
        pending[i].active = false;
    if (observed_boot[i] != identity.peers[i].boot) {
        registry[i].have_state = false; /* A known reboot invalidates the previous snapshot immediately. */
        observed_boot[i] = identity.peers[i].boot;
    }
    if (m->value[0] == SP_STATE) {
        (void)sp_registry_accept(&registry[i], m, now);
        return;
    }
    if (m->value[0] == SP_RESULT || m->value[0] == SP_CONFIG_RESULT) {
        print_message(i, m);
        pending_t *p = &pending[i];
        if (p->active && ((m->value[0] == SP_RESULT && sp_message_has(m, SP_K_ID) &&
                           !memcmp(m->bytes[0], p->request.bytes[0], 16)) ||
                          (m->value[0] == SP_CONFIG_RESULT && p->request.value[0] == SP_CONFIG &&
                           sp_message_has(m, SP_K_ID) && !memcmp(m->bytes[0], p->request.bytes[0], 16))))
            p->active = false;
    }
    if (m->value[0] == SP_EVENT && sp_message_has(m, SP_K_FLAGS) && sp_message_has(m, SP_K_SEQUENCE)) {
        uint64_t seq = m->value[SP_K_SEQUENCE];
        if (m->value[SP_K_FLAGS] == 1) {
            printf("history_gap peer=%u after=%" PRIu64 " available_through=%" PRIu64 "\n", i,
                   event_cursor[i], seq);
            event_cursor[i] = seq >= SP_EVENT_SLOTS ? seq - SP_EVENT_SLOTS : 0;
        } else if (!m->value[SP_K_FLAGS] && seq == event_cursor[i] + 1 && sp_message_has(m, 24) &&
                   sp_message_has(m, 2) && sp_message_has(m, 3) && sp_message_has(m, 6) &&
                   sp_message_has(m, 7) && sp_message_has(m, 14) && sp_message_has(m, 20) &&
                   m->value[20] <= 2 && m->value[3] >= 1 && m->value[3] <= 5 && m->value[6] <= SP_REJECTED &&
                   m->value[7] < SP_REASON_COUNT) {
            sp_history_record_t record = {.event = {.seq = seq,
                                                    .utc_ms = m->value[2],
                                                    .uptime_ms = m->value[14],
                                                    .source = m->value[20],
                                                    .kind = m->value[3],
                                                    .status = m->value[6],
                                                    .reason = m->value[7]}};
            memcpy(record.device, identity.peers[i].device, 6);
            memcpy(record.event.command_id, m->bytes[0], 16);
            if (history_store.append && history_store.append(history_store.ctx, &record))
                event_cursor[i] = seq;
        }
    }
}
void sp_platform_run(bool hub) {
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    /* F_SETFL(O_NONBLOCK) requires the interrupt-backed RX queue in IDF 5.3.
       The basic VFS path otherwise reports zero available bytes forever. */
    if (!usb_serial_jtag_is_driver_installed()) {
        usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 512, .rx_buffer_size = 512};
        ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    }
    /* Keep bounded basic TX: a full driver TX queue without a USB reader must
       not stall radio/ADC. RX is read directly from the driver with timeout 0. */
    usb_serial_jtag_vfs_use_nonblocking();
#endif
    setvbuf(stdout, NULL, _IOLBF, 0);
    sp_update_boot_guard();
    bool boot_healthy = true;
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    printf("Smart Plant %s " SP_FIRMWARE_VERSION " engineering; STA MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
           hub ? "Hub" : "Node", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    /* Never erase NVS automatically: doing so would reset dedupe, limits and AEAD epochs. */
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK || !sp_identity_load(&identity, hub)) {
        puts("LOCKED: physical provisioning required or NVS invalid; no pump/no radio");
        return;
    }
    if (!hub) {
        nvs_handle_t settings;
        bool hardware = nvs_open("provision", NVS_READONLY, &settings) == ESP_OK;
        if (hardware) {
            hardware = sp_board_start(settings);
            nvs_close(settings);
        }
        if (nvs_open("safety", NVS_READWRITE, &journal) != ESP_OK) {
            puts("LOCKED: safety storage");
            return;
        }
        sp_persist_t *loaded = malloc(sizeof(*loaded));
        if (!loaded) {
            puts("LOCKED: boot memory");
            return;
        }
        size_t len = sizeof(*loaded);
        err = nvs_get_blob(journal, "state_v1", loaded, &len);
        if ((err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) || (err == ESP_OK && len != sizeof(*loaded))) {
            free(loaded);
            puts("LOCKED: journal format; do not erase limits");
            return;
        }
        bool restored =
            sp_core_init(&core, err == ESP_OK ? loaded : NULL, save_core, sp_board_pump, NULL, now_ms());
        free(loaded);
        if (!restored) {
            puts("LOCKED: journal integrity");
            return;
        }
        core.hardware_ready = hardware;
        sp_board_register_sensors(&sensors, &core);
    }
    if (hub) {
        history = calloc(1, sizeof(*history));
        if (history)
            history_store = sp_ram_history_store(history);
        else
            puts("history_unavailable; commands and registry remain available");
    }
    err = sp_radio_start(&identity);
    if (err != ESP_OK)
        boot_healthy = false;
    if (err != ESP_OK)
        printf("radio_unavailable error=%d; local safety remains active\n", err);
    if (err == ESP_OK && !sp_pairing_start(&identity))
        puts("Pairing unavailable: stored state invalid or storage/crypto error");
    if (hub && err == ESP_OK) {
        api = calloc(1, sizeof(*api));
        web_request = malloc(sizeof(*web_request));
        if (api) {
            api->count = identity.count;
            api->history = history_store;
            api->io = (sp_api_io_t){.send = api_send,
                                    .reply = sp_web_reply,
                                    .save_plant = api_save_plant,
                                    .set_time = api_time,
                                    .load_care_pause = api_load_care_pause,
                                    .save_care_pause = api_save_care_pause};
            for (unsigned i = 0; i < identity.count; i++) {
                memcpy(api->nodes[i].device, identity.peers[i].device, 6);
            }
            if (!sp_catalog_load(&identity, api)) {
                boot_healthy = false;
                puts("Catalog unavailable: metadata migration/storage error; do not erase NVS");
            }
            if (!sp_maintenance_init(
                    &identity, api, NULL,
                    (sp_maintenance_io_t){.idle = maintenance_idle, .remove = maintenance_remove}))
                puts("Maintenance unavailable: journal invalid");
            bool web_ready = sp_web_start();
            boot_healthy = boot_healthy && web_ready;
#ifdef CONFIG_SP_WEB_LOCAL_HTTP
            puts(web_ready ? "Web: http://192.168.4.1 (physical credentials required)"
#else
            puts(web_ready ? "Web: https://192.168.4.1 (physical credentials required)"
#endif
                           : "Web unavailable: provision web credentials/certificate first");
        }
    }
    if (!hub && !sp_maintenance_init(&identity, NULL, &core, (sp_maintenance_io_t){0}))
        puts("Node maintenance unavailable");
    sp_update_init(&identity, api, hub ? NULL : &core, hub ? maintenance_idle : NULL,
                   boot_healthy && !sp_maintenance_busy() && (!hub || (api && web_request)));
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags >= 0)
        (void)fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    uint64_t periodic_at = 0, last_command_at = 0, sensor_at = 0, discovery_at = 0;
    uint64_t health_at = 0;
    unsigned sensor_slot = 0;
    unsigned periodic_peer = 0;
    if (hub) {
        (void)sp_diary_start(
            (sp_diary_io_t){.load = garden_load, .save = garden_save, .plant_exists = garden_plant});
        sp_measurements_start((sp_measurements_io_t){
            .load = measurements_load, .save = measurements_save, .plant_exists = garden_plant});
    }
    for (;;) {
        uint64_t now = now_ms();
        sp_radio_process();
        sp_pairing_tick();
        sp_maintenance_tick();
        sp_update_tick();
        if (api) {
            while (api->count < identity.count) {
                unsigned slot = api->count++;
                memcpy(api->nodes[slot].device, identity.peers[slot].device, 6);
            }
            sp_api_tick(api, now, utc_ms(now));
            sp_measurements_tick(api);
            if (web_request && sp_web_take(web_request) && !sp_update_handle(web_request) &&
                !sp_maintenance_handle(web_request) &&
                !sp_system_handle(&identity, api, web_request, &system_io) && !sp_diary_handle(web_request) &&
                !sp_measurements_handle(api, web_request) && !sp_setup_handle(&identity, api, web_request) &&
                !sp_catalog_handle(api, web_request))
                sp_api_handle(api, web_request);
        }
        if (!hub) {
            sp_board_schedule_soil(&sensors, &core, now);
            sp_sensors_poll(&sensors, now);
            core.hardware_ready = sp_board_healthy() && !sp_maintenance_busy() && !sp_update_busy();
            sp_core_tick(&core, now);
            if (sp_core_auto_due(&core)) {
                sp_request_t req = {.action = SP_WATER,
                                    .requested_ml = core.saved.config.portion_ml,
                                    .expires_ms = sp_core_utc(&core, now) + 10000};
                esp_fill_random(req.id, 16);
                req.id[6] = (req.id[6] & 15) | 0x40;
                req.id[8] = (req.id[8] & 63) | 0x80;
                sp_result_t result;
                (void)sp_core_command(&core, &req, true, &result);
            }
        }
        sp_received_t r;
        if (sp_radio_receive(&r)) {
            if (hub)
                hub_receive(&r, now);
            else if (r.message.value[0] != SP_HELLO) {
                sp_message_t response;
                bool mutating = r.message.value[0] == SP_COMMAND || r.message.value[0] == SP_CONFIG ||
                                r.message.value[0] == SP_MANAGE;
                bool stop = r.message.value[0] == SP_COMMAND && r.message.value[3] == SP_STOP;
                if ((!mutating || stop || !sp_update_busy()) &&
                    (!mutating || stop || now >= last_command_at + 250)) {
                    if (mutating)
                        last_command_at = now;
                    if (sp_maintenance_node(&r.message, &response) ||
                        sp_node_dispatch(&core, &r.message, &response))
                        (void)sp_radio_send(0, &response);
                }
            }
        }
        poll_console();
        if (hub && now >= discovery_at) {
            for (unsigned i = 0; i < identity.count; i++)
                if (!sp_registry_online(&registry[i], now))
                    hello(i);
            discovery_at = now + 500;
        }
        if (!hub && identity.count && now >= health_at) {
            sp_message_t m;
            sp_radio_health_message(&m);
            sp_message_set(&m, 7, reset_kind());
            sp_message_set(&m, 8, esp_get_free_heap_size());
            sp_message_set(&m, 9, esp_get_minimum_free_heap_size());
            sp_message_set(&m, 14, now);
            (void)sp_radio_send(0, &m);
            health_at = now + 15000;
        }
        if (!hub && sensors.count && now >= sensor_at) {
            sp_message_t m;
            sp_sensor_message(&sensors.drivers[sensor_slot], now, &m);
            (void)sp_radio_send(0, &m);
            sensor_slot = (sensor_slot + 1) % sensors.count;
            sensor_at = now + 500;
        }
        if (identity.count && now >= periodic_at) {
            unsigned i = periodic_peer % identity.count;
            hello(i);
            sp_message_t m;
            if (hub) {
                if (hub_utc) {
                    sp_message_init(&m, SP_TIME);
                    sp_message_set(&m, SP_K_TIME, utc_ms(now_ms()));
                    (void)sp_radio_send(i, &m);
                }
                if (history_store.append && sp_registry_online(&registry[i], now)) {
                    sp_message_init(&m, SP_EVENT_QUERY);
                    sp_message_set(&m, SP_K_SEQUENCE, event_cursor[i]);
                    (void)sp_radio_send(i, &m);
                }
            } else {
                sp_node_state(&core, &m);
                (void)sp_radio_send(0, &m);
            }
            periodic_peer = (i + 1) % identity.count;
            periodic_at = now + SP_TELEMETRY_MS / identity.count;
        }
        if (hub)
            for (unsigned i = 0; i < identity.count; i++) {
                pending_t *p = &pending[i];
                if (!p->active || now < p->due)
                    continue;
                if (!sp_registry_online(&registry[i], now) || p->attempts >= SP_RPC_ATTEMPTS) {
                    printf("request_outcome_unknown peer=%u; query the SAME command ID; no new water ID\n",
                           i);
                    p->active = false;
                    if (api)
                        sp_api_timeout(api, i);
                    continue;
                }
                (void)sp_radio_send(i, &p->request);
                p->attempts++;
                p->due = now + SP_RPC_TIMEOUT_MS;
                break; /* Bound time spent on radio per control iteration. */
            }
        ESP_ERROR_CHECK(esp_task_wdt_reset());
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

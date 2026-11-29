// mbedTLS 3 hides struct fields; the Curve25519 base point is one of them.
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "dave_link.h"
#include <Arduino.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <lvgl.h>
#include <mbedtls/base64.h>
#include <mbedtls/ecdh.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/md.h>
#include <mbedtls/sha256.h>
#include <time.h>
#include <errno.h>
#include <lwip/sockets.h>

namespace {

constexpr const char *NVS_NS      = "dave";
constexpr uint64_t    CTR_BLOCK   = 64;          // counter values reserved per NVS write
constexpr uint32_t    PAIR_WAIT_MS = 5 * 60 * 1000;
const uint8_t PAIR_SALT[] = "orb-dave-pair-v1";  // the trailing NUL is not used: see sizeof-1

// ---- state shared between the worker (core 0) and loop() (core 1) ----
portMUX_TYPE        s_mux = portMUX_INITIALIZER_UNLOCKED;
volatile dave_link::State s_state = dave_link::State::Unpaired;
char     s_code[5] = "";
char     s_error[96] = "";
char     s_ping[96] = "";
char     s_host[32] = "";          // ip
uint16_t s_port = 0;
char     s_device[16] = "";
uint8_t  s_key[32];
bool     s_haveKey = false;
uint64_t s_counter = 0, s_reserved = 0;
SemaphoreHandle_t s_reqLock = nullptr;    // one request on the wire at a time
TaskHandle_t s_task = nullptr;
enum class Job : uint8_t { None, Pair, Ping, Custom };
void (*volatile s_custom)() = nullptr;    // a caller's job (the Assistant's question), run here
volatile Job s_job = Job::None;
char s_name[41] = "Orb";
lv_obj_t *s_panel = nullptr;
dave_link::Timing s_timing = {};   // the last http(), written and read on the worker task

void set_error(const char *fmt, ...) {
    char b[sizeof(s_error)];
    va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
    portENTER_CRITICAL(&s_mux); memcpy(s_error, b, sizeof(b)); portEXIT_CRITICAL(&s_mux);
    Serial.printf("[dave] %s\n", b);
}

int rng(void *, unsigned char *out, size_t n) { esp_fill_random(out, n); return 0; }

void hex(const uint8_t *in, size_t n, char *out) {
    static const char *d = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) { out[2*i] = d[in[i] >> 4]; out[2*i+1] = d[in[i] & 15]; }
    out[2*n] = '\0';
}
bool same(const char *a, const char *b, size_t n) {
    uint8_t x = 0;
    for (size_t i = 0; i < n; ++i) x |= (uint8_t)(a[i] ^ b[i]);
    return x == 0;
}
void sha256_hex(const uint8_t *data, size_t n, char out[65]) {
    uint8_t h[32];
    mbedtls_sha256(data, n, h, 0);
    hex(h, 32, out);
}

// ---- X25519 (RFC 7748, little-endian), through mbedTLS's Montgomery curve ----
// mbedTLS insists on a clamped scalar for Curve25519; X25519 clamps anyway, so clamping first
// gives the same result as CryptoKit for any 32 random bytes.
void clamp(uint8_t k[32]) { k[0] &= 248; k[31] &= 127; k[31] |= 64; }

bool x25519_public(const uint8_t priv[32], uint8_t pub[32]) {
    uint8_t k[32]; memcpy(k, priv, 32); clamp(k);
    mbedtls_ecp_keypair kp; mbedtls_ecp_keypair_init(&kp);
    bool ok = mbedtls_ecp_group_load(&kp.MBEDTLS_PRIVATE(grp), MBEDTLS_ECP_DP_CURVE25519) == 0 &&
              mbedtls_mpi_read_binary_le(&kp.MBEDTLS_PRIVATE(d), k, 32) == 0 &&
              mbedtls_ecp_mul(&kp.MBEDTLS_PRIVATE(grp), &kp.MBEDTLS_PRIVATE(Q), &kp.MBEDTLS_PRIVATE(d),
                              &kp.MBEDTLS_PRIVATE(grp).MBEDTLS_PRIVATE(G), rng, nullptr) == 0;
    size_t len = 0;
    ok = ok && mbedtls_ecp_point_write_binary(&kp.MBEDTLS_PRIVATE(grp), &kp.MBEDTLS_PRIVATE(Q),
                                              MBEDTLS_ECP_PF_UNCOMPRESSED, &len, pub, 32) == 0 && len == 32;
    mbedtls_ecp_keypair_free(&kp);
    memset(k, 0, sizeof(k));
    return ok;
}

bool x25519_shared(const uint8_t priv[32], const uint8_t peer[32], uint8_t out[32]) {
    uint8_t k[32]; memcpy(k, priv, 32); clamp(k);
    mbedtls_ecp_group grp; mbedtls_ecp_group_init(&grp);
    mbedtls_mpi d, z; mbedtls_mpi_init(&d); mbedtls_mpi_init(&z);
    mbedtls_ecp_point P; mbedtls_ecp_point_init(&P);
    bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519) == 0 &&
              mbedtls_mpi_read_binary_le(&d, k, 32) == 0 &&
              mbedtls_ecp_point_read_binary(&grp, &P, peer, 32) == 0 &&
              mbedtls_ecdh_compute_shared(&grp, &z, &P, &d, rng, nullptr) == 0 &&
              mbedtls_mpi_write_binary_le(&z, out, 32) == 0;
    mbedtls_ecp_point_free(&P); mbedtls_mpi_free(&z); mbedtls_mpi_free(&d); mbedtls_ecp_group_free(&grp);
    memset(k, 0, sizeof(k));
    return ok;
}

// K and the comparison code, exactly as OrbCrypto.derive in Dave.
bool derive(const uint8_t shared[32], const uint8_t orbPub[32], const uint8_t davePub[32],
            uint8_t key[32], char code[5]) {
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    uint8_t info[4 + 64];
    memcpy(info, orbPub, 32); memcpy(info + 32, davePub, 32);
    if (mbedtls_hkdf(md, PAIR_SALT, sizeof(PAIR_SALT) - 1, shared, 32, info, 64, key, 32) != 0) return false;
    memcpy(info, "code", 4); memcpy(info + 4, orbPub, 32); memcpy(info + 36, davePub, 32);
    uint8_t c[4];
    if (mbedtls_hkdf(md, PAIR_SALT, sizeof(PAIR_SALT) - 1, shared, 32, info, 68, c, 4) != 0) return false;
    const uint32_t n = ((uint32_t)c[0] << 24) | ((uint32_t)c[1] << 16) | ((uint32_t)c[2] << 8) | c[3];
    snprintf(code, 5, "%04lu", (unsigned long)(n % 10000));
    return true;
}

void hmac_hex(const uint8_t key[32], const char *text, char out[65]) {
    uint8_t mac[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, 32,
                    (const uint8_t *)text, strlen(text), mac);
    hex(mac, 32, out);
}
void request_mac(const uint8_t key[32], const char *method, const char *target, uint64_t counter,
                 int64_t t, const char bodyHash[65], char out[65]) {
    char text[384];
    snprintf(text, sizeof(text), "orb-req-v1\n%s\n%s\n%llu\n%lld\n%s", method, target,
             (unsigned long long)counter, (long long)t, bodyHash);
    hmac_hex(key, text, out);
}
void response_mac(const uint8_t key[32], uint64_t counter, int status, const char bodyHash[65], char out[65]) {
    char text[160];
    snprintf(text, sizeof(text), "dave-resp-v1\n%llu\n%d\n%s", (unsigned long long)counter, status, bodyHash);
    hmac_hex(key, text, out);
}

// ---- NVS ----
void load() {
    Preferences p;
    if (!p.begin(NVS_NS, true)) return;
    s_haveKey = p.getBytes("key", s_key, 32) == 32;
    p.getString("dev", s_device, sizeof(s_device));
    p.getString("host", s_host, sizeof(s_host));
    s_port = p.getUShort("port", 0);
    s_reserved = p.getULong64("ctr", 0);
    p.end();
    // Everything up to the last reservation may have been used before the reboot: start above it.
    s_counter = s_reserved;
    if (s_haveKey && s_device[0]) s_state = dave_link::State::Paired;
}
void save_pairing() {
    Preferences p;
    p.begin(NVS_NS, false);
    p.putBytes("key", s_key, 32);
    p.putString("dev", s_device);
    p.putString("host", s_host);
    p.putUShort("port", s_port);
    p.putULong64("ctr", s_reserved);
    p.end();
}
// Flash writes never happen on the caller's task. The Assistant's task keeps its stack in
// PSRAM to spare internal RAM (2026-11-29: the WiFi driver ran out of it and aborted), and a
// task with a PSRAM stack must not write flash. So callers raise a flag and dave_link::tick()
// (loop, internal stack) does the write. The counter reservation is asked for 16 ahead, so a
// request normally never waits for it; if it ever does, it waits up to 2 s, then gives up
// rather than reuse a counter Dave has already seen.
volatile bool s_reservePending = false, s_savePending = false, s_clearPending = false;

uint64_t next_counter() {
    portENTER_CRITICAL(&s_mux);
    const uint64_t c = ++s_counter;
    const bool ahead = c + 16 <= s_reserved;
    const bool covered = c <= s_reserved;
    portEXIT_CRITICAL(&s_mux);
    if (!ahead) s_reservePending = true;
    if (covered) return c;
    for (int i = 0; i < 200; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
        portENTER_CRITICAL(&s_mux); const bool ok = c <= s_reserved; portEXIT_CRITICAL(&s_mux);
        if (ok) return c;
    }
    return 0;   // no reservation in time: the caller must not send
}

// ---- finding Dave ----
bool discover() {
    const int n = MDNS.queryService("davefamily", "tcp");
    for (int i = 0; i < n; ++i) {
        const IPAddress ip = MDNS.address(i);
        if (ip == IPAddress()) continue;
        snprintf(s_host, sizeof(s_host), "%s", ip.toString().c_str());
        s_port = MDNS.port(i);
        Serial.printf("[dave] found Dave at %s:%u\n", s_host, s_port);
        return true;
    }
    return s_host[0] && s_port;    // a pairing remembered from before
}

// ---- HTTP/1.1, one request per connection ----
struct Reply { int status = -1; uint8_t *body = nullptr; size_t len = 0; char sig[65] = ""; };

uint8_t *ps_alloc(size_t n) { return (uint8_t *)heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

// quick: quickPost()'s short connect. A parameter rather than a flag, so another task's request
// waiting on the lock can never pick it up.
Reply http(const char *method, const char *target, const char *extraHeaders,
           const uint8_t *body, size_t len, const char *ctype, uint32_t timeoutMs, bool quick) {
    Reply r;
    s_timing = {};
    if (!s_host[0] || !s_port) { r.status = -2; return r; }
    WiFiClient c;
    c.setTimeout(timeoutMs / 1000 + 1);
    uint32_t mark = millis();
    if (!c.connect(s_host, s_port, quick ? 300 : 3000)) { r.status = -3; return r; }
    s_timing.connect = millis() - mark; mark = millis();
    char head[512];
    const int hl = snprintf(head, sizeof(head),
        "%s %s HTTP/1.1\r\nHost: %s:%u\r\nConnection: close\r\nContent-Type: %s\r\nContent-Length: %u\r\n%s\r\n",
        method, target, s_host, s_port, ctype ? ctype : "application/json", (unsigned)len, extraHeaders ? extraHeaders : "");
    c.write((const uint8_t *)head, hl);
    // The body (a recording can be 300 KB) goes straight to the socket in segment-sized
    // pieces. WiFiClient::write closes the connection on any error but EAGAIN, and an ESP32
    // short of internal RAM answers ENOMEM while the WiFi driver's buffers drain: that killed
    // the first real upload at 44 s. Here both mean "wait a moment", up to 8 s of no progress.
    const int fd = c.fd();
    uint32_t progress = millis();
    uint32_t nAgain = 0, nNoMem = 0, nSends = 0;
    for (size_t off = 0; off < len; ) {
        const size_t want = (len - off) > 1460 ? 1460 : (len - off);
        const int n = send(fd, body + off, want, MSG_DONTWAIT);
        if (n > 0) { off += (size_t)n; progress = millis(); ++nSends; continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOMEM) && millis() - progress < 8000) {
            // A full send buffer frees as ACKs come back: wait on the socket for that, not on a
            // fixed sleep, which held a 130 KB upload to ~160 KB/s (and to a few seconds when
            // ENOMEM's 20 ms sleeps kicked in). ENOMEM is the WiFi driver's own buffers, which
            // drain within a frame or two.
            if (errno == ENOMEM) { ++nNoMem; vTaskDelay(pdMS_TO_TICKS(4)); continue; }
            ++nAgain;
            fd_set w; FD_ZERO(&w); FD_SET(fd, &w);
            timeval tv = { 0, 100000 };
            select(fd + 1, nullptr, &w, nullptr, &tv);
            continue;
        }
        Serial.printf("[dave] send stopped at %u/%u bytes (errno %d, internal free %u)\n", (unsigned)off,
                      (unsigned)len, errno, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        r.status = -4;
        return r;
    }
    s_timing.upload = millis() - mark; mark = millis();
    if (len > 16384)
        Serial.printf("[dave] sent %u B in %lu ms: %lu sends, %lu EAGAIN, %lu ENOMEM\n", (unsigned)len,
                      (unsigned long)s_timing.upload, (unsigned long)nSends, (unsigned long)nAgain,
                      (unsigned long)nNoMem);
    const uint32_t until = millis() + timeoutMs;
    String line;
    long contentLength = -1;
    bool first = true;
    for (;;) {                                     // status line and headers
        if (millis() > until) { r.status = -5; return r; }
        if (!c.available()) { if (!c.connected()) { r.status = -6; return r; } delay(5); continue; }
        line = c.readStringUntil('\n');
        line.trim();
        if (first) { r.status = line.substring(9, 12).toInt(); first = false; s_timing.wait = millis() - mark; mark = millis(); continue; }
        if (line.length() == 0) break;
        const int colon = line.indexOf(':');
        if (colon < 0) continue;
        String name = line.substring(0, colon); name.toLowerCase();
        String value = line.substring(colon + 1); value.trim();
        if (name == "content-length") contentLength = value.toInt();
        else if (name == "x-dave-sig") snprintf(r.sig, sizeof(r.sig), "%s", value.c_str());
    }
    if (contentLength < 0 || contentLength > 8 * 1024 * 1024) { r.status = -7; return r; }
    r.body = ps_alloc((size_t)contentLength);
    if (!r.body) { r.status = -8; return r; }
    size_t got = 0;
    while (got < (size_t)contentLength) {
        if (millis() > until) { heap_caps_free(r.body); r.body = nullptr; r.status = -5; return r; }
        const int n = c.read(r.body + got, (size_t)contentLength - got);
        if (n > 0) got += (size_t)n;
        else if (!c.connected() && !c.available()) break;
        else delay(2);
    }
    if (got != (size_t)contentLength) { heap_caps_free(r.body); r.body = nullptr; r.status = -6; return r; }
    s_timing.read = millis() - mark;
    r.len = got;
    return r;
}

// Pull "key":"value" out of a small JSON reply without a JSON library on this path.
bool json_str(const uint8_t *body, size_t len, const char *key, char *out, size_t cap) {
    char pat[32]; snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *b = (const char *)body;
    const char *end = b + len;
    const size_t pl = strlen(pat);
    for (const char *p = b; p + pl <= end; ++p) {
        if (memcmp(p, pat, pl) != 0) continue;
        p += pl;
        size_t n = 0;
        // JSON escapes: Apple's encoder writes "/" as "\/", and base64 is full of slashes.
        while (p < end && *p != '"' && n + 1 < cap) {
            if (*p == '\\' && p + 1 < end) {
                ++p;
                const char e = *p++;
                out[n++] = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;   // \/ \" \\ stay as themselves
                continue;
            }
            out[n++] = *p++;
        }
        out[n] = '\0';
        return true;
    }
    return false;
}

// ---- jobs ----
void run_pairing() {
    s_state = dave_link::State::Finding;
    if (!discover()) { set_error("Dave isn't on this network. Turn on the Orb listener in Dave."); s_state = dave_link::State::Failed; return; }
    uint8_t priv[32], pub[32];
    esp_fill_random(priv, 32);
    if (!x25519_public(priv, pub)) { set_error("Key generation failed."); s_state = dave_link::State::Failed; return; }
    unsigned char pubB64[48]; size_t bl = 0;
    mbedtls_base64_encode(pubB64, sizeof(pubB64), &bl, pub, 32); pubB64[bl] = 0;
    char body[160];
    const int n = snprintf(body, sizeof(body), "{\"device\":\"%s\",\"pub\":\"%s\"}", s_name, (const char *)pubB64);
    Reply r = http("POST", "/orb/v1/pair", nullptr, (const uint8_t *)body, n, "application/json", 8000, false);
    char pairing[24] = "", davePubB64[64] = "";
    if (r.status != 200 || !json_str(r.body, r.len, "pairing", pairing, sizeof(pairing)) ||
        !json_str(r.body, r.len, "pub", davePubB64, sizeof(davePubB64))) {
        set_error("Dave refused to pair (%d).", r.status);
        if (r.body) heap_caps_free(r.body);
        s_state = dave_link::State::Failed; return;
    }
    heap_caps_free(r.body);
    uint8_t davePub[32]; size_t dl = 0;
    uint8_t shared[32], key[32];
    char code[5];
    if (mbedtls_base64_decode(davePub, 32, &dl, (const uint8_t *)davePubB64, strlen(davePubB64)) != 0 || dl != 32 ||
        !x25519_shared(priv, davePub, shared) || !derive(shared, pub, davePub, key, code)) {
        set_error("Key exchange failed."); s_state = dave_link::State::Failed; return;
    }
    memset(priv, 0, sizeof(priv)); memset(shared, 0, sizeof(shared));
    portENTER_CRITICAL(&s_mux); memcpy(s_code, code, 5); portEXIT_CRITICAL(&s_mux);
    s_state = dave_link::State::Waiting;
    Serial.printf("[dave] pairing code %s, waiting for approval\n", code);
    char target[48]; snprintf(target, sizeof(target), "/orb/v1/pair/%s", pairing);
    const uint32_t start = millis();
    while (millis() - start < PAIR_WAIT_MS && s_job == Job::Pair) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        Reply p = http("GET", target, nullptr, nullptr, 0, nullptr, 5000, false);
        char st[16] = "";
        if (p.status == 200) json_str(p.body, p.len, "state", st, sizeof(st));
        if (!strcmp(st, "approved")) {
            char h[65], want[65], dev[16] = "";
            sha256_hex(p.body, p.len, h);
            response_mac(key, 0, 200, h, want);
            json_str(p.body, p.len, "device", dev, sizeof(dev));
            heap_caps_free(p.body);
            if (!same(want, p.sig, 64) || !dev[0]) { set_error("The approval wasn't signed with our key. Not trusted."); break; }
            memcpy(s_key, key, 32); s_haveKey = true;
            snprintf(s_device, sizeof(s_device), "%s", dev);
            s_counter = 0; s_reserved = CTR_BLOCK;
            save_pairing();
            s_code[0] = '\0';
            s_error[0] = '\0';
            s_state = dave_link::State::Paired;
            Serial.printf("[dave] paired as %s with %s:%u\n", s_device, s_host, s_port);
            return;
        }
        if (p.body) heap_caps_free(p.body);
        if (st[0] && strcmp(st, "pending")) { set_error("Pairing %s in Dave.", st); break; }
    }
    if (s_error[0] == '\0') set_error("Pairing timed out.");
    s_code[0] = '\0';
    s_state = s_haveKey ? dave_link::State::Paired : dave_link::State::Failed;
}

void run_ping() {
    uint8_t *out = nullptr; size_t len = 0;
    const int st = dave_link::request("GET", "/orb/v1/ping", nullptr, 0, nullptr, &out, &len, 5000);
    char msg[sizeof(s_ping)];
    if (st == 200) snprintf(msg, sizeof(msg), "ok: %.*s", (int)(len > 80 ? 80 : len), (const char *)out);
    else snprintf(msg, sizeof(msg), "failed (%d): %s", st, s_error);
    dave_link::release(out);
    portENTER_CRITICAL(&s_mux); memcpy(s_ping, msg, sizeof(msg)); portEXIT_CRITICAL(&s_mux);
    Serial.printf("[dave] ping %s\n", msg);
}

void worker(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const Job j = s_job;
        if (j == Job::Pair) run_pairing();
        else if (j == Job::Ping) run_ping();
        else if (j == Job::Custom && s_custom) s_custom();
        s_job = Job::None;
    }
}

// ---- the code on screen (core 1) ----
void hide_panel() {
    if (!s_panel) return;
    lv_obj_del(s_panel); s_panel = nullptr;
    if (lv_obj_t *scr = lv_scr_act()) lv_obj_invalidate(scr);
    lv_obj_invalidate(lv_layer_top());
}
void show_panel(const char *code) {
    hide_panel();
    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_panel, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_panel, 0, 0);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *t = lv_label_create(s_panel);
    lv_label_set_text(t, "Pair with Dave");
    lv_obj_set_style_text_color(t, lv_color_hex(0x9aa4b0), 0);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, -80);
    lv_obj_t *c = lv_label_create(s_panel);
    lv_label_set_text(c, code);
    lv_obj_set_style_text_color(c, lv_color_white(), 0);
    lv_obj_set_style_text_font(c, &lv_font_montserrat_48, 0);
    lv_obj_align(c, LV_ALIGN_CENTER, 0, -8);
    lv_obj_t *h = lv_label_create(s_panel);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(h, 300);
    lv_label_set_text(h, "Approve in Dave on your Mac only if it shows the same code");
    lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(h, lv_color_hex(0x5a636e), 0);
    lv_obj_set_style_text_font(h, &lv_font_montserrat_16, 0);
    lv_obj_align(h, LV_ALIGN_CENTER, 0, 70);
    lv_refr_now(NULL);
}

}  // namespace

void dave_link::begin() {
    load();
    s_reqLock = xSemaphoreCreateMutex();
    // 8 KB, internal RAM, and the only task that talks to Dave: pairing, pings and the
    // Assistant's questions (post()). One stack instead of two saves ~6 KB of the internal RAM
    // WiFi needs, and it must be internal: lwIP asserts if a TCP connect runs on a PSRAM stack.
    xTaskCreatePinnedToCore(worker, "dave", 8192, nullptr, 1, &s_task, 0);
    Serial.printf("[dave] %s\n", s_haveKey ? "paired" : "not paired");
}

void dave_link::tick() {
    if (s_clearPending) {
        s_clearPending = false;
        Preferences p; p.begin(NVS_NS, false); p.clear(); p.end();
    }
    if (s_reservePending) {
        s_reservePending = false;
        portENTER_CRITICAL(&s_mux);
        const uint64_t r = (s_counter > s_reserved ? s_counter : s_reserved) + CTR_BLOCK;
        portEXIT_CRITICAL(&s_mux);
        Preferences p; p.begin(NVS_NS, false); p.putULong64("ctr", r); p.end();
        portENTER_CRITICAL(&s_mux); s_reserved = r; portEXIT_CRITICAL(&s_mux);   // only once it is on flash
    }
    if (s_savePending) { s_savePending = false; save_pairing(); }
    char code[5];
    portENTER_CRITICAL(&s_mux); memcpy(code, s_code, 5); portEXIT_CRITICAL(&s_mux);
    const bool want = s_state == State::Waiting && code[0];
    if (want && !s_panel) show_panel(code);
    else if (!want && s_panel) hide_panel();
}

dave_link::State dave_link::state() { return s_state; }
bool dave_link::paired() { return s_haveKey && s_device[0]; }
const char *dave_link::code() { return s_code; }
const char *dave_link::lastError() { return s_error; }
const char *dave_link::lastPing() { return s_ping; }
const char *dave_link::host() {
    static char b[40];
    snprintf(b, sizeof(b), "%s:%u", s_host, s_port);
    return b;
}

bool dave_link::startPairing(const char *name) {
    if (s_job != Job::None || !s_task) return false;
    snprintf(s_name, sizeof(s_name), "%s", name && *name ? name : "Orb");
    s_error[0] = '\0';
    s_job = Job::Pair;
    xTaskNotifyGive(s_task);
    return true;
}

bool dave_link::post(void (*job)()) {
    if (s_job != Job::None || !s_task || !job) return false;
    s_custom = job;
    s_job = Job::Custom;
    xTaskNotifyGive(s_task);
    return true;
}

bool dave_link::ping() {
    if (s_job != Job::None || !s_task) return false;
    s_job = Job::Ping;
    xTaskNotifyGive(s_task);
    return true;
}

void dave_link::forget() {
    s_clearPending = true;                       // the NVS wipe happens in tick(), see above
    memset(s_key, 0, sizeof(s_key));
    s_haveKey = false; s_device[0] = '\0'; s_counter = s_reserved = 0;
    s_state = State::Unpaired;
}

bool dave_link::setHost(const char *hostPort) {
    if (!hostPort) return false;
    const char *colon = strrchr(hostPort, ':');
    IPAddress ip;
    char h[32];
    const size_t hl = colon ? (size_t)(colon - hostPort) : strlen(hostPort);
    if (hl == 0 || hl >= sizeof(h)) return false;
    memcpy(h, hostPort, hl); h[hl] = '\0';
    if (!ip.fromString(h)) return false;
    const long port = colon ? atol(colon + 1) : 8790;
    if (port <= 0 || port > 65535) return false;
    snprintf(s_host, sizeof(s_host), "%s", h);
    s_port = (uint16_t)port;
    Preferences p; p.begin(NVS_NS, false); p.putString("host", s_host); p.putUShort("port", s_port); p.end();
    return true;
}

void dave_link::release(uint8_t *buf) { if (buf) heap_caps_free(buf); }
dave_link::Timing dave_link::lastTiming() { return s_timing; }

void dave_link::reserveAhead(uint32_t n) {
    portENTER_CRITICAL(&s_mux);
    const bool short_ = s_counter + n > s_reserved;
    portEXIT_CRITICAL(&s_mux);
    // tick() reserves a whole block past the higher of the two, CTR_BLOCK >= any n asked for.
    if (short_) s_reservePending = true;
}

namespace {
int signed_request(const char *method, const char *target, const uint8_t *body, size_t len,
                   const char *ctype, uint8_t **out, size_t *outLen, uint32_t timeoutMs, bool quick);
}

int dave_link::quickPost(const char *target, uint32_t timeoutMs) {
    return signed_request("POST", target, nullptr, 0, nullptr, nullptr, nullptr, timeoutMs, true);
}

int dave_link::request(const char *method, const char *target, const uint8_t *body, size_t len,
                       const char *ctype, uint8_t **out, size_t *outLen, uint32_t timeoutMs) {
    return signed_request(method, target, body, len, ctype, out, outLen, timeoutMs, false);
}

namespace {
int signed_request(const char *method, const char *target, const uint8_t *body, size_t len,
                   const char *ctype, uint8_t **out, size_t *outLen, uint32_t timeoutMs, bool quick) {
    if (out) *out = nullptr;
    if (outLen) *outLen = 0;
    if (!dave_link::paired()) { set_error("Not paired with Dave."); return -10; }
    const time_t now = time(nullptr);
    if (now < 1700000000) { set_error("The Orb's clock isn't set yet."); return -11; }
    if (xSemaphoreTake(s_reqLock, pdMS_TO_TICKS(timeoutMs)) != pdTRUE) { set_error("Busy."); return -12; }
    // DHCP may have moved Dave since pairing: look again when the remembered address fails.
    char hash[65], sig[65], headers[256];
    sha256_hex(body ? body : (const uint8_t *)"", len, hash);
    Reply r;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const uint64_t counter = next_counter();
        if (counter == 0) { xSemaphoreGive(s_reqLock); set_error("Busy."); return -14; }
        request_mac(s_key, method, target, counter, (int64_t)now, hash, sig);
        snprintf(headers, sizeof(headers), "X-Orb-Device: %s\r\nX-Orb-Counter: %llu\r\nX-Orb-Time: %lld\r\nX-Orb-Sig: %s\r\n",
                 s_device, (unsigned long long)counter, (long long)now, sig);
        r = http(method, target, headers, body, len, ctype, timeoutMs, quick);
        if (r.status == -3 && attempt == 0 && !quick && discover()) { s_savePending = true; continue; }
        if (r.status > 0) {
            char bh[65], want[65];
            sha256_hex(r.body ? r.body : (const uint8_t *)"", r.len, bh);
            response_mac(s_key, counter, r.status, bh, want);
            if (!same(want, r.sig, 64)) {
                if (r.body) heap_caps_free(r.body);
                xSemaphoreGive(s_reqLock);
                set_error(r.status == 401 ? "Dave doesn't know this Orb any more. Pair again." : "Reply not signed by Dave.");
                return r.status == 401 ? -401 : -13;
            }
        }
        break;
    }
    xSemaphoreGive(s_reqLock);
    if (r.status < 0) { set_error("Can't reach Dave (%d).", r.status); return r.status; }
    if (out) *out = r.body; else if (r.body) heap_caps_free(r.body);
    if (outLen) *outLen = r.len;
    return r.status;
}
}  // namespace

bool dave_link::selfTest(char *report, size_t cap) {
    // Vectors produced by Dave's own CryptoKit code (OrbProtocol.swift) with fixed keys.
    uint8_t orbPriv[32], davePriv[32];
    for (int i = 0; i < 32; ++i) { orbPriv[i] = 0x10 + i; davePriv[i] = 0x80 + i; }
    const char *wOrbPub  = "d89e3bad79437dbed9f843418304f460ff05c7fe81fe4a9577a804cb9367ff66";
    const char *wDavePub = "493e82fc74464a59268817623d2053c5eb8e2cc4a988b4fee179ec6b010d531d";
    const char *wShared  = "e4b59875ffce45128f49137d01565539d24e319ec3796eda598ed17ceccf7c70";
    const char *wKey     = "fb4f42f7dd1ecaa00fbcbd620381a02ea638a0e2028e2c556e0540e17ad0d0f9";
    const char *wCode    = "7142";
    const char *wReq     = "c6866eb8b928f9b2d1c179d63ab8a3e8fa660255f053955f35c73eb98e13a64d";
    const char *wResp    = "53e10db1ed2b07d42acfa6691ec106a83071149e38d91601a111c25dd64dcc51";
    uint8_t orbPub[32], davePub[32], shared[32], key[32];
    char h[65], code[5] = "", mac[65], bodyHash[65];
    int fails = 0, n = 0;
    auto line = [&](const char *what, bool ok) {
        if (!ok) ++fails;
        n += snprintf(report + n, n < (int)cap ? cap - n : 0, "%-8s %s\n", what, ok ? "ok" : "MISMATCH");
    };
    line("orbPub", x25519_public(orbPriv, orbPub) && (hex(orbPub, 32, h), !strcmp(h, wOrbPub)));
    line("davePub", x25519_public(davePriv, davePub) && (hex(davePub, 32, h), !strcmp(h, wDavePub)));
    line("shared", x25519_shared(orbPriv, davePub, shared) && (hex(shared, 32, h), !strcmp(h, wShared)));
    const bool d = derive(shared, orbPub, davePub, key, code);
    line("key", d && (hex(key, 32, h), !strcmp(h, wKey)));
    line("code", d && !strcmp(code, wCode));
    const char *body = "{\"text\":\"hello\"}";
    sha256_hex((const uint8_t *)body, strlen(body), bodyHash);
    request_mac(key, "POST", "/orb/v1/ask?provider=chatgpt", 42, 1764000000, bodyHash, mac);
    line("reqMAC", !strcmp(mac, wReq));
    response_mac(key, 42, 200, bodyHash, mac);
    line("respMAC", !strcmp(mac, wResp));
    snprintf(report + n, n < (int)cap ? cap - n : 0, "%s\n", fails ? "FAIL" : "PASS");
    return fails == 0;
}

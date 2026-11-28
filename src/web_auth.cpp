#include "web_auth.h"
#include <Arduino.h>
#include <esp_random.h>
#include <lvgl.h>

namespace {

constexpr uint32_t CODE_TTL_MS      = 90 * 1000;
constexpr int      CODE_TRIES       = 5;
constexpr uint32_t SESSION_IDLE_MS  = 30 * 60 * 1000;
constexpr int      MAX_SESSIONS     = 4;
constexpr int      TOKEN_HEX        = 32;   // 128 bits

struct Session { char token[TOKEN_HEX + 1]; uint32_t usedMs; bool live; };
Session  s_sessions[MAX_SESSIONS] = {};
char     s_code[7] = "";
uint32_t s_codeMs = 0;
int      s_codeTries = 0;
lv_obj_t *s_panel = nullptr;

bool same(const char *a, const char *b, size_t n) {
    uint8_t diff = 0;
    for (size_t i = 0; i < n; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

void random_hex(char *out, int hexChars) {
    for (int i = 0; i < hexChars; i += 8) {
        char w[9];
        snprintf(w, sizeof(w), "%08lx", (unsigned long)esp_random());
        memcpy(out + i, w, (hexChars - i) < 8 ? (hexChars - i) : 8);
    }
    out[hexChars] = '\0';
}

// Same treatment as knob_help::dismiss: a deleted top-layer panel can leave a strip behind
// until something redraws that region, so invalidate now and once more a moment later.
void hide_code() {
    s_code[0] = '\0';
    if (!s_panel) return;
    lv_obj_del(s_panel);
    s_panel = nullptr;
    if (lv_obj_t *scr = lv_scr_act()) lv_obj_invalidate(scr);
    lv_obj_invalidate(lv_layer_top());
    lv_timer_t *again = lv_timer_create([](lv_timer_t *t) {
        if (lv_obj_t *scr = lv_scr_act()) lv_obj_invalidate(scr);
        lv_obj_invalidate(lv_layer_top());
        lv_timer_del(t);
    }, 150, nullptr);
    if (again) lv_timer_set_repeat_count(again, 1);
}

void show_code() {
    // A fresh code every time one is asked for, so an old one read over a shoulder is dead.
    const uint32_t n = esp_random() % 1000000u;
    snprintf(s_code, sizeof(s_code), "%06lu", (unsigned long)n);
    s_codeMs = millis();
    s_codeTries = 0;
    if (s_panel) lv_obj_del(s_panel);

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_panel, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_panel, 0, 0);
    lv_obj_set_style_radius(s_panel, 0, 0);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(s_panel);
    lv_label_set_text(title, "Web access code");
    lv_obj_set_style_text_color(title, lv_color_hex(0x9aa4b0), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -70);

    char spaced[8];
    snprintf(spaced, sizeof(spaced), "%.3s %.3s", s_code, s_code + 3);
    lv_obj_t *code = lv_label_create(s_panel);
    lv_label_set_text(code, spaced);
    lv_obj_set_style_text_color(code, lv_color_white(), 0);
    lv_obj_set_style_text_font(code, &lv_font_montserrat_48, 0);
    lv_obj_align(code, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *hint = lv_label_create(s_panel);
    lv_label_set_text(hint, "type it into the browser");
    lv_obj_set_style_text_color(hint, lv_color_hex(0x5a636e), 0);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 70);
    lv_refr_now(NULL);
    Serial.println("[web_auth] access code shown on screen");
}

const char *session_token(WebServer &web) {
    static char tok[TOKEN_HEX + 1];
    tok[0] = '\0';
    if (web.hasHeader("X-Orb-Session")) {
        snprintf(tok, sizeof(tok), "%s", web.header("X-Orb-Session").c_str());
        return tok;
    }
    if (!web.hasHeader("Cookie")) return tok;
    const String c = web.header("Cookie");
    const int at = c.indexOf("orb_s=");
    if (at < 0) return tok;
    snprintf(tok, sizeof(tok), "%s", c.substring(at + 6, at + 6 + TOKEN_HEX).c_str());
    return tok;
}

const char LOGIN_PAGE[] PROGMEM = R"HTML(<!doctype html><meta name=viewport content="width=device-width,initial-scale=1">
<title>Orb access</title><style>
body{font:16px system-ui;margin:0;padding:28px 20px;background:#101418;color:#e8edf2;max-width:420px}
h1{font-size:20px;margin:0 0 6px}p{color:#98a2ad;line-height:1.5}
input{font:28px ui-monospace,monospace;letter-spacing:.2em;width:9ch;padding:8px 10px;border:1px solid #3a444f;border-radius:9px;background:#161c22;color:#fff}
button{font:15px system-ui;padding:9px 14px;border:1px solid #3a444f;border-radius:9px;background:none;color:#c7ced6;cursor:pointer;margin:6px 6px 0 0}
#m{margin-top:14px;color:#ff8a6a}
</style>
<h1>Confirm you're at the Orb</h1>
<p>Changing this Orb over WiFi needs the code it shows on its screen.</p>
<button id=s>Show code on the Orb</button>
<form id=f method=POST action=/auth/login>
<p><input name=code inputmode=numeric autocomplete=one-time-code maxlength=7 placeholder="000000"></p>
<input type=hidden name=next id=n><button>Continue</button></form>
<div id=m></div>
<script>
const q=new URLSearchParams(location.search);document.getElementById('n').value=q.get('next')||'/';
if(q.get('bad'))document.getElementById('m').textContent='That code did not match. Ask for a new one.';
document.getElementById('s').onclick=async()=>{await fetch('/auth/code',{method:'POST'});
 document.getElementById('m').textContent='';document.querySelector('input[name=code]').focus();};
</script>)HTML";

}  // namespace

bool web_auth::authorized(WebServer &web) {
    const char *tok = session_token(web);
    if (strlen(tok) != TOKEN_HEX) return false;
    const uint32_t now = millis();
    for (Session &s : s_sessions) {
        if (!s.live) continue;
        if (now - s.usedMs > SESSION_IDLE_MS) { s.live = false; continue; }
        if (same(s.token, tok, TOKEN_HEX)) { s.usedMs = now; return true; }
    }
    return false;
}

bool web_auth::require(WebServer &web, bool page) {
    if (authorized(web)) return true;
    if (page) {
        web.sendHeader("Location", String("/auth?next=") + web.uri());
        web.send(303, "text/plain", "");
    } else {
        web.send(401, "text/plain", "Orb access code required: open /auth in a browser");
    }
    return false;
}

void web_auth::begin(WebServer &web) {
    static const char *headers[] = { "Cookie", "X-Orb-Session" };
    web.collectHeaders(headers, 2);

    web.on("/auth", HTTP_GET, [&web]{ web.send_P(200, "text/html", LOGIN_PAGE); });
    web.on("/auth/code", HTTP_POST, [&web]{ show_code(); web.send(204, "text/plain", ""); });
    web.on("/auth/login", HTTP_POST, [&web]{
        String next = web.arg("next");
        if (!next.startsWith("/") || next.startsWith("//")) next = "/";   // same origin only
        String code = web.arg("code");
        code.replace(" ", "");
        const bool live = s_code[0] && millis() - s_codeMs < CODE_TTL_MS && s_codeTries < CODE_TRIES;
        if (live) ++s_codeTries;
        if (!live || code.length() != 6 || !same(code.c_str(), s_code, 6)) {
            if (s_codeTries >= CODE_TRIES) hide_code();
            web.sendHeader("Location", "/auth?bad=1&next=" + next);
            web.send(303, "text/plain", "");
            return;
        }
        hide_code();
        // The oldest slot gives way, so a fifth browser signs in rather than being refused.
        Session *slot = &s_sessions[0];
        for (Session &s : s_sessions) {
            if (!s.live) { slot = &s; break; }
            if (s.usedMs < slot->usedMs) slot = &s;
        }
        random_hex(slot->token, TOKEN_HEX);
        slot->usedMs = millis();
        slot->live = true;
        web.sendHeader("Set-Cookie", String("orb_s=") + slot->token +
                       "; Path=/; HttpOnly; SameSite=Strict; Max-Age=86400");
        if (web.hasArg("format") && web.arg("format") == "token") {
            web.send(200, "text/plain", slot->token);
            return;
        }
        web.sendHeader("Location", next);
        web.send(303, "text/plain", "");
        Serial.println("[web_auth] browser signed in");
    });
}

void web_auth::tick() {
    if (s_code[0] && millis() - s_codeMs >= CODE_TTL_MS) hide_code();
}

#pragma once
// Who may change this Orb over WiFi. Device only.
//
// The web server answers anyone on the network, so every route that writes something (theme
// files, settings, WiFi, a reboot, a firmware image) needs proof that the person asking is
// standing at this Orb. That proof is a one-time code the Orb shows on its own screen: whoever
// can read it can type it into /auth and gets a session. Read-only routes (/health,
// /themes.json, the diagnostics) stay open.
//
// A session is a 128-bit random token held in RAM only, sent back as the orb_s cookie (pages,
// and the fetches they make) or the X-Orb-Session header (scripts). It ends after
// SESSION_IDLE_MS without use, or at reboot. Nothing about it is stored, so there is nothing to
// steal from the card or NVS.
//
// Plain HTTP means a token can be read off the network while it is in use. The idle expiry
// bounds that, and a reboot ends every session. Voice requests to Dave do not use this: they
// are signed per request (see dave_link).
#include <WebServer.h>

namespace web_auth {
    // Register /auth (the page), /auth/code (show a code on screen) and /auth/login.
    // Call before WebServer::begin(), after any collectHeaders() of the caller's own.
    void begin(WebServer &web);

    // For a handler that changes something. True when the request carries a live session.
    // Otherwise it has already answered: 401 for an API call, or a redirect to /auth for a
    // page (page = true), and the handler must return without doing anything.
    bool require(WebServer &web, bool page = false);

    // The same check without answering, for upload callbacks that cannot send a reply yet.
    bool authorized(WebServer &web);

    // Every loop pass: hides the code once it expires.
    void tick();
}

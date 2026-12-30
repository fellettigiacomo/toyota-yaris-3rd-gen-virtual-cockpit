#include "maintenance_ui.h"
#include "ambient_wled_firmware.h"
#include "colors.h"
#include "fonts/fonts.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace MaintenanceUi {

namespace {

using Maintenance::Note;
using Maintenance::Phase;

constexpr int16_t kScreenW = 640;
constexpr int16_t kScreenH = 172;
constexpr lv_coord_t kMargin = 20;

// Ready layout: the QR code on a white tile (its quiet zone) at the left,
// the text column right of it.
constexpr lv_coord_t kTileSize = 148;
constexpr lv_coord_t kTileX = 12;
constexpr lv_coord_t kTileY = (kScreenH - kTileSize) / 2;
constexpr lv_coord_t kQrSize = 132;
constexpr lv_coord_t kTextX = kTileX + kTileSize + 18; // 178

// Vertical centres of the text rows, both layouts.
constexpr lv_coord_t kTitleCy = 22;
constexpr lv_coord_t kBigCy = 66;
constexpr lv_coord_t kLineCy = 106;
constexpr lv_coord_t kNoteCy = 144;

// Working layout: the bar.
constexpr lv_coord_t kBarY = 140;
constexpr lv_coord_t kBarH = 6;
constexpr lv_coord_t kBarW = kScreenW - 2 * kMargin;
constexpr lv_coord_t kSweepW = 140; // the indeterminate bar's moving part
constexpr uint32_t kSweepMs = 1100;

constexpr lv_coord_t kDotSize = 10;
constexpr lv_opa_t kTitleOpa = 184;
constexpr lv_opa_t kLineOpa = 204;

const lv_color_t kAmber = LV_COLOR_MAKE(0xff, 0xb0, 0x20);

lv_obj_t *g_root = nullptr;
lv_obj_t *g_title = nullptr;
lv_obj_t *g_hint = nullptr;
lv_obj_t *g_big = nullptr;
lv_obj_t *g_pct = nullptr;       // working: the percentage, right of the phase
lv_obj_t *g_line = nullptr;
lv_obj_t *g_lineValue = nullptr; // hotspot: the password, brighter, after "Password"
lv_obj_t *g_lineExtra = nullptr; // hotspot: the page's address, dimmed, after the password
lv_obj_t *g_noteDot = nullptr;
lv_obj_t *g_note = nullptr;
lv_obj_t *g_tile = nullptr;
lv_obj_t *g_qr = nullptr;
lv_obj_t *g_track = nullptr;
lv_obj_t *g_bar = nullptr;

Maintenance::Status g_shown; // what is on screen, to touch only what changed
bool g_valid = false;
bool g_sweeping = false;
char g_qrText[256] = {};

lv_obj_t *makeBox(lv_obj_t *parent) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, lv_coord_t cy, lv_coord_t letterSpace = 0) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, Colors::kText, 0);
    lv_obj_set_style_text_letter_space(l, letterSpace, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_y(l, static_cast<lv_coord_t>(cy - font->line_height / 2));
    return l;
}

lv_coord_t textWidth(const char *txt, const lv_font_t *font, lv_coord_t letterSpace) {
    lv_point_t size;
    lv_txt_get_size(&size, txt, font, letterSpace, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

// A label that starts at x and may run to the right margin, no further.
void place(lv_obj_t *l, lv_coord_t x, lv_coord_t right = kScreenW - kMargin) {
    lv_obj_set_x(l, x);
    lv_obj_set_width(l, static_cast<lv_coord_t>(right - x));
}

void setText(lv_obj_t *l, const char *txt) {
    if (strcmp(lv_label_get_text(l), txt) != 0) lv_label_set_text(l, txt);
}

void show(lv_obj_t *o, bool visible) {
    if (visible) {
        lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

// --- bar ---------------------------------------------------------------------

void sweepExec(void *obj, int32_t v) { lv_obj_set_x(static_cast<lv_obj_t *>(obj), static_cast<lv_coord_t>(v)); }

void setSweep(bool on) {
    if (on == g_sweeping) return;
    g_sweeping = on;
    lv_anim_del(g_bar, sweepExec);
    if (on) {
        lv_obj_set_width(g_bar, kSweepW);
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, g_bar);
        lv_anim_set_exec_cb(&a, sweepExec);
        lv_anim_set_values(&a, -kSweepW, kBarW);
        lv_anim_set_time(&a, kSweepMs);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&a);
    } else {
        lv_obj_set_x(g_bar, 0);
    }
}

void setProgress(int pct) {
    setSweep(false);
    lv_obj_set_width(g_bar, static_cast<lv_coord_t>(kBarW * pct / 100));
}

// --- what each state says ------------------------------------------------------

struct NoteLook {
    lv_color_t color;
    char text[96];
};

bool noteLook(const Maintenance::Status &s, NoteLook &look) {
    const char *build = Maintenance::buildName();
    switch (s.note) {
    case Note::None: return false;
    case Note::UpToDate:
        look.color = Colors::kChgGreen;
        snprintf(look.text, sizeof(look.text), "UP TO DATE \xC2\xB7 %s", build);
        return true;
    case Note::Updated:
        look.color = Colors::kAccentCyan;
        snprintf(look.text, sizeof(look.text), "UPDATED TO %s", build);
        return true;
    case Note::CheckFailed:
        look.color = kAmber;
        snprintf(look.text, sizeof(look.text), "COULD NOT CHECK FOR UPDATES \xC2\xB7 NO INTERNET?");
        return true;
    case Note::UpdateFailed:
        look.color = Colors::kPwrRed;
        snprintf(look.text, sizeof(look.text), "UPDATE FAILED \xC2\xB7 STILL ON %s", build);
        return true;
    case Note::RolledBack:
        look.color = Colors::kPwrRed;
        snprintf(look.text, sizeof(look.text), "NEW BUILD DID NOT START \xC2\xB7 KEPT %s", build);
        return true;
    case Note::NoNetwork:
        look.color = Colors::kMutedText;
        snprintf(look.text, sizeof(look.text), "NO NETWORK SAVED YET \xC2\xB7 SET ONE ON THE PAGE");
        return true;
    case Note::NetworkNotFound:
        look.color = kAmber;
        snprintf(look.text, sizeof(look.text), "SAVED NETWORK NOT FOUND");
        return true;
    case Note::LedsSynced:
        look.color = Colors::kChgGreen;
        snprintf(look.text, sizeof(look.text), "LED SCENES SENT TO WLED");
        return true;
    case Note::LedSyncFailed:
        look.color = kAmber;
        snprintf(look.text, sizeof(look.text), "LED SCENES NOT SENT \xC2\xB7 SEE THE PAGE");
        return true;
    case Note::WledUpdated:
        look.color = Colors::kAccentCyan;
        snprintf(look.text, sizeof(look.text), "WLED UPDATED TO %s", AmbientWledFirmware::kVersion);
        return true;
    case Note::WledNotUpdated:
        look.color = kAmber;
        snprintf(look.text, sizeof(look.text), "WLED NOT UPDATED \xC2\xB7 SEE THE PAGE");
        return true;
    case Note::KeySetup:
        look.color = Colors::kAccentCyan;
        snprintf(look.text, sizeof(look.text), "SETTING UP THE KEY \xC2\xB7 FOLLOW THE PAGE");
        return true;
    }
    return false;
}

void setQr(const char *text) {
    if (strcmp(text, g_qrText) == 0) return;
    snprintf(g_qrText, sizeof(g_qrText), "%s", text);
    lv_qrcode_update(g_qr, g_qrText, static_cast<uint32_t>(strlen(g_qrText)));
}

// The QR code a phone camera turns into "join this network": the cockpit's
// page then opens by itself (captive portal).
void wifiQr(char *dst, size_t n, const char *ssid, const char *password) {
    // ; , : \ " in either field would need escaping; neither the fixed SSID
    // nor a generated password has any, and a typed one is escaped here.
    auto esc = [](char *out, size_t m, const char *in) {
        size_t o = 0;
        for (; *in && o + 2 < m; in++) {
            if (strchr("\\;,:\"", *in)) out[o++] = '\\';
            out[o++] = *in;
        }
        out[o] = '\0';
    };
    char s[80], p[140];
    esc(s, sizeof(s), ssid);
    esc(p, sizeof(p), password);
    snprintf(dst, n, "WIFI:T:WPA;S:%s;P:%s;;", s, p);
}

void layoutWorking(const Maintenance::Status &s) {
    show(g_tile, false);
    show(g_lineValue, false);
    show(g_lineExtra, false);
    show(g_noteDot, false);
    show(g_note, false);
    show(g_track, true);
    for (lv_obj_t *l : {g_title, g_big, g_line}) place(l, kMargin);

    const char *big = "";
    char line[96] = "";
    bool progress = false;
    switch (s.phase) {
    case Phase::Off:
    case Phase::Connecting:
        if (s.network[0]) {
            big = "CONNECTING";
            snprintf(line, sizeof(line), "%s", s.network);
        } else {
            big = "STARTING";
            snprintf(line, sizeof(line), "No network saved: opening the cockpit's own");
        }
        break;
    case Phase::Checking:
        big = "CHECKING";
        snprintf(line, sizeof(line), "Asking GitHub for the latest build");
        break;
    case Phase::Downloading:
        big = "UPDATING";
        snprintf(line, sizeof(line), "%s  \xE2\x86\x92  %s", Maintenance::buildName(), s.newBuild);
        progress = true;
        break;
    case Phase::Uploading:
        big = "INSTALLING";
        snprintf(line, sizeof(line), "firmware.bin from the phone");
        progress = true;
        break;
    case Phase::Restarting:
        big = "RESTARTING";
        snprintf(line, sizeof(line), "Into the new build \xC2\xB7 back in a few seconds");
        progress = true;
        break;
    case Phase::SyncingLeds:
        big = "SYNCING LEDS";
        snprintf(line, sizeof(line), "Sending the scenes to WLED");
        break;
    case Phase::CheckingWled:
        big = "CHECKING";
        snprintf(line, sizeof(line), "Asking WLED for its version");
        break;
    case Phase::UpdatingWled:
        big = "UPDATING LEDS";
        if (s.progressPct < 100) {
            snprintf(line, sizeof(line), "WLED  %s", s.newBuild);
            progress = true;
        } else {
            snprintf(line, sizeof(line), "WLED is restarting \xC2\xB7 up to a minute and a half");
        }
        break;
    case Phase::Online:
    case Phase::Hotspot: break; // not this layout
    }
    setText(g_big, big);
    setText(g_line, line);
    lv_obj_set_style_text_opa(g_line, kLineOpa, 0);

    // While something is being written the car must stay on: say so where
    // the exit hint usually is.
    bool writing = s.phase == Phase::Downloading || s.phase == Phase::Uploading || s.phase == Phase::Restarting ||
                   s.phase == Phase::UpdatingWled;
    setText(g_hint, writing ? "KEEP THE CAR ON" : "HOLD \xE2\x86\x93 TO EXIT");
    lv_obj_set_style_text_color(g_hint, writing ? kAmber : Colors::kText, 0);

    if (progress) {
        int pct = s.phase == Phase::Restarting ? 100 : s.progressPct;
        setProgress(pct);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d%%", pct);
        setText(g_pct, buf);
        show(g_pct, s.phase != Phase::Restarting);
    } else {
        setSweep(true);
        show(g_pct, false);
    }
}

void layoutReady(const Maintenance::Status &s) {
    setSweep(false);
    show(g_track, false);
    show(g_pct, false);
    show(g_tile, true);
    for (lv_obj_t *l : {g_title, g_big, g_line}) place(l, kTextX);
    setText(g_hint, "HOLD \xE2\x86\x93 TO EXIT");
    lv_obj_set_style_text_color(g_hint, Colors::kText, 0);

    char qr[256];
    if (s.phase == Phase::Online) {
        snprintf(qr, sizeof(qr), "http://%s/", s.address);
        setText(g_big, s.address);
        setText(g_line, "Scan to open the settings page");
        lv_obj_set_style_text_opa(g_line, kLineOpa, 0);
        show(g_lineValue, false);
        show(g_lineExtra, false);
    } else {
        wifiQr(qr, sizeof(qr), s.network, s.password);
        setText(g_big, s.network);
        // "Password" dimmed, the password itself bright: it is what gets typed.
        setText(g_line, "Password");
        lv_obj_set_style_text_opa(g_line, kTitleOpa, 0);
        lv_coord_t x = static_cast<lv_coord_t>(kTextX + textWidth("Password", &spacegrotesk_22_maint, 0) + 12);
        place(g_lineValue, x);
        setText(g_lineValue, s.password);
        show(g_lineValue, true);
        // Where the page is, should the phone not open it by itself.
        char extra[40];
        snprintf(extra, sizeof(extra), "\xC2\xB7  %s", s.address);
        place(g_lineExtra, static_cast<lv_coord_t>(x + textWidth(s.password, &spacegrotesk_22_maint, 2) + 14));
        setText(g_lineExtra, extra);
        show(g_lineExtra, true);
    }
    setQr(qr);

    NoteLook look;
    bool hasNote = noteLook(s, look);
    show(g_noteDot, hasNote);
    show(g_note, hasNote);
    if (hasNote) {
        lv_obj_set_style_bg_color(g_noteDot, look.color, 0);
        lv_obj_set_style_text_color(g_note, look.color, 0);
        setText(g_note, look.text);
    }
}

} // namespace

void build(lv_obj_t *parent) {
    g_root = makeBox(parent);
    lv_obj_set_size(g_root, kScreenW, kScreenH);
    lv_obj_set_pos(g_root, 0, 0);
    lv_obj_set_style_bg_color(g_root, Colors::kBg, 0);

    g_title = makeLabel(g_root, &spacegrotesk_16_maint, kTitleCy, 1);
    lv_label_set_text_static(g_title, "MAINTENANCE");
    lv_obj_set_style_text_opa(g_title, kTitleOpa, 0);

    // Right-aligned on the title row: how to leave, or that it must not be left.
    g_hint = makeLabel(g_root, &spacegrotesk_16_maint, kTitleCy, 1);
    lv_obj_set_style_text_align(g_hint, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_opa(g_hint, kTitleOpa, 0);
    place(g_hint, kScreenW / 2);

    g_big = makeLabel(g_root, &spacegrotesk_40_maint, kBigCy);
    g_pct = makeLabel(g_root, &spacegrotesk_40_maint, kBigCy);
    lv_obj_set_style_text_align(g_pct, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(g_pct, Colors::kAccentCyan, 0);
    place(g_pct, kScreenW / 2);

    g_line = makeLabel(g_root, &spacegrotesk_22_maint, kLineCy);
    g_lineValue = makeLabel(g_root, &spacegrotesk_22_maint, kLineCy, 2);
    g_lineExtra = makeLabel(g_root, &spacegrotesk_22_maint, kLineCy);
    lv_obj_set_style_text_opa(g_lineExtra, kTitleOpa, 0);

    g_noteDot = makeBox(g_root);
    lv_obj_set_size(g_noteDot, kDotSize, kDotSize);
    lv_obj_set_style_radius(g_noteDot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_pos(g_noteDot, kTextX, static_cast<lv_coord_t>(kNoteCy - kDotSize / 2));
    g_note = makeLabel(g_root, &spacegrotesk_16_maint, kNoteCy, 1);
    place(g_note, kTextX + kDotSize + 10);

    g_tile = makeBox(g_root);
    lv_obj_set_size(g_tile, kTileSize, kTileSize);
    lv_obj_set_pos(g_tile, kTileX, kTileY);
    lv_obj_set_style_radius(g_tile, 12, 0);
    lv_obj_set_style_bg_color(g_tile, lv_color_white(), 0);
    g_qr = lv_qrcode_create(g_tile, kQrSize, Colors::kBg, lv_color_white());
    lv_obj_center(g_qr);

    g_track = makeBox(g_root);
    lv_obj_set_size(g_track, kBarW, kBarH);
    lv_obj_set_pos(g_track, kMargin, kBarY);
    lv_obj_set_style_radius(g_track, kBarH / 2, 0);
    lv_obj_set_style_bg_color(g_track, Colors::kBarTrack, 0);
    lv_obj_set_style_clip_corner(g_track, true, 0);
    g_bar = makeBox(g_track);
    lv_obj_set_size(g_bar, 0, kBarH);
    lv_obj_set_style_radius(g_bar, kBarH / 2, 0);
    lv_obj_set_style_bg_color(g_bar, Colors::kAccentCyan, 0);

    lv_obj_add_flag(g_root, LV_OBJ_FLAG_HIDDEN);
}

void show() {
    g_valid = false;
    lv_obj_clear_flag(g_root, LV_OBJ_FLAG_HIDDEN);
}

void hide() {
    if (!g_root) return;
    setSweep(false);
    lv_obj_add_flag(g_root, LV_OBJ_FLAG_HIDDEN);
}

bool shown() { return g_root && !lv_obj_has_flag(g_root, LV_OBJ_FLAG_HIDDEN); }

void update(const Maintenance::Status &s) {
    if (g_valid && memcmp(&s, &g_shown, sizeof(s)) == 0) return;
    g_valid = true;
    g_shown = s;
    if (s.phase == Phase::Online || s.phase == Phase::Hotspot) {
        layoutReady(s);
    } else {
        layoutWorking(s);
    }
}

} // namespace MaintenanceUi

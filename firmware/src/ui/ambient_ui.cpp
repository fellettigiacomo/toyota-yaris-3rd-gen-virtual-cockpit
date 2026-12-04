#include "ambient_ui.h"
#include "colors.h"
#include "fonts/fonts.h"
#include "ambient_control.h"
#include "ambient_link.h"
#include "ambient_scenes.h"

#include <Arduino.h>
#include <initializer_list>

// Every position, size, colour and opacity below is from
// firmware/ambient/design/Spec.dc.html; the numbered comments are its rows.
namespace AmbientUi {

namespace {

constexpr int16_t kScreenW = 640;
constexpr int16_t kScreenH = 172;

constexpr uint32_t kCloseMs = 5000;
constexpr uint32_t kTimerStepMs = 50; // the bar moves at 20 Hz: smooth enough at 0.13 px/ms

// 1 -- background: each scene colour mixed with the cockpit background, so
// white text stays legible on the light ones (RIVIERA, WARM GLOW).
constexpr int kScenePct = 35;

// Vertical centres of the text lines; each label is placed by its font's
// line height, so the glyphs sit where the design's CSS line boxes put them.
constexpr lv_coord_t kStatusCy = 22;
constexpr lv_coord_t kPrevCy = 42;
constexpr lv_coord_t kNameCy = 86;
constexpr lv_coord_t kNextCy = 130;

constexpr lv_coord_t kMargin = 20;
constexpr lv_coord_t kNameX = 36; // 7 -- 568 px wide, clear of the position column
constexpr lv_coord_t kNameW = 568;

constexpr lv_opa_t kStatusOpa = 184; // 2, 4
constexpr lv_opa_t kMoonOpa = 204;   // 5
constexpr lv_opa_t kSideOpa = 191;   // 6, 8

// 3 -- link dot.
constexpr lv_coord_t kDotSize = 10;
constexpr lv_coord_t kDotX = kScreenW - kMargin - kDotSize; // 610
constexpr lv_coord_t kGap = 8;
constexpr lv_opa_t kDotBlinkOpa = 64;
constexpr uint32_t kBlinkHalfMs = 500;

constexpr lv_coord_t kMoonSize = 16;

// 9 -- position column.
constexpr lv_coord_t kPosX = 616;
constexpr lv_coord_t kPosW = 4;
constexpr lv_coord_t kPosDot = 4;
constexpr lv_coord_t kPosActive = 14;
constexpr lv_coord_t kPosGap = 6;
constexpr lv_opa_t kPosIdleOpa = 89;

// 10 -- close timer.
constexpr lv_coord_t kTimerY = 169;
constexpr lv_coord_t kTimerH = 3;
constexpr lv_opa_t kTimerTrackOpa = 31;
constexpr lv_opa_t kTimerOpa = 179;

// Scene change: the outgoing name leaves by kSlidePx and fades, the
// incoming one arrives from kSlidePx the other side, starting part-way.
constexpr lv_coord_t kSlidePx = 16;
constexpr uint32_t kOutMs = 120;
constexpr uint32_t kInDelayMs = 60;
constexpr uint32_t kInMs = 140;
constexpr uint32_t kSideMs = 120;

constexpr int kMaxScenes = 12; // gen_ambient.py refuses more
static_assert(AmbientScenes::kCount <= kMaxScenes, "the position column fits 12 scenes");

lv_obj_t *g_root = nullptr;
lv_obj_t *g_dot = nullptr;
lv_obj_t *g_linkLabel = nullptr;
lv_obj_t *g_moon = nullptr;
lv_obj_t *g_prev = nullptr;
lv_obj_t *g_next = nullptr;
lv_obj_t *g_name[2] = {};
int g_cur = 0; // which of g_name[] is the current scene's
lv_obj_t *g_pos[kMaxScenes] = {};
lv_obj_t *g_timer = nullptr;

uint32_t g_lastPressMs = 0;
lv_coord_t g_timerW = -1;
AmbientLink::Status g_shownStatus = AmbientLink::Status::Ok;
bool g_shownNight = false;
bool g_statusValid = false;
lv_opa_t g_dotOpa = LV_OPA_COVER;
int g_dir = 1; // +1: to the next scene (names move up), -1: to the previous

// --- moon ------------------------------------------------------------------
// A crescent, rendered once into an 8-bit alpha image and tinted by the
// image's recolour: a 16 px icon, not worth a glyph font of its own.
uint8_t g_moonAlpha[kMoonSize * kMoonSize];
lv_img_dsc_t g_moonImg = {};

void buildMoon() {
    constexpr int kSub = 4; // 4x4 supersampling for the edges
    const float r1 = 6.5f, c1x = 8.0f, c1y = 8.0f;    // the moon
    const float r2 = 5.6f, c2x = 11.2f, c2y = 5.2f;   // the bite out of it
    for (int y = 0; y < kMoonSize; y++) {
        for (int x = 0; x < kMoonSize; x++) {
            int hits = 0;
            for (int sy = 0; sy < kSub; sy++) {
                for (int sx = 0; sx < kSub; sx++) {
                    float px = x + (sx + 0.5f) / kSub, py = y + (sy + 0.5f) / kSub;
                    bool inMoon = (px - c1x) * (px - c1x) + (py - c1y) * (py - c1y) <= r1 * r1;
                    bool inBite = (px - c2x) * (px - c2x) + (py - c2y) * (py - c2y) <= r2 * r2;
                    if (inMoon && !inBite) hits++;
                }
            }
            g_moonAlpha[y * kMoonSize + x] = static_cast<uint8_t>(hits * 255 / (kSub * kSub));
        }
    }
    g_moonImg.header.cf = LV_IMG_CF_ALPHA_8BIT;
    g_moonImg.header.always_zero = 0;
    g_moonImg.header.w = kMoonSize;
    g_moonImg.header.h = kMoonSize;
    g_moonImg.data_size = sizeof(g_moonAlpha);
    g_moonImg.data = g_moonAlpha;
}

// --- helpers ---------------------------------------------------------------

lv_color_t sceneColor(uint32_t rgb) {
    auto mix = [](uint32_t c, uint32_t bg) {
        return static_cast<uint8_t>((c * kScenePct + bg * (100 - kScenePct) + 50) / 100);
    };
    return lv_color_make(mix((rgb >> 16) & 0xFF, 0x0A), mix((rgb >> 8) & 0xFF, 0x0B), mix(rgb & 0xFF, 0x0D));
}

lv_obj_t *makeBox(lv_obj_t *parent) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, lv_coord_t letterSpace) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, Colors::kText, 0);
    lv_obj_set_style_text_letter_space(l, letterSpace, 0);
    return l;
}

// A full-width centred line, its box centred on cy.
lv_obj_t *makeLine(lv_obj_t *parent, const lv_font_t *font, lv_coord_t letterSpace, lv_coord_t x,
                   lv_coord_t w, lv_coord_t cy) {
    lv_obj_t *l = makeLabel(parent, font, letterSpace);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(l, x, static_cast<lv_coord_t>(cy - font->line_height / 2));
    return l;
}

lv_coord_t textWidth(const char *txt, const lv_font_t *font, lv_coord_t letterSpace) {
    lv_point_t size;
    lv_txt_get_size(&size, txt, font, letterSpace, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

bool nearBlack(uint32_t rgb) {
    return ((rgb >> 16) & 0xFF) < 0x40 && ((rgb >> 8) & 0xFF) < 0x40 && (rgb & 0xFF) < 0x40;
}

int wrap(int i) { return (i % AmbientScenes::kCount + AmbientScenes::kCount) % AmbientScenes::kCount; }

// --- scene content ---------------------------------------------------------

void applyBackground(int scene) {
    const AmbientScenes::Scene &s = AmbientScenes::kScenes[scene];
    lv_obj_set_style_bg_color(g_root, sceneColor(s.color1), 0);
    lv_obj_set_style_bg_grad_color(g_root, sceneColor(s.color2), 0);
}

void applyPosition(int scene) {
    const int n = AmbientScenes::kCount;
    const lv_coord_t total = static_cast<lv_coord_t>((n - 1) * (kPosDot + kPosGap) + kPosActive);
    lv_coord_t y = static_cast<lv_coord_t>(kNameCy - total / 2);
    for (int i = 0; i < n; i++) {
        bool active = i == scene;
        lv_coord_t h = active ? kPosActive : kPosDot;
        lv_obj_set_pos(g_pos[i], kPosX, y);
        lv_obj_set_height(g_pos[i], h);
        lv_obj_set_style_bg_opa(g_pos[i], active ? LV_OPA_COVER : kPosIdleOpa, 0);
        y = static_cast<lv_coord_t>(y + h + kPosGap);
    }
}

void setName(lv_obj_t *label, int scene) {
    const AmbientScenes::Scene &s = AmbientScenes::kScenes[scene];
    lv_label_set_text_static(label, s.name);
    // 7 -- a scene with no colour to show (OFF) looks switched off too.
    lv_obj_set_style_text_color(label, nearBlack(s.color1) && nearBlack(s.color2) ? Colors::kMutedText : Colors::kText, 0);
}

void setSides(int scene) {
    lv_label_set_text_static(g_prev, AmbientScenes::kScenes[wrap(scene - 1)].name);
    lv_label_set_text_static(g_next, AmbientScenes::kScenes[wrap(scene + 1)].name);
}

// --- animations ------------------------------------------------------------
// Each runs 0..256 through one exec callback that sets both the slide and the
// fade, so the two can never drift apart.

void outExec(void *obj, int32_t v) {
    lv_obj_t *l = static_cast<lv_obj_t *>(obj);
    lv_obj_set_style_translate_y(l, static_cast<lv_coord_t>(-kSlidePx * g_dir * v / 256), 0);
    lv_obj_set_style_text_opa(l, static_cast<lv_opa_t>(255 - v * 255 / 256), 0);
}

void inExec(void *obj, int32_t v) {
    lv_obj_t *l = static_cast<lv_obj_t *>(obj);
    lv_obj_set_style_translate_y(l, static_cast<lv_coord_t>(kSlidePx * g_dir * (256 - v) / 256), 0);
    lv_obj_set_style_text_opa(l, static_cast<lv_opa_t>(v * 255 / 256), 0);
}

void sideExec(void *obj, int32_t v) {
    lv_obj_set_style_text_opa(static_cast<lv_obj_t *>(obj), static_cast<lv_opa_t>(v * kSideOpa / 256), 0);
}

void animate(lv_obj_t *obj, lv_anim_exec_xcb_t exec, uint32_t ms, uint32_t delayMs, lv_anim_path_cb_t path) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, exec);
    lv_anim_set_values(&a, 0, 256);
    lv_anim_set_time(&a, ms);
    lv_anim_set_delay(&a, delayMs);
    lv_anim_set_path_cb(&a, path);
    exec(obj, 0); // the first frame, now, not after the delay
    lv_anim_start(&a);
}

// A press during a transition lands it at once, then starts the next one.
void finishAnims() {
    for (lv_obj_t *o : {g_name[0], g_name[1], g_prev, g_next}) lv_anim_del(o, nullptr);
    lv_obj_set_style_translate_y(g_name[g_cur], 0, 0);
    lv_obj_set_style_text_opa(g_name[g_cur], LV_OPA_COVER, 0);
    lv_obj_set_style_text_opa(g_name[1 - g_cur], LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_opa(g_prev, kSideOpa, 0);
    lv_obj_set_style_text_opa(g_next, kSideOpa, 0);
}

// --- status row ------------------------------------------------------------
// Right-aligned from the dot: [moon] [label] (dot). The label only when the
// link is not fine, the moon only at night.
void layoutStatus(AmbientLink::Status status, bool night) {
    lv_color_t dotColor = Colors::kChgGreen;
    const char *label = nullptr;
    if (status == AmbientLink::Status::Searching) {
        dotColor = Colors::kAccentCyan;
        label = "SEARCHING";
    } else if (status == AmbientLink::Status::NoAck) {
        dotColor = Colors::kPwrRed;
        label = "NO RESPONSE";
    }
    lv_obj_set_style_bg_color(g_dot, dotColor, 0);

    lv_coord_t right = kDotX - kGap; // the next item's right edge
    if (label) {
        lv_label_set_text_static(g_linkLabel, label);
        lv_coord_t w = textWidth(label, &spacegrotesk_16_status, 1);
        lv_obj_set_x(g_linkLabel, static_cast<lv_coord_t>(right - w));
        lv_obj_clear_flag(g_linkLabel, LV_OBJ_FLAG_HIDDEN);
        right = static_cast<lv_coord_t>(right - w - kGap);
    } else {
        lv_obj_add_flag(g_linkLabel, LV_OBJ_FLAG_HIDDEN);
    }
    if (night) {
        lv_obj_set_x(g_moon, static_cast<lv_coord_t>(right - kMoonSize));
        lv_obj_clear_flag(g_moon, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_moon, LV_OBJ_FLAG_HIDDEN);
    }
}

void restartTimer() {
    g_lastPressMs = millis();
    g_timerW = -1; // redraw the full bar at the next update()
}

} // namespace

void build(lv_obj_t *parent) {
    buildMoon();

    // 1 -- the root is the background: a horizontal 2-stop gradient, ordered
    // dithering against RGB565 banding over 640 px (LV_DITHER_GRADIENT).
    g_root = makeBox(parent);
    lv_obj_set_size(g_root, kScreenW, kScreenH);
    lv_obj_set_pos(g_root, 0, 0);
    lv_obj_set_style_bg_grad_dir(g_root, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_dither_mode(g_root, LV_DITHER_ORDERED, 0);

    // 2 -- AMBIENT.
    lv_obj_t *title = makeLabel(g_root, &spacegrotesk_16_status, 1);
    lv_label_set_text_static(title, "AMBIENT");
    lv_obj_set_style_text_opa(title, kStatusOpa, 0);
    lv_obj_set_pos(title, kMargin, static_cast<lv_coord_t>(kStatusCy - spacegrotesk_16_status.line_height / 2));

    // 3, 4, 5 -- link dot, link label, moon.
    g_dot = makeBox(g_root);
    lv_obj_set_size(g_dot, kDotSize, kDotSize);
    lv_obj_set_style_radius(g_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_pos(g_dot, kDotX, static_cast<lv_coord_t>(kStatusCy - kDotSize / 2));

    g_linkLabel = makeLabel(g_root, &spacegrotesk_16_status, 1);
    lv_obj_set_style_text_opa(g_linkLabel, kStatusOpa, 0);
    lv_obj_set_y(g_linkLabel, static_cast<lv_coord_t>(kStatusCy - spacegrotesk_16_status.line_height / 2));

    g_moon = lv_img_create(g_root);
    lv_img_set_src(g_moon, &g_moonImg);
    lv_obj_set_style_img_recolor(g_moon, Colors::kText, 0);
    lv_obj_set_style_img_recolor_opa(g_moon, LV_OPA_COVER, 0);
    lv_obj_set_style_img_opa(g_moon, kMoonOpa, 0);
    lv_obj_set_y(g_moon, static_cast<lv_coord_t>(kStatusCy - kMoonSize / 2));
    lv_obj_clear_flag(g_moon, LV_OBJ_FLAG_CLICKABLE);

    // 6, 7, 8 -- previous, current (two labels, for the cross-over), next.
    g_prev = makeLine(g_root, &spacegrotesk_20_scene, 1, 0, kScreenW, kPrevCy);
    g_next = makeLine(g_root, &spacegrotesk_20_scene, 1, 0, kScreenW, kNextCy);
    lv_obj_set_style_text_opa(g_prev, kSideOpa, 0);
    lv_obj_set_style_text_opa(g_next, kSideOpa, 0);
    for (lv_obj_t *&l : g_name) {
        l = makeLine(g_root, &spacegrotesk_52_scene, 0, kNameX, kNameW, kNameCy);
        lv_obj_set_style_text_opa(l, LV_OPA_TRANSP, 0);
    }

    // 9 -- position column.
    for (int i = 0; i < AmbientScenes::kCount; i++) {
        g_pos[i] = makeBox(g_root);
        lv_obj_set_width(g_pos[i], kPosW);
        lv_obj_set_style_radius(g_pos[i], kPosW / 2, 0);
        lv_obj_set_style_bg_color(g_pos[i], Colors::kText, 0);
    }

    // 10 -- close timer: the track, and the bar shrinking towards the centre.
    lv_obj_t *track = makeBox(g_root);
    lv_obj_set_size(track, kScreenW, kTimerH);
    lv_obj_set_pos(track, 0, kTimerY);
    lv_obj_set_style_bg_color(track, Colors::kText, 0);
    lv_obj_set_style_bg_opa(track, kTimerTrackOpa, 0);
    g_timer = makeBox(g_root);
    lv_obj_set_height(g_timer, kTimerH);
    lv_obj_set_y(g_timer, kTimerY);
    lv_obj_set_style_bg_color(g_timer, Colors::kText, 0);
    lv_obj_set_style_bg_opa(g_timer, kTimerOpa, 0);

    lv_obj_add_flag(g_root, LV_OBJ_FLAG_HIDDEN);
}

void show() {
    int scene = AmbientControl::scene();
    applyBackground(scene);
    applyPosition(scene);
    setSides(scene);
    finishAnims();
    setName(g_name[g_cur], scene);
    g_statusValid = false;
    restartTimer();
    update();

    // Opens at once; only the name moves, coming up into place.
    g_dir = 1;
    animate(g_name[g_cur], inExec, kInMs, 0, lv_anim_path_ease_out);
    lv_obj_clear_flag(g_root, LV_OBJ_FLAG_HIDDEN);
}

void hide() {
    if (!g_root) return;
    finishAnims();
    lv_obj_add_flag(g_root, LV_OBJ_FLAG_HIDDEN);
}

bool shown() { return g_root && !lv_obj_has_flag(g_root, LV_OBJ_FLAG_HIDDEN); }

void step(int direction) {
    int scene = AmbientControl::scene();
    finishAnims();
    g_dir = direction >= 0 ? 1 : -1;

    // Background, position and timer change at once (a fading background
    // would need two full-screen layers); only the text moves.
    applyBackground(scene);
    applyPosition(scene);
    restartTimer();

    lv_obj_t *out = g_name[g_cur];
    g_cur = 1 - g_cur;
    lv_obj_t *in = g_name[g_cur];
    setName(in, scene);
    animate(out, outExec, kOutMs, 0, lv_anim_path_ease_in);
    animate(in, inExec, kInMs, kInDelayMs, lv_anim_path_ease_out);

    setSides(scene);
    animate(g_prev, sideExec, kSideMs, 0, lv_anim_path_ease_out);
    animate(g_next, sideExec, kSideMs, 0, lv_anim_path_ease_out);
}

void update() {
    uint32_t now = millis();

    uint32_t elapsed = now - g_lastPressMs;
    if (elapsed > kCloseMs) elapsed = kCloseMs;
    elapsed -= elapsed % kTimerStepMs;
    lv_coord_t w = static_cast<lv_coord_t>(kScreenW * (kCloseMs - elapsed) / kCloseMs);
    if (w != g_timerW) {
        g_timerW = w;
        lv_obj_set_width(g_timer, w);
        lv_obj_set_x(g_timer, static_cast<lv_coord_t>((kScreenW - w) / 2));
    }

    AmbientLink::Status status = AmbientLink::status();
    bool night = AmbientControl::night();
    if (!g_statusValid || status != g_shownStatus || night != g_shownNight) {
        g_statusValid = true;
        g_shownStatus = status;
        g_shownNight = night;
        layoutStatus(status, night);
    }

    // Searching: the dot blinks, 500 ms on, 500 ms dim.
    lv_opa_t dotOpa = (status == AmbientLink::Status::Searching && (now / kBlinkHalfMs) % 2) ? kDotBlinkOpa
                                                                                            : LV_OPA_COVER;
    if (dotOpa != g_dotOpa) {
        g_dotOpa = dotOpa;
        lv_obj_set_style_bg_opa(g_dot, dotOpa, 0);
    }
}

bool expired() { return millis() - g_lastPressMs >= kCloseMs; }

} // namespace AmbientUi

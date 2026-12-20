#include "welcome_ui.h"
#include "colors.h"
#include "fonts/fonts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

// The background is made once per show, on the LVGL task: a snapshot of the
// screen (~one frame's rendering), shrunk 4x, box-blurred three times (close
// to a gaussian), scaled back up, darkened, with the halo blended in and
// dithered to RGB565 like the cockpit's glow (glow.cpp). It is one opaque
// image, so the fades below cost one blend per pixel, as the boot splash's do;
// they go through img_opa / text_opa / bg_opa on each element, never opa on
// the overlay, which would render the whole subtree into a layer first.
namespace WelcomeUi {

namespace {

constexpr int kW = 640;
constexpr int kH = 172;
constexpr int kDown = 4;
constexpr int kSW = kW / kDown; // 160
constexpr int kSH = kH / kDown; // 43
constexpr int kBlurRadius = 5;  // in shrunk pixels: 20 on screen, three passes (sigma ~22 px)
constexpr int kBlurPasses = 3;
constexpr int kDim = 112;       // /256: what is left of the screen's brightness

// The halo: the glow's blue, an ellipse around the words.
const float kHalo[3] = {0x1f, 0xb0, 0xff};
constexpr float kHaloStrength = 0.50f;
constexpr float kHaloFalloff = 2.4f; // exp(-k r^2): about 9% of it at the ellipse's edge
constexpr float kHaloRy = 64.0f;
constexpr float kHaloRxMin = 230.0f;
constexpr float kHaloRxMax = 360.0f;
constexpr float kHaloRxPad = 110.0f;

// Timeline, ms from play().
constexpr uint32_t kImgInMs = 420;
constexpr uint32_t kHeadA = 140, kHeadB = 560;
constexpr uint32_t kCapA = 300, kCapB = 720;
constexpr uint32_t kDotsA = 380, kDotsB = 800;
constexpr uint32_t kOutA = 2700, kOutB = 3300; // the words go in the first half of it
constexpr uint32_t kSkipMs = 220;
constexpr lv_coord_t kRisePx = 6;

constexpr lv_coord_t kMargin = 20;
constexpr lv_coord_t kMaxLineW = kW - 2 * kMargin;
constexpr lv_coord_t kHelloGap = 14;
constexpr lv_opa_t kHelloOpa = 205;

// Vertical centres: the headline (caps), the caption, the profile dots.
// One line when "Welcome, <name>" fits, else "Welcome," above the name.
constexpr lv_coord_t kHeadCy = 64, kCapCy = 110, kDotsCy = 142;         // with the dots
constexpr lv_coord_t kHeadCyAlone = 72, kCapCyAlone = 118;              // one profile
constexpr lv_coord_t kSplitHelloCy = 38, kSplitHeadCy = 80, kSplitCapCy = 122, kSplitDotsCy = 150;
// Space Grotesk's capitals stand about 0.34 em above the centre of their
// line's baseline-to-cap-top span: the headline is placed by its baseline.
constexpr lv_coord_t kCapHalf = 15;

constexpr lv_coord_t kCapLetterSpace = 2;
constexpr lv_coord_t kSceneDot = 8;
constexpr lv_coord_t kSceneDotGap = 8;
constexpr lv_coord_t kCaptionGap = 22; // between the screen and the scene's dot

// Profile position: the LED screen's position column, lying down.
constexpr lv_coord_t kPosDot = 4;
constexpr lv_coord_t kPosActive = 14;
constexpr lv_coord_t kPosGap = 6;
constexpr lv_opa_t kPosIdleOpa = 89;
constexpr int kMaxDots = 3;

enum class State : uint8_t { Hidden, Waiting, Playing };

lv_obj_t *g_root = nullptr;
lv_obj_t *g_img = nullptr;
lv_obj_t *g_hello = nullptr;
lv_obj_t *g_name = nullptr;
lv_obj_t *g_capScreen = nullptr;
lv_obj_t *g_capDot = nullptr;
lv_obj_t *g_capScene = nullptr;
lv_obj_t *g_pos[kMaxDots] = {};
lv_timer_t *g_timer = nullptr;

State g_state = State::Hidden;
uint32_t g_startMs = 0;
uint32_t g_outA = kOutA, g_outB = kOutB;
bool g_fromSplash = false; // the splash's plain background under the picture until it is in
bool g_hasImage = false;
int g_dots = 0;

// Working memory, in PSRAM with the picture: none of it is wanted in
// internal RAM, which WiFi and TLS need.
struct Work {
    uint8_t small[kSW * kSH * 3]; // shrunk, RGB
    uint8_t tmp[kSW * kSH * 3];   // blur scratch
    float gx[kW], gy[kH];         // the halo, separable
    uint8_t x0[kW], wx[kW];       // bilinear: left source column and its weight, per screen column
};
lv_color_t *g_frame = nullptr; // the snapshot, then the finished background
Work *g_work = nullptr;
lv_img_dsc_t g_dsc = {};

// --- background ----------------------------------------------------------------

bool allocate() {
    if (g_frame) return true;
    size_t frameBytes = static_cast<size_t>(kW) * kH * sizeof(lv_color_t);
#ifdef ESP_PLATFORM
    g_frame = static_cast<lv_color_t *>(heap_caps_malloc(frameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    g_work = static_cast<Work *>(heap_caps_malloc(sizeof(Work), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#else
    g_frame = static_cast<lv_color_t *>(malloc(frameBytes));
    g_work = static_cast<Work *>(malloc(sizeof(Work)));
#endif
    if (!g_frame || !g_work) {
        free(g_frame);
        free(g_work);
        g_frame = nullptr;
        g_work = nullptr;
        return false;
    }
    g_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    g_dsc.header.always_zero = 0;
    g_dsc.header.w = kW;
    g_dsc.header.h = kH;
    g_dsc.data_size = static_cast<uint32_t>(frameBytes);
    g_dsc.data = reinterpret_cast<const uint8_t *>(g_frame);
    return true;
}

// The screen as it is, without this overlay and what is drawn above it.
bool snapshot() {
    lv_obj_t *scr = lv_obj_get_parent(g_root);
    uint32_t count = lv_obj_get_child_cnt(scr);
    uint32_t own = static_cast<uint32_t>(lv_obj_get_index(g_root));
    constexpr uint32_t kMaxAbove = 8;
    bool wasHidden[kMaxAbove] = {};
    for (uint32_t i = own; i < count && i - own < kMaxAbove; i++) {
        lv_obj_t *o = lv_obj_get_child(scr, static_cast<int32_t>(i));
        wasHidden[i - own] = lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    lv_img_dsc_t shot;
    size_t bytes = static_cast<size_t>(kW) * kH * sizeof(lv_color_t);
    lv_res_t res = lv_snapshot_take_to_buf(scr, LV_IMG_CF_TRUE_COLOR, &shot, g_frame, static_cast<uint32_t>(bytes));
    for (uint32_t i = own; i < count && i - own < kMaxAbove; i++) {
        if (!wasHidden[i - own]) lv_obj_clear_flag(lv_obj_get_child(scr, static_cast<int32_t>(i)), LV_OBJ_FLAG_HIDDEN);
    }
    return res == LV_RES_OK && shot.header.w == kW && shot.header.h == kH;
}

void shrink(uint8_t *dst) {
    for (int sy = 0; sy < kSH; sy++) {
        for (int sx = 0; sx < kSW; sx++) {
            uint32_t sum[3] = {};
            for (int y = sy * kDown; y < sy * kDown + kDown; y++) {
                const lv_color_t *row = g_frame + y * kW + sx * kDown;
                for (int x = 0; x < kDown; x++) {
                    uint32_t c = lv_color_to32(row[x]);
                    sum[0] += (c >> 16) & 0xff;
                    sum[1] += (c >> 8) & 0xff;
                    sum[2] += c & 0xff;
                }
            }
            uint8_t *d = dst + (sy * kSW + sx) * 3;
            for (int i = 0; i < 3; i++) d[i] = static_cast<uint8_t>(sum[i] / (kDown * kDown));
        }
    }
}

// One box-blur pass along a line of `n` pixels `stride` apart, edges held.
void blurLine(const uint8_t *src, uint8_t *dst, int n, int stride) {
    constexpr int kSpan = 2 * kBlurRadius + 1;
    for (int c = 0; c < 3; c++) {
        auto at = [&](int i) { return src[std::min(std::max(i, 0), n - 1) * stride + c]; };
        int sum = 0;
        for (int i = -kBlurRadius; i <= kBlurRadius; i++) sum += at(i);
        for (int i = 0; i < n; i++) {
            dst[i * stride + c] = static_cast<uint8_t>((sum + kSpan / 2) / kSpan);
            sum += at(i + kBlurRadius + 1) - at(i - kBlurRadius);
        }
    }
}

void blur(uint8_t *a, uint8_t *tmp) {
    for (int pass = 0; pass < kBlurPasses; pass++) {
        for (int y = 0; y < kSH; y++) blurLine(a + y * kSW * 3, tmp + y * kSW * 3, kSW, 3);
        for (int x = 0; x < kSW; x++) blurLine(tmp + x * 3, a + x * 3, kSH, kSW * 3);
    }
}

// Back to full size (bilinear), darkened, the halo around (cx, cy), dithered.
void compose(const uint8_t *small, float cx, float cy, float rx) {
    static const uint8_t kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const float step[3] = {8, 4, 8}; // RGB565 quantisation step per channel
    // Separable: exp(-k(dx^2 + dy^2)) = exp(-k dx^2) * exp(-k dy^2).
    float *gx = g_work->gx;
    float *gy = g_work->gy;
    uint8_t *x0s = g_work->x0;
    uint8_t *wxs = g_work->wx;
    for (int x = 0; x < kW; x++) {
        float dx = (x + 0.5f - cx) / rx;
        gx[x] = std::exp(-kHaloFalloff * dx * dx);
        float fx = std::min(std::max((x + 0.5f) / kDown - 0.5f, 0.0f), static_cast<float>(kSW - 1));
        x0s[x] = static_cast<uint8_t>(fx);
        wxs[x] = static_cast<uint8_t>((fx - x0s[x]) * 255.0f);
    }
    for (int y = 0; y < kH; y++) {
        float dy = (y + 0.5f - cy) / kHaloRy;
        gy[y] = std::exp(-kHaloFalloff * dy * dy);
    }
    for (int y = 0; y < kH; y++) {
        float fy = std::min(std::max((y + 0.5f) / kDown - 0.5f, 0.0f), static_cast<float>(kSH - 1));
        int y0 = static_cast<int>(fy);
        int y1 = std::min(y0 + 1, kSH - 1);
        int wy = static_cast<int>((fy - y0) * 255.0f);
        const uint8_t *r0 = small + y0 * kSW * 3;
        const uint8_t *r1 = small + y1 * kSW * 3;
        lv_color_t *out = g_frame + y * kW;
        for (int x = 0; x < kW; x++) {
            int xa = x0s[x];
            int xb = std::min(xa + 1, kSW - 1);
            int wx = wxs[x];
            float a = kHaloStrength * gx[x] * gy[y];
            float threshold = kBayer[(y & 3) * 4 + (x & 3)] / 16.0f;
            uint8_t ch[3];
            for (int i = 0; i < 3; i++) {
                int top = r0[xa * 3 + i] * (255 - wx) + r0[xb * 3 + i] * wx;
                int bot = r1[xa * 3 + i] * (255 - wx) + r1[xb * 3 + i] * wx;
                int v = (top * (255 - wy) + bot * wy) / (255 * 255);
                float f = v * kDim / 256.0f;
                f += (kHalo[i] - f) * a + threshold * step[i];
                ch[i] = static_cast<uint8_t>(std::min(std::max(static_cast<int>(f), 0), 255));
            }
            out[x] = lv_color_make(ch[0], ch[1], ch[2]);
        }
    }
}

bool makeBackground(float cx, float cy, float rx) {
    if (!allocate() || !snapshot()) return false;
    shrink(g_work->small);
    blur(g_work->small, g_work->tmp);
    compose(g_work->small, cx, cy, rx);
    lv_img_cache_invalidate_src(&g_dsc);
    lv_obj_invalidate(g_img);
    return true;
}

// --- layout ----------------------------------------------------------------------

lv_coord_t textWidth(const char *txt, const lv_font_t *font, lv_coord_t letterSpace = 0) {
    lv_point_t size;
    lv_txt_get_size(&size, txt, font, letterSpace, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

lv_obj_t *makeLabel(const lv_font_t *font, lv_color_t color, lv_coord_t letterSpace = 0) {
    lv_obj_t *l = lv_label_create(g_root);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_letter_space(l, letterSpace, 0);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    return l;
}

lv_obj_t *makeBox() {
    lv_obj_t *o = lv_obj_create(g_root);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

// Puts a headline label's baseline where capitals centred on cy want it.
void placeHeadline(lv_obj_t *l, lv_coord_t x, lv_coord_t cy) {
    const lv_font_t *font = lv_obj_get_style_text_font(l, 0);
    lv_coord_t baseline = static_cast<lv_coord_t>(cy + kCapHalf);
    lv_obj_set_pos(l, x, static_cast<lv_coord_t>(baseline - (font->line_height - font->base_line)));
}

void placeCentred(lv_obj_t *l, lv_coord_t x, lv_coord_t cy) {
    const lv_font_t *font = lv_obj_get_style_text_font(l, 0);
    lv_obj_set_pos(l, x, static_cast<lv_coord_t>(cy - font->line_height / 2));
}

void upper(char *dst, size_t n, const char *src) {
    size_t i = 0;
    for (; src[i] && i + 1 < n; i++) dst[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(src[i])));
    dst[i] = '\0';
}

lv_color_t rgb(uint32_t c) { return lv_color_make((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff); }

// Lays the caption out centred on cy: "<screen>   (dot) <scene>", the dot
// in the scene's colour; or the screen label alone when scene is null.
void layoutCaption(const char *screen, const char *scene, uint32_t sceneColor, lv_coord_t cy) {
    lv_label_set_text(g_capScreen, screen);
    lv_coord_t w1 = textWidth(screen, &spacegrotesk_16_maint, kCapLetterSpace);
    if (!scene) {
        lv_obj_add_flag(g_capDot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_capScene, LV_OBJ_FLAG_HIDDEN);
        placeCentred(g_capScreen, static_cast<lv_coord_t>((kW - w1) / 2), cy);
        return;
    }
    lv_label_set_text(g_capScene, scene);
    lv_coord_t w2 = textWidth(scene, &spacegrotesk_16_maint, kCapLetterSpace);
    lv_coord_t total = static_cast<lv_coord_t>(w1 + kCaptionGap + kSceneDot + kSceneDotGap + w2);
    lv_coord_t x = static_cast<lv_coord_t>((kW - total) / 2);
    placeCentred(g_capScreen, x, cy);
    x = static_cast<lv_coord_t>(x + w1 + kCaptionGap);
    lv_obj_set_pos(g_capDot, x, static_cast<lv_coord_t>(cy - kSceneDot / 2));
    lv_obj_set_style_bg_color(g_capDot, rgb(sceneColor), 0);
    lv_obj_clear_flag(g_capDot, LV_OBJ_FLAG_HIDDEN);
    placeCentred(g_capScene, static_cast<lv_coord_t>(x + kSceneDot + kSceneDotGap), cy);
    lv_obj_clear_flag(g_capScene, LV_OBJ_FLAG_HIDDEN);
}

void layoutDots(int index, int count, lv_coord_t cy) {
    g_dots = count > 1 ? std::min(count, kMaxDots) : 0;
    lv_coord_t total = 0;
    for (int i = 0; i < g_dots; i++) total = static_cast<lv_coord_t>(total + (i == index ? kPosActive : kPosDot) + (i ? kPosGap : 0));
    lv_coord_t x = static_cast<lv_coord_t>((kW - total) / 2);
    for (int i = 0; i < kMaxDots; i++) {
        if (i >= g_dots) {
            lv_obj_add_flag(g_pos[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_coord_t w = i == index ? kPosActive : kPosDot;
        lv_obj_set_size(g_pos[i], w, kPosDot);
        lv_obj_set_pos(g_pos[i], x, static_cast<lv_coord_t>(cy - kPosDot / 2));
        lv_obj_set_style_bg_color(g_pos[i], i == index ? Colors::kAccentCyan : Colors::kText, 0);
        x = static_cast<lv_coord_t>(x + w + kPosGap);
    }
}

// --- timeline --------------------------------------------------------------------

float ease(uint32_t t, uint32_t a, uint32_t b) {
    if (t <= a) return 0.0f;
    if (t >= b) return 1.0f;
    float p = static_cast<float>(t - a) / static_cast<float>(b - a);
    float q = 1.0f - p;
    return 1.0f - q * q * q;
}

lv_opa_t opa(float v, lv_opa_t max = LV_OPA_COVER) { return static_cast<lv_opa_t>(v * max + 0.5f); }

// Hidden outright when transparent: nothing drawn at zero.
void setVisible(lv_obj_t *o, bool visible) {
    if (visible) {
        lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

void setTextOpa(lv_obj_t *l, float v, lv_opa_t max, bool rise) {
    lv_obj_set_style_text_opa(l, opa(v, max), 0);
    if (rise) lv_obj_set_style_translate_y(l, static_cast<lv_coord_t>(kRisePx * (1.0f - v)), 0);
}

void finish() {
    if (g_timer) {
        lv_timer_del(g_timer);
        g_timer = nullptr;
    }
    lv_obj_add_flag(g_root, LV_OBJ_FLAG_HIDDEN);
    g_state = State::Hidden;
}

void apply(uint32_t t) {
    // The words leave first, then the picture fades onto the live screen:
    // the blur seems to clear rather than two screens to cross.
    float out = 1.0f - ease(t, g_outA, g_outB);
    float wordsOut = 1.0f - ease(t, g_outA, g_outA + (g_outB - g_outA) / 2);
    float img = ease(t, 0, kImgInMs) * out;
    float head = ease(t, kHeadA, kHeadB) * wordsOut;
    float cap = ease(t, kCapA, kCapB) * wordsOut;
    float dots = ease(t, kDotsA, kDotsB) * wordsOut;
    bool fadingOut = t >= g_outA;

    if (g_hasImage) {
        // The plain background stands in for the splash's until the
        // picture has covered it.
        lv_obj_set_style_bg_opa(g_root, g_fromSplash && img < 1.0f && !fadingOut ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        setVisible(g_img, img > 0.0f);
        lv_obj_set_style_img_opa(g_img, opa(img), 0);
    } else {
        // No memory for the picture: the plain background alone.
        lv_obj_set_style_bg_opa(g_root, opa((g_fromSplash ? 1.0f : ease(t, 0, kImgInMs)) * out), 0);
    }
    setTextOpa(g_hello, head, kHelloOpa, !fadingOut);
    setTextOpa(g_name, head, LV_OPA_COVER, !fadingOut);
    setTextOpa(g_capScreen, cap, LV_OPA_COVER, false);
    setTextOpa(g_capScene, cap, LV_OPA_COVER, false);
    lv_obj_set_style_bg_opa(g_capDot, opa(cap), 0);
    for (int i = 0; i < g_dots; i++) {
        bool active = lv_obj_get_width(g_pos[i]) == kPosActive;
        lv_obj_set_style_bg_opa(g_pos[i], opa(dots, active ? LV_OPA_COVER : kPosIdleOpa), 0);
    }
}

void tick(lv_timer_t *) {
    if (g_state != State::Playing) return;
    uint32_t t = lv_tick_elaps(g_startMs);
    if (t >= g_outB) {
        finish();
        return;
    }
    apply(t);
}

// Everything laid out and transparent; the background made.
void prepare(lv_coord_t haloCy, lv_coord_t lineW, bool waitForPlay) {
    if (g_timer) {
        lv_timer_del(g_timer);
        g_timer = nullptr;
    }
    float rx = std::min(std::max(lineW / 2.0f + kHaloRxPad, kHaloRxMin), kHaloRxMax);
    g_hasImage = makeBackground(kW / 2.0f, static_cast<float>(haloCy), rx);
    if (g_hasImage) {
        lv_img_set_src(g_img, &g_dsc);
    } else {
        lv_obj_add_flag(g_img, LV_OBJ_FLAG_HIDDEN);
    }
    g_fromSplash = waitForPlay;
    g_outA = kOutA;
    g_outB = kOutB;
    apply(0);
    lv_obj_clear_flag(g_root, LV_OBJ_FLAG_HIDDEN);
    g_state = State::Waiting;
    if (!waitForPlay) play();
}

} // namespace

void build(lv_obj_t *parent) {
    g_root = lv_obj_create(parent);
    lv_obj_remove_style_all(g_root);
    lv_obj_set_size(g_root, kW, kH);
    lv_obj_set_pos(g_root, 0, 0);
    lv_obj_set_style_bg_color(g_root, Colors::kBg, 0);
    lv_obj_clear_flag(g_root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_root, LV_OBJ_FLAG_HIDDEN);

    g_img = lv_img_create(g_root);
    lv_obj_set_pos(g_img, 0, 0);
    lv_obj_add_flag(g_img, LV_OBJ_FLAG_HIDDEN);

    g_hello = makeLabel(&spacegrotesk_44_welcome, Colors::kText);
    g_name = makeLabel(&spacegrotesk_44_name, Colors::kText);
    g_capScreen = makeLabel(&spacegrotesk_16_maint, Colors::kMutedText, kCapLetterSpace);
    g_capScene = makeLabel(&spacegrotesk_16_maint, Colors::kText, kCapLetterSpace);

    g_capDot = makeBox();
    lv_obj_set_size(g_capDot, kSceneDot, kSceneDot);
    lv_obj_set_style_radius(g_capDot, LV_RADIUS_CIRCLE, 0);

    for (lv_obj_t *&dot : g_pos) {
        dot = makeBox();
        lv_obj_set_style_radius(dot, kPosDot / 2, 0);
    }
}

void showWelcome(const Content &c, bool waitForPlay) {
    char screen[32], caption[48];
    upper(screen, sizeof(screen), c.screen);
    snprintf(caption, sizeof(caption), "%s", screen);

    lv_label_set_text(g_hello, "Welcome,");
    lv_label_set_text(g_name, c.name);
    lv_obj_set_style_text_font(g_hello, &spacegrotesk_44_welcome, 0);
    lv_coord_t helloW = textWidth("Welcome,", &spacegrotesk_44_welcome);
    lv_coord_t nameW = textWidth(c.name, &spacegrotesk_44_name);
    lv_coord_t lineW = static_cast<lv_coord_t>(helloW + kHelloGap + nameW);
    bool dots = c.count > 1;
    lv_coord_t headCy, capCy, dotsCy;
    if (lineW <= kMaxLineW) {
        headCy = dots ? kHeadCy : kHeadCyAlone;
        capCy = dots ? kCapCy : kCapCyAlone;
        dotsCy = kDotsCy;
        lv_coord_t x = static_cast<lv_coord_t>((kW - lineW) / 2);
        placeHeadline(g_hello, x, headCy);
        placeHeadline(g_name, static_cast<lv_coord_t>(x + helloW + kHelloGap), headCy);
    } else {
        // A long name gets the line to itself, "Welcome," smaller above it.
        headCy = kSplitHeadCy;
        capCy = kSplitCapCy;
        dotsCy = kSplitDotsCy;
        lv_obj_set_style_text_font(g_hello, &spacegrotesk_22_maint, 0);
        helloW = textWidth("Welcome,", &spacegrotesk_22_maint);
        placeCentred(g_hello, static_cast<lv_coord_t>((kW - helloW) / 2), kSplitHelloCy);
        placeHeadline(g_name, static_cast<lv_coord_t>((kW - nameW) / 2), headCy);
        lineW = nameW;
    }
    lv_obj_clear_flag(g_hello, LV_OBJ_FLAG_HIDDEN);
    layoutCaption(caption, c.scene, c.sceneColor, capCy);
    layoutDots(c.index, c.count, dotsCy);
    prepare(headCy, lineW, waitForPlay);
}

void showNoProfiles() {
    lv_obj_add_flag(g_hello, LV_OBJ_FLAG_HIDDEN);
    const char *head = "No profiles yet";
    lv_label_set_text(g_name, head);
    lv_coord_t w = textWidth(head, &spacegrotesk_44_name);
    placeHeadline(g_name, static_cast<lv_coord_t>((kW - w) / 2), kHeadCyAlone);
    layoutCaption("ADD ONE ON THE MAINTENANCE PAGE  \xC2\xB7  HOLD \xE2\x86\x93", nullptr, 0, kCapCyAlone);
    layoutDots(0, 0, kDotsCy);
    prepare(kHeadCyAlone, w, false);
}

void play() {
    if (g_state != State::Waiting) return;
    g_state = State::Playing;
    g_startMs = lv_tick_get();
    if (!g_timer) g_timer = lv_timer_create(tick, 20, nullptr);
    apply(0);
}

void skip() {
    if (g_state == State::Waiting) {
        finish();
        return;
    }
    if (g_state != State::Playing) return;
    uint32_t t = lv_tick_elaps(g_startMs);
    if (t < g_outA) {
        g_outA = t;
        g_outB = t + kSkipMs;
    }
}

bool shown() { return g_state != State::Hidden; }

bool covering() {
    if (g_state == State::Waiting) return true;
    return g_state == State::Playing && lv_tick_elaps(g_startMs) < g_outA;
}

} // namespace WelcomeUi

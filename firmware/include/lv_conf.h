/* LVGL v8.3 configuration for the virtual-cockpit gauge cluster.
 * Trimmed down from the stock lv_conf_template.h: only the widgets this UI
 * actually uses are enabled (lv_label, lv_bar, lv_canvas, lv_img, lv_obj),
 * to keep flash usage down on top of the custom font glyph subsets.
 *
 * Picked up automatically because platformio.ini passes
 * -DLV_CONF_INCLUDE_SIMPLE and -I include, so lvgl.h resolves this file with
 * a bare #include "lv_conf.h".
 */
#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

/*====================
   COLOR SETTINGS
 *====================*/
#define LV_COLOR_DEPTH 16
/* Confirmed on real hardware: this panel expects big-endian (high byte
 * first) RGB565 over QSPI, like virtually all SPI/QSPI TFT controllers, but
 * LVGL's buffer holds each pixel in the CPU's native little-endian byte
 * order by default. This pre-swaps each pixel's bytes so a raw memcpy sends
 * correct wire order -- fixes the "every color shifted to a different hue"
 * symptom seen with this at 0 (e.g. background #0a0b0d -> dark purple,
 * #35d94b green -> violet, near-white #eaf1f5 -> green -- verified by hand
 * against the RGB565 bit math). */
#define LV_COLOR_16_SWAP 1
#define LV_COLOR_SCREEN_TRANSP 0
#define LV_COLOR_MIX_ROUND_OFS 0
#define LV_COLOR_CHROMA_KEY lv_color_hex(0x00ff00)

/*=========================
   MEMORY SETTINGS
 *=========================*/
/* Draw buffers (the two full-screen PSRAM framebuffers) are allocated
 * separately via heap_caps_malloc in display_driver.cpp, NOT out of this
 * pool -- this pool only needs to cover LVGL's own object/style bookkeeping
 * for a small, static, ~15-widget UI, so a modest internal-SRAM pool is fine. */
#define LV_MEM_CUSTOM 0
/* 64 KB since the maintenance screen: its QR code's canvas and the two
 * buffers lv_qrcode_update() takes while encoding, plus a 40 px font's glyph
 * buffers, left 48 KB with under 2 KB to spare in the 64-bit simulator --
 * and LVGL stops dead (LV_ASSERT_HANDLER) when it runs out. */
#define LV_MEM_SIZE (64U * 1024U)
#define LV_MEM_ADR 0
/* LV_MEM_POOL_INCLUDE / LV_MEM_POOL_ALLOC intentionally absent: defining them
 * (even empty) triggers lv_mem.c's custom-pool #include path, which requires a
 * real filename. LVGL template #undefs these; we just omit them. */

/*====================
   HAL SETTINGS
 *====================*/
/* ms. Also the period of LVGL's animations and of the per-frame UI timers
 * (energy-flow particles, efficiency graph scale), so they step every frame
 * rather than at UI_SYNC_INTERVAL_MS. */
#define LV_DISP_DEF_REFR_PERIOD 16
#define LV_INDEV_DEF_READ_PERIOD 33
#define LV_TICK_CUSTOM 0
#define LV_DPI_DEF 130

/*=======================
 * FEATURE CONFIGURATION
 *=======================*/
#define LV_DRAW_COMPLEX 1
/* Caches the side gauges' glow shadow corner, shadow_width + radius = 10 px
 * square: it has to be larger than that, or it is recomputed every frame. */
#define LV_SHADOW_CACHE_SIZE 16
#define LV_CIRCLE_CACHE_SIZE 4

#define LV_LAYER_SIMPLE_BUF_SIZE (24 * 1024)
#define LV_LAYER_SIMPLE_FALLBACK_BUF_SIZE (3 * 1024)

#define LV_IMG_CACHE_DEF_SIZE 4
#define LV_GRADIENT_MAX_STOPS 2
#define LV_GRAD_CACHE_DEF_SIZE 0
/* For the LED screen's background: a 2-stop gradient 640 px wide bands
 * visibly in RGB565. Only objects that set bg_dither_mode pay for it (one
 * line of dither per row drawn); every other gradient is unaffected. */
#define LV_DITHER_GRADIENT 1
#define LV_DITHER_ERROR_DIFFUSION 0

#define LV_DISP_ROT_MAX_BUF (10 * 1024)

#define LV_USE_USER_DATA 1

#define LV_ENABLE_GC 0

/*=====================
 *  COMPILER SETTINGS
 *====================*/
#define LV_BIG_ENDIAN_SYSTEM 0
#define LV_ATTRIBUTE_TICK_INC
#define LV_ATTRIBUTE_TIMER_HANDLER
#define LV_ATTRIBUTE_FLUSH_READY
#define LV_ATTRIBUTE_MEM_ALIGN_SIZE 1
#define LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_LARGE_CONST
#define LV_ATTRIBUTE_LARGE_RAM_ARRAY
#define LV_ATTRIBUTE_FAST_MEM
#define LV_ATTRIBUTE_DMA
#define LV_EXPORT_CONST_INT(int_value) struct _silence_gcc_warning
#define LV_USE_LARGE_COORD 0

/*==================
 *   FONT USAGE
 *==================*/
/* All builtin fonts off -- this UI only uses the custom DIN Next LT Pro
 * glyph-subset fonts generated into src/ui/fonts/. */
#define LV_FONT_MONTSERRAT_8  0
#define LV_FONT_MONTSERRAT_10 0
#define LV_FONT_MONTSERRAT_12 0
#define LV_FONT_MONTSERRAT_14 1 /* kept as a fallback default font, see below */
#define LV_FONT_MONTSERRAT_16 0
#define LV_FONT_MONTSERRAT_18 0
#define LV_FONT_MONTSERRAT_20 0
#define LV_FONT_MONTSERRAT_22 0
#define LV_FONT_MONTSERRAT_24 0
#define LV_FONT_MONTSERRAT_26 0
#define LV_FONT_MONTSERRAT_28 0
#define LV_FONT_MONTSERRAT_30 0
#define LV_FONT_MONTSERRAT_32 0
#define LV_FONT_MONTSERRAT_34 0
#define LV_FONT_MONTSERRAT_36 0
#define LV_FONT_MONTSERRAT_38 0
#define LV_FONT_MONTSERRAT_40 0
#define LV_FONT_MONTSERRAT_42 0
#define LV_FONT_MONTSERRAT_44 0
#define LV_FONT_MONTSERRAT_46 0
#define LV_FONT_MONTSERRAT_48 0

#define LV_FONT_MONTSERRAT_12_SUBPX 0
#define LV_FONT_MONTSERRAT_28_COMPRESSED 0
#define LV_FONT_DEJAVU_16_PERSIAN_HEBREW 0
#define LV_FONT_SIMSUN_16_CJK 0
#define LV_FONT_UNSCII_8 0
#define LV_FONT_UNSCII_16 0

#define LV_FONT_CUSTOM_DECLARE

#define LV_FONT_DEFAULT &lv_font_montserrat_14
#define LV_FONT_FMT_TXT_LARGE 1
/* gen_fonts.sh passes --no-compress, so no font here needs this; it stays on
 * because a font generated without it (lv_font_conv's default, RLE,
 * `.bitmap_format = 1`) would otherwise fail to decode and, with
 * LV_USE_FONT_PLACEHOLDER=1 below drawing nothing for undecodable glyphs,
 * render blank -- this was the missing-text bug on real hardware. */
#define LV_USE_FONT_COMPRESSED 1
#define LV_USE_FONT_PLACEHOLDER 1

/*=================
 *  TEXT SETTINGS
 *=================*/
#define LV_TXT_ENC LV_TXT_ENC_UTF8
#define LV_TXT_BREAK_CHARS " ,.;:-_"
#define LV_TXT_LINE_BREAK_LONG_LEN 0
#define LV_TXT_LINE_BREAK_LONG_PRE_MIN_LEN 3
#define LV_TXT_LINE_BREAK_LONG_POST_MIN_LEN 3
#define LV_TXT_COLOR_CMD "#"
#define LV_USE_BIDI 0
#define LV_USE_ARABIC_PERSIAN_CHARS 0

/*==================
 *  WIDGET USAGE
 *================*/
#define LV_USE_ARC 0
#define LV_USE_BAR 1   /* battery HV gauge */
#define LV_USE_BTN 0
#define LV_USE_BTNMATRIX 0
#define LV_USE_CANVAS 1 /* energy-flow icons and arrows */
#define LV_USE_CHECKBOX 0
#define LV_USE_DROPDOWN 0
#define LV_USE_IMG 1    /* battery/temperature glyphs, if rendered as bitmaps */
#define LV_USE_LABEL 1
#if LV_USE_LABEL
    #define LV_LABEL_TEXT_SELECTION 0
    #define LV_LABEL_LONG_TXT_HINT 0
    #define LV_LABEL_WAIT_CHAR_COUNT 3
#endif
#define LV_USE_LINE 0
#define LV_USE_ROLLER 0
#define LV_USE_SLIDER 0
#define LV_USE_SWITCH 0
#define LV_USE_TEXTAREA 0
#define LV_USE_TABLE 0

/*==================
 * EXTRA COMPONENTS
 *==================*/
#define LV_USE_CALENDAR 0
#define LV_USE_CHART 0
#define LV_USE_COLORWHEEL 0
#define LV_USE_IMGBTN 0
#define LV_USE_KEYBOARD 0
#define LV_USE_LED 0
#define LV_USE_LIST 0
#define LV_USE_MENU 0
#define LV_USE_METER 0
#define LV_USE_MSGBOX 0
#define LV_USE_SPAN 0
#define LV_USE_SPINBOX 0
#define LV_USE_SPINNER 0
#define LV_USE_TABVIEW 0
#define LV_USE_TILEVIEW 0
#define LV_USE_WIN 0

/* Every widget in this UI has its default styles explicitly stripped
 * (lv_obj_remove_style_all) and every color/font set explicitly, so no
 * theme's defaults are actually relied upon -- but keep the stock default
 * theme enabled anyway (cheap) rather than risk relying on a display having
 * *no* theme at all, which is a less common/less-tested LVGL configuration. */
#define LV_USE_THEME_DEFAULT 1
#if LV_USE_THEME_DEFAULT
    #define LV_THEME_DEFAULT_DARK 1
    #define LV_THEME_DEFAULT_GROW 0
    #define LV_THEME_DEFAULT_TRANSITION_TIME 0
#endif
#define LV_USE_THEME_BASIC 0
#define LV_USE_THEME_MONO 0

#define LV_USE_FLEX 0
#define LV_USE_GRID 0

/*==================
 * OTHERS
 *==================*/
#define LV_USE_SNAPSHOT 1  /* the welcome screen blurs a picture of the screen behind it */
#define LV_USE_MONKEY 0
#define LV_USE_GRIDNAV 0
#define LV_USE_FRAGMENT 0
#define LV_USE_IMGFONT 0
#define LV_USE_MSG 0
#define LV_USE_IME_PINYIN 0

/* Maintenance screen (src/ui/maintenance_ui.cpp): the settings page's
 * address, or the cockpit network's join code. Draws on a canvas. */
#define LV_USE_QRCODE 1

/*==================
 * DEVICES
 *==================*/
#define LV_USE_GPU_STM32_DMA2D 0
#define LV_USE_GPU_NXP_PXP 0
#define LV_USE_GPU_NXP_VG_LITE 0
#define LV_USE_GPU_SDL 0
#define LV_USE_TFT_ESPI 0

/*==================
 * EXAMPLES
 *==================*/
#define LV_BUILD_EXAMPLES 0

/*==================
 * DEMO USAGE
 *==================*/
#define LV_USE_DEMO_WIDGETS 0
#define LV_USE_DEMO_KEYPAD_AND_ENCODER 0
#define LV_USE_DEMO_BENCHMARK 0
#define LV_USE_DEMO_STRESS 0
#define LV_USE_DEMO_MUSIC 0

/*--END OF LV_CONF_H--*/

#endif /*LV_CONF_H*/

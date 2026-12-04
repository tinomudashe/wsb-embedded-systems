/**
 * Lean LVGL 9 configuration for ESP32-2432S028R (CYD 320x240 RGB565)
 * and macOS Native SDL2 Desktop Simulator ([env:sim]).
 */
#if 1
#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

/* Color settings */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565

/* Memory & Stdlib:
 * On ESP32, give LVGL a dedicated 36 KB static TLSF pool so Core 0 Wi-Fi/BLE
 * heap spikes can never starve LVGL draw tasks. */
#ifdef UI_SIMULATOR_SDL
    #define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#else
    #define LV_USE_STDLIB_MALLOC LV_STDLIB_BUILTIN
    #define LV_MEM_SIZE          (44U * 1024U)
    #define LV_MEM_POOL_INCLUDE  <stdlib.h>
    #define LV_MEM_POOL_ALLOC    malloc
#endif
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

/* HAL & refresh cadence: 10 ms (100 Hz) for instant touch & smooth UI */
#define LV_DEF_REFR_PERIOD  10
#define LV_DPI_DEF          143
#define LV_USE_OS           LV_OS_NONE

/* Rendering engine */
#define LV_DRAW_BUF_STRIDE_ALIGN 1
#define LV_DRAW_BUF_ALIGN        4
#define LV_USE_DRAW_SW           1
#define LV_DRAW_SW_COMPLEX       1

/* Logging: enabled at WARN level per LVGL PlatformIO guide */
#define LV_USE_LOG  1
#if LV_USE_LOG
    #define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
    #define LV_LOG_PRINTF 0
#endif

#define LV_USE_ASSERT_NULL          1
#define LV_USE_ASSERT_MALLOC        1
#define LV_USE_ASSERT_STYLE         0
#define LV_USE_ASSERT_MEM_INTEGRITY 0
#define LV_USE_ASSERT_OBJ           0

/* Font settings: Inter (400/600) + IBM Plex Mono (500) + FontAwesome LV_SYMBOL_* */
#define LV_FONT_MONTSERRAT_8  0
#define LV_FONT_MONTSERRAT_10 0
#define LV_FONT_MONTSERRAT_12 0
#define LV_FONT_MONTSERRAT_14 0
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

#define LV_FONT_CUSTOM_DECLARE \
    LV_FONT_DECLARE(lv_font_inter_12) \
    LV_FONT_DECLARE(lv_font_inter_14) \
    LV_FONT_DECLARE(lv_font_inter_14_sb) \
    LV_FONT_DECLARE(lv_font_inter_17_sb) \
    LV_FONT_DECLARE(lv_font_plex_mono_13) \
    LV_FONT_DECLARE(lv_font_plex_mono_24)

#define LV_FONT_DEFAULT &lv_font_inter_14
#define LV_FONT_FMT_TXT_LARGE 0
#define LV_USE_FONT_COMPRESSED 0
#define LV_USE_FONT_PLACEHOLDER 1

/* Text encoding */
#define LV_TXT_ENC LV_TXT_ENC_UTF8

/* Core widgets used by WSB Telemetry CYD UI */
#define LV_WIDGETS_HAS_DEFAULT_VALUE 1
#define LV_USE_ANIMIMG      0
#define LV_USE_ARC          1
#define LV_USE_BAR          1
#define LV_USE_BUTTON       1
#define LV_USE_BUTTONMATRIX 0
#define LV_USE_CALENDAR     0
#define LV_USE_CANVAS       1
#define LV_USE_CHART        0
#define LV_USE_CHECKBOX     0
#define LV_USE_DROPDOWN     0
#define LV_USE_IMAGE        1
#define LV_USE_IMAGEBUTTON  0
#define LV_USE_KEYBOARD     0
#define LV_USE_LABEL        1
#define LV_USE_LED          0
#define LV_USE_LINE         0
#define LV_USE_LIST         0
#define LV_USE_MENU         0
#define LV_USE_MSGBOX       0
#define LV_USE_ROLLER       0
#define LV_USE_SCALE        0
#define LV_USE_SLIDER       0
#define LV_USE_SPAN         0
#define LV_USE_SPINBOX      0
#define LV_USE_SPINNER      1
#define LV_USE_SWITCH       0
#define LV_USE_TEXTAREA     0
#define LV_USE_TABLE        0
#define LV_USE_TABVIEW      0
#define LV_USE_TILEVIEW     0
#define LV_USE_WIN          0

/* Themes & Layouts */
#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 0
#define LV_USE_THEME_SIMPLE  1
#define LV_USE_FLEX 1
#define LV_USE_GRID 0

/* 3rd-party libs inside LVGL: QRCode */
#define LV_USE_QRCODE  1
#define LV_USE_BARCODE 0

/* Native Desktop Simulator ([env:sim]) SDL2 Display & Input Driver */
#ifdef UI_SIMULATOR_SDL
    #define LV_USE_SDL 1
    #define LV_SDL_INCLUDE_PATH <SDL2/SDL.h>
    #define LV_SDL_RENDER_MODE LV_DISPLAY_RENDER_MODE_DIRECT
    #define LV_SDL_BUF_COUNT 1
    #define LV_SDL_ACCELERATED 1
    #define LV_SDL_FULLSCREEN 0
    #define LV_SDL_DIRECT_EXIT 1
    #define LV_SDL_MOUSEWHEEL_MODE LV_SDL_MOUSEWHEEL_MODE_ENCODER
#else
    #define LV_USE_SDL 0
#endif

/* Disable examples & demos */
#define LV_BUILD_EXAMPLES     0
#define LV_BUILD_DEMOS        0
#define LV_USE_DEMO_WIDGETS   0
#define LV_USE_DEMO_BENCHMARK 0

#endif /* LV_CONF_H */
#endif

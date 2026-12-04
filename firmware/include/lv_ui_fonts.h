#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <lvgl.h>

// Inter Regular 400 (body & labels) + Inter SemiBold 600 (titles & buttons)
LV_FONT_DECLARE(lv_font_inter_12);
LV_FONT_DECLARE(lv_font_inter_14);
LV_FONT_DECLARE(lv_font_inter_14_sb);
LV_FONT_DECLARE(lv_font_inter_17_sb);

// IBM Plex Mono Medium 500 (tabular clocks, coordinates & large numeric telemetry)
LV_FONT_DECLARE(lv_font_plex_mono_13);
LV_FONT_DECLARE(lv_font_plex_mono_24);

#ifdef __cplusplus
}
#endif

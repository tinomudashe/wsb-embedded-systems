#pragma once

#include <lvgl.h>
#include <stdint.h>
#include "lv_ui_fonts.h"

// ============================================================================
// Design Tokens (Principle 1, 4, 7: 60-30-10 Palette, WCAG >= 4.83:1, >= 48px)
// ============================================================================

// Viewport Zones (320 x 240)
constexpr int32_t UI_SCREEN_W  = 320;
constexpr int32_t UI_SCREEN_H  = 240;
constexpr int32_t UI_TOP_BAR_H = 32;                       // y = 0..32 (Back btn ext_click_area=8 -> 48px hit)
constexpr int32_t UI_NAV_BAR_H = 48;                       // y = 192..240 (4 x 80x48 Fitts's Law tabs)
constexpr int32_t UI_NAV_BAR_Y = UI_SCREEN_H - UI_NAV_BAR_H;
constexpr int32_t UI_CONTENT_Y = UI_TOP_BAR_H;             // y = 32..192
constexpr int32_t UI_CONTENT_H = UI_NAV_BAR_Y - UI_TOP_BAR_H; // 160 px scrollable flex viewport

// Fitts's Law Minimum Interactive Height
constexpr int32_t UI_TOUCH_MIN_H = 48;

// Spacing & Radius Scale
constexpr int32_t UI_SPACE_XS = 4;
constexpr int32_t UI_SPACE_SM = 8;
constexpr int32_t UI_SPACE_MD = 10;
constexpr int32_t UI_SPACE_LG = 12;
constexpr int32_t UI_RAD_SM   = 4;
constexpr int32_t UI_RAD_MD   = 6;

// 60-30-10 Color Tokens (All Foreground/Background Pairs Verified >= 4.83:1 WCAG AA/AAA)
constexpr uint32_t UI_COL_CANVAS          = 0xFFFFFF; // 60% dominant white canvas
constexpr uint32_t UI_COL_SURFACE         = 0xF4F4F5; // 30% subtle neutral surface
constexpr uint32_t UI_COL_SURFACE_PRESSED = 0xD4D4D8; // Tactile pressed neutral surface
constexpr uint32_t UI_COL_BORDER          = 0xE4E4E7; // 1px crisp structural hairline
constexpr uint32_t UI_COL_INK             = 0x09090B; // Primary text (19.8:1 on #FFFFFF)
constexpr uint32_t UI_COL_MUTED           = 0x52525B; // Secondary text (7.81:1 on #FFFFFF, 7.05:1 on #F4F4F5)
constexpr uint32_t UI_COL_WHITE           = 0xFFFFFF; // Inverse text
constexpr uint32_t UI_COL_BRAND           = 0x0066FF; // 10% Merito Blue CTA (4.83:1 with #FFFFFF)
constexpr uint32_t UI_COL_BRAND_PRESSED   = 0x0047B3; // Pressed Merito Blue (7.80:1 with #FFFFFF)
constexpr uint32_t UI_COL_BRAND_ON_LIGHT  = 0x0052CC; // Accessible blue text on #FFFFFF/#F4F4F5 (6.20:1+)
constexpr uint32_t UI_COL_ALERT_INK       = 0x09090B; // High-contrast dark alert surface (19.8:1 with #FFFFFF)

// Typography Scale:
// - Inter Regular 400 for body/labels/captions
// - Inter SemiBold 600 for titles/buttons
// - IBM Plex Mono 500 for tabular numeric readouts, clocks, and telemetry
#define UI_FONT_CAPTION (&lv_font_inter_12)
#define UI_FONT_BODY    (&lv_font_inter_14)
#define UI_FONT_BUTTON  (&lv_font_inter_14_sb)
#define UI_FONT_TITLE   (&lv_font_inter_17_sb)
#define UI_FONT_MONO_SM (&lv_font_plex_mono_13)
#define UI_FONT_HERO    (&lv_font_plex_mono_24)

struct UiThemeStyles {
  lv_style_t screen;
  lv_style_t scrollViewport;
  lv_style_t card;
  lv_style_t cardAccent;
  lv_style_t btnPrimary;
  lv_style_t btnSecondary;
  lv_style_t btnPressed;
  lv_style_t btnSecondaryPressed;
  lv_style_t btnDisabled;
  lv_style_t navBar;
  lv_style_t navTab;
  lv_style_t navTabActive;
  lv_style_t navTabPressed;
  lv_style_t badgeNeutral;
  lv_style_t badgeBrand;
  lv_style_t badgeAlert;
};

void uiThemeInit();
const UiThemeStyles& uiThemeGet();

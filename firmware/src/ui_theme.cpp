#include "ui_theme.h"

namespace {

UiThemeStyles s_styles;
lv_style_transition_dsc_t s_btnTransition;
bool s_inited = false;

const lv_style_prop_t kBtnTransitionProps[] = {
    LV_STYLE_BG_COLOR,
    LV_STYLE_TRANSLATE_Y,
    LV_STYLE_PROP_INV,
};

}  // namespace

void uiThemeInit() {
  if (s_inited) return;
  s_inited = true;

  lv_style_transition_dsc_init(&s_btnTransition, kBtnTransitionProps,
                               lv_anim_path_ease_out, 90, 0, nullptr);

  // Root screen (60% pure white canvas)
  lv_style_init(&s_styles.screen);
  lv_style_set_bg_color(&s_styles.screen, lv_color_hex(UI_COL_CANVAS));
  lv_style_set_bg_opa(&s_styles.screen, LV_OPA_COVER);
  lv_style_set_text_color(&s_styles.screen, lv_color_hex(UI_COL_INK));
  lv_style_set_text_font(&s_styles.screen, UI_FONT_BODY);
  lv_style_set_pad_all(&s_styles.screen, 0);
  lv_style_set_border_width(&s_styles.screen, 0);

  // Scrollable content viewport (y = 32..192, generous negative space)
  lv_style_init(&s_styles.scrollViewport);
  lv_style_set_bg_color(&s_styles.scrollViewport, lv_color_hex(UI_COL_CANVAS));
  lv_style_set_bg_opa(&s_styles.scrollViewport, LV_OPA_COVER);
  lv_style_set_pad_hor(&s_styles.scrollViewport, UI_SPACE_MD);
  lv_style_set_pad_ver(&s_styles.scrollViewport, UI_SPACE_SM);
  lv_style_set_pad_row(&s_styles.scrollViewport, UI_SPACE_SM);
  lv_style_set_border_width(&s_styles.scrollViewport, 0);

  // Clean flat card (zero drop shadows, 1px hairline border)
  lv_style_init(&s_styles.card);
  lv_style_set_bg_color(&s_styles.card, lv_color_hex(UI_COL_CANVAS));
  lv_style_set_bg_opa(&s_styles.card, LV_OPA_COVER);
  lv_style_set_border_color(&s_styles.card, lv_color_hex(UI_COL_BORDER));
  lv_style_set_border_width(&s_styles.card, 1);
  lv_style_set_radius(&s_styles.card, UI_RAD_MD);
  lv_style_set_pad_all(&s_styles.card, UI_SPACE_MD);
  lv_style_set_shadow_width(&s_styles.card, 0);

  // Top Merito Blue accent strip inside featured cards
  lv_style_init(&s_styles.cardAccent);
  lv_style_set_bg_color(&s_styles.cardAccent, lv_color_hex(UI_COL_BRAND));
  lv_style_set_bg_opa(&s_styles.cardAccent, LV_OPA_COVER);
  lv_style_set_radius(&s_styles.cardAccent, 2);
  lv_style_set_border_width(&s_styles.cardAccent, 0);

  // Primary CTA button (10% focal Merito Blue, >= 48px height, smooth 90ms transition)
  lv_style_init(&s_styles.btnPrimary);
  lv_style_set_bg_color(&s_styles.btnPrimary, lv_color_hex(UI_COL_BRAND));
  lv_style_set_bg_opa(&s_styles.btnPrimary, LV_OPA_COVER);
  lv_style_set_border_width(&s_styles.btnPrimary, 0);
  lv_style_set_radius(&s_styles.btnPrimary, UI_RAD_MD);
  lv_style_set_shadow_width(&s_styles.btnPrimary, 0);
  lv_style_set_text_color(&s_styles.btnPrimary, lv_color_hex(UI_COL_WHITE));
  lv_style_set_text_font(&s_styles.btnPrimary, UI_FONT_BUTTON);
  lv_style_set_pad_hor(&s_styles.btnPrimary, UI_SPACE_MD);
  lv_style_set_pad_column(&s_styles.btnPrimary, 6);
  lv_style_set_transition(&s_styles.btnPrimary, &s_btnTransition);

  // Secondary neutral button (30% neutral surface, >= 48px height)
  lv_style_init(&s_styles.btnSecondary);
  lv_style_set_bg_color(&s_styles.btnSecondary, lv_color_hex(UI_COL_SURFACE));
  lv_style_set_bg_opa(&s_styles.btnSecondary, LV_OPA_COVER);
  lv_style_set_border_color(&s_styles.btnSecondary, lv_color_hex(UI_COL_BORDER));
  lv_style_set_border_width(&s_styles.btnSecondary, 1);
  lv_style_set_radius(&s_styles.btnSecondary, UI_RAD_MD);
  lv_style_set_shadow_width(&s_styles.btnSecondary, 0);
  lv_style_set_text_color(&s_styles.btnSecondary, lv_color_hex(UI_COL_INK));
  lv_style_set_text_font(&s_styles.btnSecondary, UI_FONT_BUTTON);
  lv_style_set_pad_hor(&s_styles.btnSecondary, UI_SPACE_MD);
  lv_style_set_pad_column(&s_styles.btnSecondary, 6);
  lv_style_set_transition(&s_styles.btnSecondary, &s_btnTransition);

  // Tactile pressed states (1px downward press + darkened fill)
  lv_style_init(&s_styles.btnPressed);
  lv_style_set_bg_color(&s_styles.btnPressed, lv_color_hex(UI_COL_BRAND_PRESSED));
  lv_style_set_translate_y(&s_styles.btnPressed, 1);
  lv_style_set_transition(&s_styles.btnPressed, &s_btnTransition);

  lv_style_init(&s_styles.btnSecondaryPressed);
  lv_style_set_bg_color(&s_styles.btnSecondaryPressed, lv_color_hex(UI_COL_SURFACE_PRESSED));
  lv_style_set_translate_y(&s_styles.btnSecondaryPressed, 1);
  lv_style_set_transition(&s_styles.btnSecondaryPressed, &s_btnTransition);

  // Disabled async state (prevents rage-clicking while keeping >= 5.7:1 readability)
  lv_style_init(&s_styles.btnDisabled);
  lv_style_set_bg_color(&s_styles.btnDisabled, lv_color_hex(UI_COL_BORDER));
  lv_style_set_bg_opa(&s_styles.btnDisabled, LV_OPA_COVER);
  lv_style_set_text_color(&s_styles.btnDisabled, lv_color_hex(UI_COL_MUTED));

  // Bottom Navigation Bar (48px tall)
  lv_style_init(&s_styles.navBar);
  lv_style_set_bg_color(&s_styles.navBar, lv_color_hex(UI_COL_CANVAS));
  lv_style_set_bg_opa(&s_styles.navBar, LV_OPA_COVER);
  lv_style_set_border_color(&s_styles.navBar, lv_color_hex(UI_COL_BORDER));
  lv_style_set_border_width(&s_styles.navBar, 1);
  lv_style_set_border_side(&s_styles.navBar, LV_BORDER_SIDE_TOP);
  lv_style_set_pad_all(&s_styles.navBar, 0);

  lv_style_init(&s_styles.navTab);
  lv_style_set_bg_color(&s_styles.navTab, lv_color_hex(UI_COL_CANVAS));
  lv_style_set_bg_opa(&s_styles.navTab, LV_OPA_COVER);
  lv_style_set_border_width(&s_styles.navTab, 0);
  lv_style_set_radius(&s_styles.navTab, UI_RAD_SM);
  lv_style_set_shadow_width(&s_styles.navTab, 0);
  lv_style_set_text_color(&s_styles.navTab, lv_color_hex(UI_COL_MUTED));
  lv_style_set_text_font(&s_styles.navTab, UI_FONT_CAPTION);
  lv_style_set_transition(&s_styles.navTab, &s_btnTransition);

  lv_style_init(&s_styles.navTabActive);
  lv_style_set_bg_color(&s_styles.navTabActive, lv_color_hex(UI_COL_BRAND));
  lv_style_set_bg_opa(&s_styles.navTabActive, LV_OPA_COVER);
  lv_style_set_text_color(&s_styles.navTabActive, lv_color_hex(UI_COL_WHITE));

  lv_style_init(&s_styles.navTabPressed);
  lv_style_set_bg_color(&s_styles.navTabPressed, lv_color_hex(UI_COL_SURFACE_PRESSED));
  lv_style_set_bg_opa(&s_styles.navTabPressed, LV_OPA_COVER);

  // Redundant Status Badges (Surface + Border + Icon + Text)
  lv_style_init(&s_styles.badgeNeutral);
  lv_style_set_bg_color(&s_styles.badgeNeutral, lv_color_hex(UI_COL_SURFACE));
  lv_style_set_bg_opa(&s_styles.badgeNeutral, LV_OPA_COVER);
  lv_style_set_border_color(&s_styles.badgeNeutral, lv_color_hex(UI_COL_BORDER));
  lv_style_set_border_width(&s_styles.badgeNeutral, 1);
  lv_style_set_radius(&s_styles.badgeNeutral, UI_RAD_SM);
  lv_style_set_pad_hor(&s_styles.badgeNeutral, 7);
  lv_style_set_pad_ver(&s_styles.badgeNeutral, 3);
  lv_style_set_text_color(&s_styles.badgeNeutral, lv_color_hex(UI_COL_BRAND_ON_LIGHT));
  lv_style_set_text_font(&s_styles.badgeNeutral, UI_FONT_CAPTION);

  lv_style_init(&s_styles.badgeBrand);
  lv_style_set_bg_color(&s_styles.badgeBrand, lv_color_hex(UI_COL_BRAND));
  lv_style_set_bg_opa(&s_styles.badgeBrand, LV_OPA_COVER);
  lv_style_set_border_width(&s_styles.badgeBrand, 0);
  lv_style_set_radius(&s_styles.badgeBrand, UI_RAD_SM);
  lv_style_set_pad_hor(&s_styles.badgeBrand, 7);
  lv_style_set_pad_ver(&s_styles.badgeBrand, 3);
  lv_style_set_text_color(&s_styles.badgeBrand, lv_color_hex(UI_COL_WHITE));
  lv_style_set_text_font(&s_styles.badgeBrand, UI_FONT_CAPTION);

  lv_style_init(&s_styles.badgeAlert);
  lv_style_set_bg_color(&s_styles.badgeAlert, lv_color_hex(UI_COL_ALERT_INK));
  lv_style_set_bg_opa(&s_styles.badgeAlert, LV_OPA_COVER);
  lv_style_set_border_width(&s_styles.badgeAlert, 0);
  lv_style_set_radius(&s_styles.badgeAlert, UI_RAD_SM);
  lv_style_set_pad_hor(&s_styles.badgeAlert, 7);
  lv_style_set_pad_ver(&s_styles.badgeAlert, 3);
  lv_style_set_text_color(&s_styles.badgeAlert, lv_color_hex(UI_COL_WHITE));
  lv_style_set_text_font(&s_styles.badgeAlert, UI_FONT_CAPTION);
}

const UiThemeStyles& uiThemeGet() {
  return s_styles;
}

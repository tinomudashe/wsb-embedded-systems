#include "ui_primitives.h"

#include <cstdio>
#include <cstring>

namespace {

void onUndoBtnClicked(lv_event_t* e) {
  auto* toast = static_cast<UiUndoToast*>(lv_event_get_user_data(e));
  if (!toast || !toast->hasUndo) return;
  UiUndoCallback cb = toast->onUndo;
  void* ud = toast->userData;
  toast->hasUndo = false;
  toast->onUndo = nullptr;
  toast->onCommit = nullptr;
  toast->untilMs = 0;
  uiSetVisible(toast->box, false);
  if (cb) cb(ud);
}

}  // namespace

void uiSetVisible(lv_obj_t* obj, bool visible) {
  if (!obj) return;
  bool hidden = lv_obj_is_hidden(obj);
  if (visible && hidden) {
    lv_obj_set_hidden(obj, false);
  } else if (!visible && !hidden) {
    lv_obj_set_hidden(obj, true);
  }
}

void uiSetLabelIfChanged(lv_obj_t* lbl, const char* text) {
  if (!lbl || !text) return;
  const char* cur = lv_label_get_text(lbl);
  if (!cur || std::strcmp(cur, text) != 0) {
    lv_label_set_text(lbl, text);
  }
}

lv_obj_t* uiCreateScrollViewport(lv_obj_t* parent) {
  const UiThemeStyles& st = uiThemeGet();
  lv_obj_t* vp = lv_obj_create(parent);
  lv_obj_remove_style_all(vp);
  lv_obj_add_style(vp, &st.scrollViewport, LV_PART_MAIN);
  lv_obj_set_pos(vp, 0, UI_CONTENT_Y);
  lv_obj_set_size(vp, UI_SCREEN_W, UI_CONTENT_H);
  lv_obj_set_flex_flow(vp, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(vp, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_scroll_dir(vp, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(vp, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_set_hidden(vp, true);
  return vp;
}

lv_obj_t* uiCreateCard(lv_obj_t* parent, int32_t w, int32_t h, bool topAccent) {
  const UiThemeStyles& st = uiThemeGet();
  lv_obj_t* card = lv_obj_create(parent);
  lv_obj_remove_style_all(card);
  lv_obj_add_style(card, &st.card, LV_PART_MAIN);
  lv_obj_set_size(card, w, h);
  lv_obj_set_scrollable(card, false);

  if (topAccent) {
    lv_obj_t* accent = lv_obj_create(card);
    lv_obj_remove_style_all(accent);
    lv_obj_add_style(accent, &st.cardAccent, LV_PART_MAIN);
    lv_obj_set_ignore_layout(accent, true);
    lv_obj_set_pos(accent, -UI_SPACE_MD + 3, -UI_SPACE_MD);
    lv_obj_set_size(accent, (w > 0 ? w - 6 : UI_SCREEN_W - 26), 3);
    lv_obj_set_scrollable(accent, false);
  }
  return card;
}

lv_obj_t* uiCreateFlexRow(lv_obj_t* parent, int32_t w, int32_t h, int32_t gap) {
  lv_obj_t* row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, w, h);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, gap, LV_PART_MAIN);
  lv_obj_set_scrollable(row, false);
  return row;
}

// ---------------- Persistent Top Bar ----------------

void uiTopBarCreate(UiTopBar& bar, lv_obj_t* parent, lv_event_cb_t onBackCb, void* userData) {
  bar.root = lv_obj_create(parent);
  lv_obj_remove_style_all(bar.root);
  lv_obj_set_pos(bar.root, 0, 0);
  lv_obj_set_size(bar.root, UI_SCREEN_W, UI_TOP_BAR_H);
  lv_obj_set_style_bg_color(bar.root, lv_color_hex(UI_COL_BRAND), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(bar.root, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_scrollable(bar.root, false);

  // 1) Root status row
  bar.statusRow = lv_obj_create(bar.root);
  lv_obj_remove_style_all(bar.statusRow);
  lv_obj_set_size(bar.statusRow, UI_SCREEN_W, UI_TOP_BAR_H);
  lv_obj_set_scrollable(bar.statusRow, false);

  lv_obj_t* brandPill = lv_obj_create(bar.statusRow);
  lv_obj_remove_style_all(brandPill);
  lv_obj_set_pos(brandPill, 6, 6);
  lv_obj_set_size(brandPill, 58, 20);
  lv_obj_set_style_bg_color(brandPill, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(brandPill, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(brandPill, 3, LV_PART_MAIN);
  lv_obj_set_scrollable(brandPill, false);

  lv_obj_t* brandLbl = lv_label_create(brandPill);
  lv_obj_set_style_text_font(brandLbl, UI_FONT_CAPTION, LV_PART_MAIN);
  lv_obj_set_style_text_color(brandLbl, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_MAIN);
  lv_label_set_text(brandLbl, "MERITO");
  lv_obj_center(brandLbl);

  bar.linkLbl = lv_label_create(bar.statusRow);
  lv_obj_set_pos(bar.linkLbl, 70, 9);
  lv_obj_set_width(bar.linkLbl, 84);
  lv_label_set_long_mode(bar.linkLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_font(bar.linkLbl, UI_FONT_CAPTION, LV_PART_MAIN);
  lv_obj_set_style_text_color(bar.linkLbl, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_label_set_text(bar.linkLbl, LV_SYMBOL_WARNING " Offline");

  bar.gpsLbl = lv_label_create(bar.statusRow);
  lv_obj_set_pos(bar.gpsLbl, 156, 9);
  lv_obj_set_width(bar.gpsLbl, 54);
  lv_label_set_long_mode(bar.gpsLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_font(bar.gpsLbl, UI_FONT_CAPTION, LV_PART_MAIN);
  lv_obj_set_style_text_color(bar.gpsLbl, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_label_set_text(bar.gpsLbl, LV_SYMBOL_GPS " Wait");

  bar.clockLbl = lv_label_create(bar.statusRow);
  lv_obj_set_pos(bar.clockLbl, 210, 9);
  lv_obj_set_width(bar.clockLbl, 46);
  lv_label_set_long_mode(bar.clockLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_font(bar.clockLbl, UI_FONT_MONO_SM, LV_PART_MAIN);
  lv_obj_set_style_text_color(bar.clockLbl, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_label_set_text(bar.clockLbl, "--:--");

  lv_obj_t* qPill = lv_obj_create(bar.statusRow);
  lv_obj_remove_style_all(qPill);
  lv_obj_set_pos(qPill, 258, 6);
  lv_obj_set_size(qPill, 56, 20);
  lv_obj_set_style_bg_color(qPill, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(qPill, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(qPill, 3, LV_PART_MAIN);
  lv_obj_set_scrollable(qPill, false);

  bar.queueLbl = lv_label_create(qPill);
  lv_obj_set_style_text_font(bar.queueLbl, UI_FONT_MONO_SM, LV_PART_MAIN);
  lv_obj_set_style_text_color(bar.queueLbl, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_MAIN);
  lv_label_set_text(bar.queueLbl, "Q:0");
  lv_obj_center(bar.queueLbl);

  // 2) Sub-screen Breadcrumb + [ < Back ] row (48px effective vertical touch zone via ext_click_area=12)
  bar.crumbRow = lv_obj_create(bar.root);
  lv_obj_remove_style_all(bar.crumbRow);
  lv_obj_set_size(bar.crumbRow, UI_SCREEN_W, UI_TOP_BAR_H);
  lv_obj_set_scrollable(bar.crumbRow, false);
  lv_obj_set_hidden(bar.crumbRow, true);

  bar.backBtn = lv_button_create(bar.crumbRow);
  lv_obj_remove_style_all(bar.backBtn);
  lv_obj_set_pos(bar.backBtn, 4, 3);
  lv_obj_set_size(bar.backBtn, 76, 26);
  lv_obj_set_ext_click_area(bar.backBtn, 12); // >= 48px vertical Fitts's Law hit area
  lv_obj_set_style_bg_color(bar.backBtn, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(bar.backBtn, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(bar.backBtn, lv_color_hex(UI_COL_SURFACE_PRESSED), LV_STATE_PRESSED);
  lv_obj_set_style_radius(bar.backBtn, UI_RAD_SM, LV_PART_MAIN);
  lv_obj_set_scrollable(bar.backBtn, false);
  if (onBackCb) {
    lv_obj_add_event_cb(bar.backBtn, onBackCb, LV_EVENT_CLICKED, userData);
  }

  lv_obj_t* backLbl = lv_label_create(bar.backBtn);
  lv_obj_set_style_text_font(backLbl, UI_FONT_BUTTON, LV_PART_MAIN);
  lv_obj_set_style_text_color(backLbl, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_MAIN);
  lv_label_set_text(backLbl, LV_SYMBOL_LEFT " Back");
  lv_obj_center(backLbl);

  bar.crumbLbl = lv_label_create(bar.crumbRow);
  lv_obj_set_pos(bar.crumbLbl, 88, 7);
  lv_obj_set_width(bar.crumbLbl, 224);
  lv_label_set_long_mode(bar.crumbLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_font(bar.crumbLbl, UI_FONT_BUTTON, LV_PART_MAIN);
  lv_obj_set_style_text_color(bar.crumbLbl, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_label_set_text(bar.crumbLbl, "");
}

void uiTopBarSetRootStatus(UiTopBar& bar,
                           const char* linkIconAndText,
                           const char* gpsIconAndText,
                           const char* utcClock,
                           const char* queueText) {
  uiSetVisible(bar.crumbRow, false);
  uiSetVisible(bar.statusRow, true);
  uiSetLabelIfChanged(bar.linkLbl, linkIconAndText);
  uiSetLabelIfChanged(bar.gpsLbl, gpsIconAndText);
  uiSetLabelIfChanged(bar.clockLbl, utcClock);
  uiSetLabelIfChanged(bar.queueLbl, queueText);
}

void uiTopBarSetBreadcrumb(UiTopBar& bar, const char* breadcrumbPath) {
  uiSetVisible(bar.statusRow, false);
  uiSetVisible(bar.crumbRow, true);
  uiSetLabelIfChanged(bar.crumbLbl, breadcrumbPath);
}

// ---------------- Fitts's Law >= 48px Action Button ----------------

void uiActionBtnCreate(UiActionBtn& out,
                       lv_obj_t* parent,
                       int32_t w,
                       int32_t h,
                       const char* iconAndText,
                       bool primary,
                       lv_event_cb_t onClick,
                       void* userData) {
  const int32_t safeH = (h > 0 && h < UI_TOUCH_MIN_H) ? UI_TOUCH_MIN_H : h;
  out.btn = lv_button_create(parent);
  out.isPrimary = primary;
  uiActionBtnSetRole(out, primary);
  lv_obj_set_size(out.btn, w, safeH);
  lv_obj_set_flex_flow(out.btn, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(out.btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_scrollable(out.btn, false);
  if (onClick) {
    lv_obj_add_event_cb(out.btn, onClick, LV_EVENT_CLICKED, userData);
  }

  // Spinner is created lazily in uiActionBtnSetBusy() so idle buttons carry no
  // animation or heap cost (each lv_spinner runs an infinite animation).
  out.spinner = nullptr;

  out.label = lv_label_create(out.btn);
  lv_label_set_text(out.label, iconAndText ? iconAndText : "");
}

void uiActionBtnSetRole(UiActionBtn& out, bool primary) {
  if (!out.btn) return;
  const UiThemeStyles& st = uiThemeGet();
  out.isPrimary = primary;
  lv_obj_remove_style_all(out.btn);
  if (primary) {
    lv_obj_add_style(out.btn, &st.btnPrimary, LV_PART_MAIN);
    lv_obj_add_style(out.btn, &st.btnPressed, LV_STATE_PRESSED);
  } else {
    lv_obj_add_style(out.btn, &st.btnSecondary, LV_PART_MAIN);
    lv_obj_add_style(out.btn, &st.btnSecondaryPressed, LV_STATE_PRESSED);
  }
  lv_obj_add_style(out.btn, &st.btnDisabled, LV_STATE_DISABLED);
  lv_obj_set_flex_flow(out.btn, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(out.btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
}

void uiActionBtnSetText(UiActionBtn& out, const char* iconAndText) {
  uiSetLabelIfChanged(out.label, iconAndText);
}

void uiActionBtnSetBusy(UiActionBtn& out, bool busy, const char* textWhenBusyOrIdle) {
  if (!out.btn) return;
  bool disabled = lv_obj_has_state(out.btn, LV_STATE_DISABLED);
  if (busy && !disabled) {
    lv_obj_add_state(out.btn, LV_STATE_DISABLED);
  } else if (!busy && disabled) {
    lv_obj_remove_state(out.btn, LV_STATE_DISABLED);
  }
  if (busy && !out.spinner) {
    out.spinner = lv_spinner_create(out.btn);
    lv_spinner_set_anim_params(out.spinner, 900, 220);
    lv_obj_set_size(out.spinner, 16, 16);
    lv_obj_set_style_arc_width(out.spinner, 2, LV_PART_MAIN);
    lv_obj_set_style_arc_width(out.spinner, 2, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(out.spinner, lv_color_hex(UI_COL_BORDER), LV_PART_MAIN);
    lv_obj_set_style_arc_color(out.spinner, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_INDICATOR);
    lv_obj_move_to_index(out.spinner, 0);
  } else if (!busy && out.spinner) {
    lv_obj_delete(out.spinner);
    out.spinner = nullptr;
  }
  if (textWhenBusyOrIdle) {
    uiSetLabelIfChanged(out.label, textWhenBusyOrIdle);
  }
}

// ---------------- Redundant Status Badge ----------------

static void applyBadgeTone(UiStatusBadge& badge, UiBadgeTone tone) {
  const UiThemeStyles& st = uiThemeGet();
  lv_obj_remove_style_all(badge.pill);
  if (tone == UiBadgeTone::BRAND) {
    lv_obj_add_style(badge.pill, &st.badgeBrand, LV_PART_MAIN);
  } else if (tone == UiBadgeTone::ALERT) {
    lv_obj_add_style(badge.pill, &st.badgeAlert, LV_PART_MAIN);
  } else {
    lv_obj_add_style(badge.pill, &st.badgeNeutral, LV_PART_MAIN);
  }
  badge.currentTone = tone;
}

void uiStatusBadgeCreate(UiStatusBadge& badge,
                         lv_obj_t* parent,
                         UiBadgeTone tone,
                         const char* icon,
                         const char* text) {
  badge.pill = lv_obj_create(parent);
  applyBadgeTone(badge, tone);
  lv_obj_set_size(badge.pill, LV_SIZE_CONTENT, 20);
  lv_obj_set_scrollable(badge.pill, false);

  badge.label = lv_label_create(badge.pill);
  lv_obj_center(badge.label);
  uiStatusBadgeUpdate(badge, tone, icon, text);
}

void uiStatusBadgeUpdate(UiStatusBadge& badge,
                         UiBadgeTone tone,
                         const char* icon,
                         const char* text) {
  if (!badge.pill || !badge.label) return;
  if (badge.currentTone != tone) {
    applyBadgeTone(badge, tone);
  }
  char combined[64];
  if (icon && icon[0] != '\0') {
    std::snprintf(combined, sizeof(combined), "%s %s", icon, text ? text : "");
  } else {
    std::snprintf(combined, sizeof(combined), "%s", text ? text : "");
  }
  uiSetLabelIfChanged(badge.label, combined);
}

// ---------------- Plain-English Error / Recovery Card ----------------

void uiErrorCardCreate(UiErrorCard& err,
                       lv_obj_t* parent,
                       lv_event_cb_t onRetry,
                       lv_event_cb_t onBack,
                       void* userData) {
  err.card = uiCreateCard(parent, 300, LV_SIZE_CONTENT, false);
  lv_obj_set_flex_flow(err.card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(err.card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(err.card, 6, LV_PART_MAIN);
  lv_obj_set_style_border_color(err.card, lv_color_hex(UI_COL_INK), LV_PART_MAIN);

  uiStatusBadgeCreate(err.badge, err.card, UiBadgeTone::ALERT, LV_SYMBOL_WARNING, "ACTION NEEDED");

  err.titleLbl = lv_label_create(err.card);
  lv_obj_set_width(err.titleLbl, 276);
  lv_obj_set_style_text_font(err.titleLbl, UI_FONT_TITLE, LV_PART_MAIN);
  lv_obj_set_style_text_color(err.titleLbl, lv_color_hex(UI_COL_INK), LV_PART_MAIN);
  lv_label_set_text(err.titleLbl, "");

  err.bodyLbl = lv_label_create(err.card);
  lv_obj_set_width(err.bodyLbl, 276);
  lv_label_set_long_mode(err.bodyLbl, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_font(err.bodyLbl, UI_FONT_BODY, LV_PART_MAIN);
  lv_obj_set_style_text_color(err.bodyLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
  lv_label_set_text(err.bodyLbl, "");

  lv_obj_t* actions = uiCreateFlexRow(err.card, 278, UI_TOUCH_MIN_H, UI_SPACE_SM);
  uiActionBtnCreate(err.retryBtn, actions, 152, UI_TOUCH_MIN_H, LV_SYMBOL_REFRESH " Retry", true, onRetry, userData);
  uiActionBtnCreate(err.backBtn, actions, 118, UI_TOUCH_MIN_H, LV_SYMBOL_LEFT " Back", false, onBack, userData);
}

void uiErrorCardBind(UiErrorCard& err,
                     const char* badgeText,
                     const char* title,
                     const char* plainExplanation,
                     const char* retryLabel,
                     bool showBack) {
  uiStatusBadgeUpdate(err.badge, UiBadgeTone::ALERT, LV_SYMBOL_WARNING, badgeText);
  uiSetLabelIfChanged(err.titleLbl, title);
  uiSetLabelIfChanged(err.bodyLbl, plainExplanation);
  uiActionBtnSetText(err.retryBtn, retryLabel);
  uiSetVisible(err.backBtn.btn, showBack);
  lv_obj_set_width(err.retryBtn.btn, showBack ? 152 : 278);
}

// ---------------- Non-Destructive Action / Undo Toast ----------------

void uiUndoToastCreate(UiUndoToast& toast, lv_obj_t* topLayer) {
  toast.box = lv_obj_create(topLayer);
  lv_obj_remove_style_all(toast.box);
  lv_obj_set_pos(toast.box, 8, UI_TOP_BAR_H + 4);
  lv_obj_set_size(toast.box, 304, UI_TOUCH_MIN_H);
  lv_obj_set_style_bg_color(toast.box, lv_color_hex(UI_COL_INK), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(toast.box, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(toast.box, UI_RAD_MD, LV_PART_MAIN);
  lv_obj_set_scrollable(toast.box, false);
  lv_obj_set_hidden(toast.box, true);

  toast.msgLbl = lv_label_create(toast.box);
  lv_obj_set_pos(toast.msgLbl, 12, 14);
  lv_obj_set_width(toast.msgLbl, 206);
  lv_label_set_long_mode(toast.msgLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_font(toast.msgLbl, UI_FONT_BODY, LV_PART_MAIN);
  lv_obj_set_style_text_color(toast.msgLbl, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_label_set_text(toast.msgLbl, "");

  toast.undoBtn = lv_button_create(toast.box);
  lv_obj_remove_style_all(toast.undoBtn);
  lv_obj_set_pos(toast.undoBtn, 222, 6);
  lv_obj_set_size(toast.undoBtn, 76, 34);
  lv_obj_set_ext_click_area(toast.undoBtn, 8);
  lv_obj_set_style_bg_color(toast.undoBtn, lv_color_hex(UI_COL_BRAND), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(toast.undoBtn, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(toast.undoBtn, lv_color_hex(UI_COL_BRAND_PRESSED), LV_STATE_PRESSED);
  lv_obj_set_style_radius(toast.undoBtn, UI_RAD_SM, LV_PART_MAIN);
  lv_obj_set_scrollable(toast.undoBtn, false);
  lv_obj_add_event_cb(toast.undoBtn, onUndoBtnClicked, LV_EVENT_CLICKED, &toast);

  lv_obj_t* undoLbl = lv_label_create(toast.undoBtn);
  lv_obj_set_style_text_font(undoLbl, UI_FONT_BUTTON, LV_PART_MAIN);
  lv_obj_set_style_text_color(undoLbl, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_label_set_text(undoLbl, "Undo");
  lv_obj_center(undoLbl);

  toast.progressBar = lv_bar_create(toast.box);
  lv_obj_set_pos(toast.progressBar, 6, 43);
  lv_obj_set_size(toast.progressBar, 292, 3);
  lv_bar_set_range(toast.progressBar, 0, 100);
  lv_bar_set_value(toast.progressBar, 100, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(toast.progressBar, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(toast.progressBar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(toast.progressBar, lv_color_hex(UI_COL_BRAND), LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(toast.progressBar, LV_OPA_COVER, LV_PART_INDICATOR);
}

void uiUndoToastShowInfo(UiUndoToast& toast, const char* iconAndMsg, uint32_t nowMs, uint32_t durationMs) {
  // Commit any previous pending undoable action immediately before replacing banner
  if (toast.hasUndo && toast.onCommit) {
    UiUndoCallback commitCb = toast.onCommit;
    void* ud = toast.userData;
    toast.hasUndo = false;
    toast.onCommit = nullptr;
    toast.onUndo = nullptr;
    commitCb(ud);
  }
  toast.hasUndo = false;
  toast.onUndo = nullptr;
  toast.onCommit = nullptr;
  toast.startMs = nowMs;
  toast.untilMs = nowMs + (durationMs > 0 ? durationMs : 3000);
  lv_obj_set_width(toast.msgLbl, 280);
  uiSetLabelIfChanged(toast.msgLbl, iconAndMsg ? iconAndMsg : "");
  uiSetVisible(toast.undoBtn, false);
  uiSetVisible(toast.progressBar, false);
  uiSetVisible(toast.box, true);
}

void uiUndoToastShowUndoable(UiUndoToast& toast,
                             const char* msg,
                             uint32_t nowMs,
                             uint32_t durationMs,
                             UiUndoCallback onUndo,
                             UiUndoCallback onCommit,
                             void* userData) {
  if (toast.hasUndo && toast.onCommit) {
    UiUndoCallback prevCommit = toast.onCommit;
    void* prevUd = toast.userData;
    toast.onCommit = nullptr;
    prevCommit(prevUd);
  }
  toast.hasUndo = true;
  toast.onUndo = onUndo;
  toast.onCommit = onCommit;
  toast.userData = userData;
  toast.startMs = nowMs;
  toast.untilMs = nowMs + (durationMs > 0 ? durationMs : 4000);
  lv_obj_set_width(toast.msgLbl, 206);
  uiSetLabelIfChanged(toast.msgLbl, msg ? msg : "");
  lv_bar_set_value(toast.progressBar, 100, LV_ANIM_OFF);
  uiSetVisible(toast.undoBtn, true);
  uiSetVisible(toast.progressBar, true);
  uiSetVisible(toast.box, true);
}

void uiUndoToastTick(UiUndoToast& toast, uint32_t nowMs) {
  if (!toast.box || toast.untilMs == 0) return;

  if (static_cast<int32_t>(toast.untilMs - nowMs) <= 0) {
    UiUndoCallback commitCb = toast.hasUndo ? toast.onCommit : nullptr;
    void* ud = toast.userData;
    toast.hasUndo = false;
    toast.onUndo = nullptr;
    toast.onCommit = nullptr;
    toast.untilMs = 0;
    uiSetVisible(toast.box, false);
    if (commitCb) commitCb(ud);
    return;
  }

  if (toast.hasUndo && toast.untilMs > toast.startMs) {
    uint32_t total = toast.untilMs - toast.startMs;
    uint32_t rem = toast.untilMs - nowMs;
    int32_t pct = static_cast<int32_t>((rem * 100UL) / total);
    lv_bar_set_value(toast.progressBar, pct, LV_ANIM_OFF);
  }
}

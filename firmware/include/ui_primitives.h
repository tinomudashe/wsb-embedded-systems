#pragma once

#include <lvgl.h>
#include <stdint.h>
#include "ui_theme.h"

enum class UiBadgeTone : uint8_t {
  NEUTRAL = 0, // Light grey + dark-blue text (6.2:1)
  BRAND   = 1, // Solid Merito Blue + white text (4.83:1)
  ALERT   = 2, // High-contrast carbon + white text (19.8:1)
};

// Persistent Top Status / Breadcrumb Bar (Principle 2 & 3)
struct UiTopBar {
  lv_obj_t* root = nullptr;
  lv_obj_t* statusRow = nullptr;
  lv_obj_t* linkLbl = nullptr;
  lv_obj_t* gpsLbl = nullptr;
  lv_obj_t* clockLbl = nullptr;
  lv_obj_t* queueLbl = nullptr;

  lv_obj_t* crumbRow = nullptr;
  lv_obj_t* backBtn = nullptr;
  lv_obj_t* crumbLbl = nullptr;
};

// Fitts's Law >= 48px Button with Async Busy Spinner & Disable Lock (Principle 1, 5, 6)
struct UiActionBtn {
  lv_obj_t* btn = nullptr;
  lv_obj_t* spinner = nullptr;
  lv_obj_t* label = nullptr;
  bool isPrimary = true;
};

// Redundant Encoding Badge: Contrast Fill + LV_SYMBOL_* Icon + Text (Principle 4)
struct UiStatusBadge {
  lv_obj_t* pill = nullptr;
  lv_obj_t* label = nullptr;
  UiBadgeTone currentTone = UiBadgeTone::NEUTRAL;
};

// Plain-English Error / Recovery Card with [Retry] & [Back] (Principle 6)
struct UiErrorCard {
  lv_obj_t* card = nullptr;
  UiStatusBadge badge;
  lv_obj_t* titleLbl = nullptr;
  lv_obj_t* bodyLbl = nullptr;
  UiActionBtn retryBtn;
  UiActionBtn backBtn;
};

// Non-Destructive Action / Undo Toast on lv_layer_top() (Principle 2 & 5)
using UiUndoCallback = void (*)(void* userData);

struct UiUndoToast {
  lv_obj_t* box = nullptr;
  lv_obj_t* msgLbl = nullptr;
  lv_obj_t* undoBtn = nullptr;
  lv_obj_t* progressBar = nullptr;
  UiUndoCallback onUndo = nullptr;
  UiUndoCallback onCommit = nullptr;
  void* userData = nullptr;
  uint32_t startMs = 0;
  uint32_t untilMs = 0;
  bool hasUndo = false;
};

// Helpers
void uiSetVisible(lv_obj_t* obj, bool visible);
void uiSetLabelIfChanged(lv_obj_t* lbl, const char* text);
lv_obj_t* uiCreateScrollViewport(lv_obj_t* parent);
lv_obj_t* uiCreateCard(lv_obj_t* parent, int32_t w, int32_t h, bool topAccent = true);
lv_obj_t* uiCreateFlexRow(lv_obj_t* parent, int32_t w, int32_t h, int32_t gap = UI_SPACE_SM);

// Component Builders & Updaters
void uiTopBarCreate(UiTopBar& bar, lv_obj_t* parent, lv_event_cb_t onBackCb, void* userData = nullptr);
void uiTopBarSetRootStatus(UiTopBar& bar,
                           const char* linkIconAndText,
                           const char* gpsIconAndText,
                           const char* utcClock,
                           const char* queueText);
void uiTopBarSetBreadcrumb(UiTopBar& bar, const char* breadcrumbPath);

void uiActionBtnCreate(UiActionBtn& out,
                       lv_obj_t* parent,
                       int32_t w,
                       int32_t h,
                       const char* iconAndText,
                       bool primary,
                       lv_event_cb_t onClick,
                       void* userData = nullptr);
void uiActionBtnSetRole(UiActionBtn& out, bool primary);
void uiActionBtnSetText(UiActionBtn& out, const char* iconAndText);
void uiActionBtnSetBusy(UiActionBtn& out, bool busy, const char* textWhenBusyOrIdle);

void uiStatusBadgeCreate(UiStatusBadge& badge,
                         lv_obj_t* parent,
                         UiBadgeTone tone,
                         const char* icon,
                         const char* text);
void uiStatusBadgeUpdate(UiStatusBadge& badge,
                         UiBadgeTone tone,
                         const char* icon,
                         const char* text);

void uiErrorCardCreate(UiErrorCard& err,
                       lv_obj_t* parent,
                       lv_event_cb_t onRetry,
                       lv_event_cb_t onBack,
                       void* userData = nullptr);
void uiErrorCardBind(UiErrorCard& err,
                     const char* badgeText,
                     const char* title,
                     const char* plainExplanation,
                     const char* retryLabel = LV_SYMBOL_REFRESH " Retry",
                     bool showBack = true);

void uiUndoToastCreate(UiUndoToast& toast, lv_obj_t* topLayer);
void uiUndoToastShowInfo(UiUndoToast& toast, const char* iconAndMsg, uint32_t nowMs, uint32_t durationMs = 3000);
void uiUndoToastShowUndoable(UiUndoToast& toast,
                             const char* msg,
                             uint32_t nowMs,
                             uint32_t durationMs,
                             UiUndoCallback onUndo,
                             UiUndoCallback onCommit,
                             void* userData);
void uiUndoToastTick(UiUndoToast& toast, uint32_t nowMs);

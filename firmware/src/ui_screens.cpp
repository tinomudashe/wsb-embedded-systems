#include "ui_viewmodel.h"

#include <lvgl.h>
#include <cstdio>
#include <cstring>

#include "ui_primitives.h"
#include "ui_theme.h"

namespace {

UiActions s_actions{};
uint8_t s_activeTab = UI_TAB_CLIMATE;
uint32_t s_lastNowMs = 0;

// Sub-screen navigation state (controlled by persistent Top Breadcrumb [< Back] bar)
uint8_t s_envStep = 0;          // 0=Temp, 1=Humidity, 2=Pressure, 3=Air Quality
bool s_envListOpen = false;     // Sub-screen: Climate / All Sensors
bool s_envSensorDismissed = false;

uint8_t s_consentStep = 0;      // 0=Step 1, 1=Step 2 (Accuracy)
bool s_consentEditOpen = false; // Opened from System / Advanced -> Change GPS Privacy
bool s_rideDetailsOpen = false; // Sub-screen: Ride / Coordinates
bool s_rideErrorOpen = false;   // Sub-screen: Ride / Clock Needed (UiErrorCard)
bool s_rideStopUndoPending = false;

uint8_t s_linkSub = 0;          // 0=Root menu, 1=Phone QR, 2=Wi-Fi Setup, 3=Bluetooth
bool s_sysAdvOpen = false;      // Sub-screen: System / Diagnostics

// Async busy lock deadlines (Principle 5 & 6: Spinner + LV_STATE_DISABLED anti-rage-click)
uint32_t s_syncBusyUntilMs = 0;
uint32_t s_bleBusyUntilMs = 0;
uint32_t s_apBusyUntilMs = 0;

// Cached QR string so lv_qrcode_update runs only on change
char s_lastQrPayload[196] = "";
bool s_liveMode = false;
int s_splashCount = 0;

// ---------------- LVGL Widget References ----------------

// Boot splash
lv_obj_t* s_splashRoot = nullptr;
lv_obj_t* s_splashSubLbl = nullptr;
lv_obj_t* s_splashStepLbl = nullptr;
lv_obj_t* s_splashBar = nullptr;

// Live shell
lv_obj_t* s_liveRoot = nullptr;
UiTopBar s_topBar;
lv_obj_t* s_navBar = nullptr;
lv_obj_t* s_navTabs[UI_TAB_COUNT] = {nullptr, nullptr, nullptr, nullptr};
UiUndoToast s_toast;

// Modal viewports (OTA & BLE 6-digit PIN)
lv_obj_t* s_otaVp = nullptr;
lv_obj_t* s_otaTitleLbl = nullptr;
lv_obj_t* s_otaStageLbl = nullptr;
lv_obj_t* s_otaBar = nullptr;
lv_obj_t* s_otaPctLbl = nullptr;

lv_obj_t* s_blePinVp = nullptr;
lv_obj_t* s_blePinCodeLbl = nullptr;

// Consent wizard viewport
lv_obj_t* s_consentVp = nullptr;
UiStatusBadge s_consentBadge;
lv_obj_t* s_consentTitleLbl = nullptr;
lv_obj_t* s_consentSubLbl = nullptr;
UiActionBtn s_consentPrimaryBtn;
UiActionBtn s_consentSecondaryBtn;

// Climate (ENV) viewports
lv_obj_t* s_envHeroVp = nullptr;
UiStatusBadge s_envStepBadge;
UiStatusBadge s_envStateBadge;
lv_obj_t* s_envValueLbl = nullptr;
lv_obj_t* s_envSubLbl = nullptr;

lv_obj_t* s_envErrorVp = nullptr;
UiErrorCard s_envErrorCard;

lv_obj_t* s_envListVp = nullptr;
lv_obj_t* s_envRowVals[4] = {nullptr, nullptr, nullptr, nullptr};

// Ride (GPS) viewports
lv_obj_t* s_rideMainVp = nullptr;
UiStatusBadge s_rideStateBadge;
lv_obj_t* s_rideHeadLbl = nullptr;
lv_obj_t* s_rideSubLbl = nullptr;
UiActionBtn s_rideStartBtn;
UiActionBtn s_rideDetailsBtn;

lv_obj_t* s_rideRecVp = nullptr;
UiStatusBadge s_rideRecBadge;
lv_obj_t* s_rideTimerLbl = nullptr;
lv_obj_t* s_rideMetaLbl = nullptr;
UiActionBtn s_rideStopBtn;

lv_obj_t* s_rideErrorVp = nullptr;
UiErrorCard s_rideErrorCard;

lv_obj_t* s_rideCoordVp = nullptr;
lv_obj_t* s_rideCoordL1 = nullptr;
lv_obj_t* s_rideCoordL2 = nullptr;
lv_obj_t* s_rideCoordL3 = nullptr;

// Connect (LINK) viewports
lv_obj_t* s_linkMenuVp = nullptr;

lv_obj_t* s_linkQrVp = nullptr;
lv_obj_t* s_linkQrObj = nullptr;
UiStatusBadge s_linkQrBadge;
lv_obj_t* s_linkQrL1 = nullptr;
lv_obj_t* s_linkQrL2 = nullptr;
UiActionBtn s_linkApBtn;

lv_obj_t* s_linkBleVp = nullptr;
UiStatusBadge s_linkBleBadge;
lv_obj_t* s_linkBleTitleLbl = nullptr;
lv_obj_t* s_linkBleSubLbl = nullptr;
UiActionBtn s_linkBleBtn;

// System (SYS) viewports
lv_obj_t* s_sysMainVp = nullptr;
UiStatusBadge s_sysStateBadge;
lv_obj_t* s_sysHeadLbl = nullptr;
lv_obj_t* s_sysSubLbl = nullptr;
UiActionBtn s_sysSyncBtn;
UiActionBtn s_sysAdvBtn;

lv_obj_t* s_sysAdvVp = nullptr;
lv_obj_t* s_sysDiagL1 = nullptr;
lv_obj_t* s_sysDiagL2 = nullptr;
lv_obj_t* s_sysDiagL3 = nullptr;
lv_obj_t* s_sysDiagL4 = nullptr;

// ---------------- Helpers ----------------

const char* aqiPlainRating(bool valid, int16_t aqi, UiBadgeTone& outTone, const char*& outIcon) {
  if (!valid) {
    outTone = UiBadgeTone::NEUTRAL;
    outIcon = LV_SYMBOL_REFRESH;
    return "Warming up";
  }
  if (aqi <= 50) {
    outTone = UiBadgeTone::BRAND;
    outIcon = LV_SYMBOL_OK;
    return "Good air";
  }
  if (aqi <= 100) {
    outTone = UiBadgeTone::NEUTRAL;
    outIcon = LV_SYMBOL_OK;
    return "Moderate";
  }
  outTone = UiBadgeTone::ALERT;
  outIcon = LV_SYMBOL_WARNING;
  return (aqi <= 150) ? "Ventilate" : "Poor air";
}

void showOnlyViewport(lv_obj_t* target) {
  lv_obj_t* all[] = {
      s_otaVp,      s_blePinVp,  s_consentVp,   s_envHeroVp,
      s_envErrorVp, s_envListVp, s_rideMainVp,  s_rideRecVp,
      s_rideErrorVp, s_rideCoordVp, s_linkMenuVp, s_linkQrVp,
      s_linkBleVp,  s_sysMainVp, s_sysAdvVp,
  };
  for (lv_obj_t* vp : all) {
    uiSetVisible(vp, vp == target);
  }
}

// ---------------- Callbacks ----------------

void onBreadcrumbBack(lv_event_t* /*e*/) {
  if (s_consentEditOpen && s_consentStep == 0) {
    s_consentEditOpen = false;
    return;
  }
  if (s_consentStep > 0) {
    s_consentStep = 0;
    return;
  }
  if (s_activeTab == UI_TAB_CLIMATE) {
    s_envListOpen = false;
    s_envSensorDismissed = true;
  } else if (s_activeTab == UI_TAB_RIDE) {
    s_rideDetailsOpen = false;
    s_rideErrorOpen = false;
  } else if (s_activeTab == UI_TAB_CONNECT) {
    s_linkSub = 0;
    s_lastQrPayload[0] = '\0';
  } else if (s_activeTab == UI_TAB_SYSTEM) {
    s_sysAdvOpen = false;
  }
}

void onNavTabEvent(lv_event_t* e) {
  auto idx = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  if (idx >= UI_TAB_COUNT) idx = 0;
  if (idx != s_activeTab) {
    s_activeTab = idx;
    s_consentEditOpen = false;
    s_rideErrorOpen = false;
    if (s_actions.onTabChanged) {
      s_actions.onTabChanged(s_actions.ctx, idx);
    }
  }
}

void onEnvPrev(lv_event_t* /*e*/) {
  s_envStep = (s_envStep + 3) % 4;
}

void onEnvNext(lv_event_t* /*e*/) {
  s_envStep = (s_envStep + 1) % 4;
}

void onEnvOpenList(lv_event_t* /*e*/) {
  s_envListOpen = true;
  lv_obj_scroll_to_y(s_envListVp, 0, LV_ANIM_OFF);
}

void onEnvSelectMetricRow(lv_event_t* e) {
  auto idx = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  s_envStep = idx % 4;
  s_envListOpen = false;
}

void onEnvRetrySensor(lv_event_t* /*e*/) {
  s_envSensorDismissed = true;
  uiUndoToastShowInfo(s_toast, LV_SYMBOL_REFRESH " Polling climate bus...", s_lastNowMs, 2000);
}

void onConsentPrimary(lv_event_t* /*e*/) {
  if (s_consentStep == 0) {
    s_consentStep = 1;
    return;
  }
  s_consentStep = 0;
  s_consentEditOpen = false;
  if (s_actions.setGpsConsent) {
    s_actions.setGpsConsent(s_actions.ctx, 1, false);
  }
  uiUndoToastShowInfo(s_toast, LV_SYMBOL_OK " Exact GPS enabled", s_lastNowMs, 2400);
}

void onConsentSecondary(lv_event_t* /*e*/) {
  if (s_consentStep == 0) {
    s_consentStep = 0;
    s_consentEditOpen = false;
    // Non-destructive 4s Undo window before saving declined GPS state
    if (s_actions.setGpsConsent) {
      s_actions.setGpsConsent(s_actions.ctx, 2, false);
    }
    uiUndoToastShowUndoable(
        s_toast, "Sensors-only mode", s_lastNowMs, 4000,
        [](void*) {
          if (s_actions.setGpsConsent) s_actions.setGpsConsent(s_actions.ctx, 0, false);
        },
        nullptr, nullptr);
    return;
  }
  s_consentStep = 0;
  s_consentEditOpen = false;
  if (s_actions.setGpsConsent) {
    s_actions.setGpsConsent(s_actions.ctx, 1, true);
  }
  uiUndoToastShowInfo(s_toast, LV_SYMBOL_OK " ~500m privacy GPS active", s_lastNowMs, 2400);
}

void onRideStart(lv_event_t* /*e*/) {
  bool ok = s_actions.startRide ? s_actions.startRide(s_actions.ctx) : false;
  if (ok) {
    s_rideErrorOpen = false;
    s_rideStopUndoPending = false;
    uiUndoToastShowInfo(s_toast, LV_SYMBOL_PLAY " Ride recording started", s_lastNowMs, 2200);
  } else {
    s_rideErrorOpen = true;
  }
}

void undoStopRideCb(void* /*ud*/) {
  s_rideStopUndoPending = false;
  uiUndoToastShowInfo(s_toast, LV_SYMBOL_PLAY " Recording resumed", s_lastNowMs, 1800);
}

void commitStopRideCb(void* /*ud*/) {
  s_rideStopUndoPending = false;
  if (s_actions.commitStopRide) {
    s_actions.commitStopRide(s_actions.ctx);
  }
  uiUndoToastShowInfo(s_toast, LV_SYMBOL_OK " Ride saved & syncing", s_lastNowMs, 2500);
}

void onRideRequestStop(lv_event_t* /*e*/) {
  // Principle 2: 4-second non-destructive Undo before closing ride CSV
  s_rideStopUndoPending = true;
  uiUndoToastShowUndoable(s_toast, "Finishing ride...", s_lastNowMs, 4000,
                          undoStopRideCb, commitStopRideCb, nullptr);
}

void onRideOpenDetails(lv_event_t* /*e*/) {
  s_rideDetailsOpen = true;
  lv_obj_scroll_to_y(s_rideCoordVp, 0, LV_ANIM_OFF);
}

void onLinkSelectChoice(lv_event_t* e) {
  auto choice = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  s_linkSub = choice;
  s_lastQrPayload[0] = '\0';
}

void onLinkToggleHotspot(lv_event_t* e) {
  auto* vmPtr = static_cast<bool*>(lv_event_get_user_data(e));
  bool currentlyActive = vmPtr ? *vmPtr : false;
  s_apBusyUntilMs = s_lastNowMs + 1200;
  s_lastQrPayload[0] = '\0';
  if (s_actions.toggleHotspot) {
    s_actions.toggleHotspot(s_actions.ctx, !currentlyActive);
  }
}

void onLinkToggleBle(lv_event_t* /*e*/) {
  s_bleBusyUntilMs = s_lastNowMs + 1000;
  if (s_actions.toggleBle) {
    s_actions.toggleBle(s_actions.ctx);
  }
}

void onSysSyncRides(lv_event_t* /*e*/) {
  s_syncBusyUntilMs = s_lastNowMs + 1500;
  if (s_actions.syncRides) {
    s_actions.syncRides(s_actions.ctx);
  }
  uiUndoToastShowInfo(s_toast, LV_SYMBOL_UPLOAD " Syncing queued rides", s_lastNowMs, 2200);
}

void onSysOpenAdv(lv_event_t* /*e*/) {
  s_sysAdvOpen = true;
  lv_obj_scroll_to_y(s_sysAdvVp, 0, LV_ANIM_OFF);
}

void onSysEditPrivacy(lv_event_t* /*e*/) {
  s_sysAdvOpen = false;
  s_activeTab = UI_TAB_RIDE;
  s_consentStep = 0;
  s_consentEditOpen = true;
}

bool s_cachedApStateForBtn = false;

// ---------------- Build UI Hierarchy Once ----------------

lv_obj_t* makeHeroCard(lv_obj_t* parent, int32_t h = 88) {
  lv_obj_t* c = uiCreateCard(parent, 300, h, true);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_ver(c, 8, LV_PART_MAIN);
  lv_obj_set_style_pad_hor(c, 10, LV_PART_MAIN);
  lv_obj_set_style_pad_row(c, 2, LV_PART_MAIN);
  return c;
}

void buildAllScreens() {
  uiThemeInit();
  const UiThemeStyles& st = uiThemeGet();

  lv_obj_t* scr = lv_screen_active();
  lv_obj_remove_style_all(scr);
  lv_obj_add_style(scr, &st.screen, LV_PART_MAIN);
  lv_obj_set_scrollable(scr, false);

  // ==================== 1. Boot Splash ====================
  s_splashRoot = lv_obj_create(scr);
  lv_obj_remove_style_all(s_splashRoot);
  lv_obj_set_size(s_splashRoot, UI_SCREEN_W, UI_SCREEN_H);
  lv_obj_set_style_bg_color(s_splashRoot, lv_color_hex(UI_COL_CANVAS), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_splashRoot, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_scrollable(s_splashRoot, false);
  lv_obj_set_hidden(s_splashRoot, true);

  lv_obj_t* spHdr = lv_obj_create(s_splashRoot);
  lv_obj_remove_style_all(spHdr);
  lv_obj_set_size(spHdr, UI_SCREEN_W, 42);
  lv_obj_set_style_bg_color(spHdr, lv_color_hex(UI_COL_BRAND), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(spHdr, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_scrollable(spHdr, false);

  lv_obj_t* spTitle = lv_label_create(spHdr);
  lv_obj_set_pos(spTitle, 14, 11);
  lv_obj_set_style_text_font(spTitle, UI_FONT_TITLE, LV_PART_MAIN);
  lv_obj_set_style_text_color(spTitle, lv_color_hex(UI_COL_WHITE), LV_PART_MAIN);
  lv_label_set_text(spTitle, "WSB Merito Telemetry");

  lv_obj_t* spCard = uiCreateCard(s_splashRoot, 296, 152, true);
  lv_obj_set_pos(spCard, 12, 58);
  UiStatusBadge spBadge;
  uiStatusBadgeCreate(spBadge, spCard, UiBadgeTone::NEUTRAL, LV_SYMBOL_SETTINGS, "STARTING SYSTEM");
  lv_obj_set_pos(spBadge.pill, 0, 4);

  s_splashSubLbl = lv_label_create(spCard);
  lv_obj_set_pos(s_splashSubLbl, 0, 34);
  lv_obj_set_style_text_font(s_splashSubLbl, UI_FONT_BODY, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_splashSubLbl, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_MAIN);
  lv_label_set_text(s_splashSubLbl, "Preparing hardware...");

  s_splashStepLbl = lv_label_create(spCard);
  lv_obj_set_pos(s_splashStepLbl, 0, 58);
  lv_obj_set_width(s_splashStepLbl, 272);
  lv_label_set_long_mode(s_splashStepLbl, LV_LABEL_LONG_CLIP);
  lv_obj_set_style_text_font(s_splashStepLbl, UI_FONT_TITLE, LV_PART_MAIN);
  lv_obj_set_style_text_color(s_splashStepLbl, lv_color_hex(UI_COL_INK), LV_PART_MAIN);
  lv_label_set_text(s_splashStepLbl, "Initializing");

  s_splashBar = lv_bar_create(spCard);
  lv_obj_set_pos(s_splashBar, 0, 102);
  lv_obj_set_size(s_splashBar, 272, 10);
  lv_bar_set_range(s_splashBar, 0, 7);
  lv_bar_set_value(s_splashBar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(s_splashBar, lv_color_hex(UI_COL_SURFACE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_splashBar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(s_splashBar, UI_RAD_SM, LV_PART_MAIN);
  lv_obj_set_style_bg_color(s_splashBar, lv_color_hex(UI_COL_BRAND), LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(s_splashBar, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(s_splashBar, UI_RAD_SM, LV_PART_INDICATOR);

  // ==================== 2. Live 3-Zone Shell ====================
  s_liveRoot = lv_obj_create(scr);
  lv_obj_remove_style_all(s_liveRoot);
  lv_obj_set_size(s_liveRoot, UI_SCREEN_W, UI_SCREEN_H);
  lv_obj_set_style_bg_color(s_liveRoot, lv_color_hex(UI_COL_CANVAS), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s_liveRoot, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_scrollable(s_liveRoot, false);
  lv_obj_set_hidden(s_liveRoot, true);

  uiTopBarCreate(s_topBar, s_liveRoot, onBreadcrumbBack, nullptr);

  // ---- Modal 1: OTA Progress ----
  s_otaVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_otaVp, 144);
    UiStatusBadge b;
    uiStatusBadgeCreate(b, c, UiBadgeTone::BRAND, LV_SYMBOL_DOWNLOAD, "FIRMWARE UPDATE");
    s_otaTitleLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_otaTitleLbl, UI_FONT_TITLE, LV_PART_MAIN);
    lv_label_set_text(s_otaTitleLbl, "Installing update...");

    s_otaStageLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_otaStageLbl, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_otaStageLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
    lv_label_set_text(s_otaStageLbl, "Do not unplug power");

    s_otaBar = lv_bar_create(c);
    lv_obj_set_size(s_otaBar, 276, 12);
    lv_bar_set_range(s_otaBar, 0, 100);
    lv_obj_set_style_bg_color(s_otaBar, lv_color_hex(UI_COL_SURFACE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_otaBar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_otaBar, UI_RAD_SM, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_otaBar, lv_color_hex(UI_COL_BRAND), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_otaBar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_otaBar, UI_RAD_SM, LV_PART_INDICATOR);

    s_otaPctLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_otaPctLbl, UI_FONT_HERO, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_otaPctLbl, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_MAIN);
    lv_label_set_text(s_otaPctLbl, "0%");
  }

  // ---- Modal 2: BLE 6-Digit PIN ----
  s_blePinVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_blePinVp, 144);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    UiStatusBadge b;
    uiStatusBadgeCreate(b, c, UiBadgeTone::BRAND, LV_SYMBOL_BLUETOOTH, "BLUETOOTH PAIRING");
    lv_obj_t* t = lv_label_create(c);
    lv_obj_set_style_text_font(t, UI_FONT_TITLE, LV_PART_MAIN);
    lv_label_set_text(t, "Enter this PIN on your device");

    s_blePinCodeLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_blePinCodeLbl, UI_FONT_HERO, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_blePinCodeLbl, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_MAIN);
    lv_label_set_text(s_blePinCodeLbl, "000000");

    lv_obj_t* sub = lv_label_create(c);
    lv_obj_set_style_text_font(sub, UI_FONT_CAPTION, LV_PART_MAIN);
    lv_obj_set_style_text_color(sub, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
    lv_label_set_text(sub, "Connection stays encrypted after pairing");
  }

  // ---- Consent Wizard (Step 1 & Step 2, 88px card + 48px button row) ----
  s_consentVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_consentVp, 88);
    uiStatusBadgeCreate(s_consentBadge, c, UiBadgeTone::NEUTRAL, LV_SYMBOL_EYE_OPEN, "STEP 1 OF 2 · PRIVACY");
    s_consentTitleLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_consentTitleLbl, UI_FONT_TITLE, LV_PART_MAIN);
    lv_label_set_text(s_consentTitleLbl, "Share GPS location?");
    s_consentSubLbl = lv_label_create(c);
    lv_obj_set_width(s_consentSubLbl, 276);
    lv_label_set_long_mode(s_consentSubLbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_consentSubLbl, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_consentSubLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
    lv_label_set_text(s_consentSubLbl, "Climate sensors work either way.");

    lv_obj_t* row = uiCreateFlexRow(s_consentVp, 300, UI_TOUCH_MIN_H, UI_SPACE_SM);
    uiActionBtnCreate(s_consentPrimaryBtn, row, 146, UI_TOUCH_MIN_H, LV_SYMBOL_OK " Allow GPS", true, onConsentPrimary);
    uiActionBtnCreate(s_consentSecondaryBtn, row, 146, UI_TOUCH_MIN_H, "Sensors Only", false, onConsentSecondary);
  }

  // ---- Tab 0: Climate (Hero + All-Sensors Sub-screen + Sensor Error Card) ----
  s_envHeroVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_envHeroVp, 88);
    lv_obj_set_clickable(c, true);
    lv_obj_add_event_cb(c, onEnvNext, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* badgeRow = uiCreateFlexRow(c, 278, 20, 4);
    uiStatusBadgeCreate(s_envStepBadge, badgeRow, UiBadgeTone::NEUTRAL, "", "1 / 4 · TEMPERATURE");
    uiStatusBadgeCreate(s_envStateBadge, badgeRow, UiBadgeTone::BRAND, LV_SYMBOL_OK, "Live");

    s_envValueLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_envValueLbl, UI_FONT_HERO, LV_PART_MAIN);
    lv_label_set_text(s_envValueLbl, "--.- °C");

    s_envSubLbl = lv_label_create(c);
    lv_obj_set_width(s_envSubLbl, 276);
    lv_label_set_long_mode(s_envSubLbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_envSubLbl, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_envSubLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
    lv_label_set_text(s_envSubLbl, "Indoor climate reading");

    lv_obj_t* row = uiCreateFlexRow(s_envHeroVp, 300, UI_TOUCH_MIN_H, UI_SPACE_SM);
    UiActionBtn prevBtn, allBtn, nextBtn;
    uiActionBtnCreate(prevBtn, row, 64, UI_TOUCH_MIN_H, LV_SYMBOL_LEFT, false, onEnvPrev);
    uiActionBtnCreate(allBtn, row, 156, UI_TOUCH_MIN_H, LV_SYMBOL_LIST " All 4", false, onEnvOpenList);
    uiActionBtnCreate(nextBtn, row, 64, UI_TOUCH_MIN_H, LV_SYMBOL_RIGHT, true, onEnvNext);
  }

  s_envErrorVp = uiCreateScrollViewport(s_liveRoot);
  uiErrorCardCreate(s_envErrorCard, s_envErrorVp, onEnvRetrySensor, onBreadcrumbBack, nullptr);

  s_envListVp = uiCreateScrollViewport(s_liveRoot);
  {
    static const char* kMetricNames[4] = {"Temperature", "Humidity", "Pressure", "Air Quality"};
    for (int i = 0; i < 4; ++i) {
      lv_obj_t* item = lv_button_create(s_envListVp);
      lv_obj_remove_style_all(item);
      lv_obj_add_style(item, &st.btnSecondary, LV_PART_MAIN);
      lv_obj_add_style(item, &st.btnSecondaryPressed, LV_STATE_PRESSED);
      lv_obj_set_size(item, 300, UI_TOUCH_MIN_H);
      lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(item, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_scrollable(item, false);
      lv_obj_add_event_cb(item, onEnvSelectMetricRow, LV_EVENT_CLICKED,
                          reinterpret_cast<void*>(static_cast<uintptr_t>(i)));

      lv_obj_t* kLbl = lv_label_create(item);
      lv_obj_set_style_text_color(kLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
      lv_label_set_text(kLbl, kMetricNames[i]);

      s_envRowVals[i] = lv_label_create(item);
      lv_obj_set_style_text_font(s_envRowVals[i], UI_FONT_MONO_SM, LV_PART_MAIN);
      lv_obj_set_style_text_color(s_envRowVals[i], lv_color_hex(UI_COL_INK), LV_PART_MAIN);
      lv_label_set_text(s_envRowVals[i], "--");
    }
  }

  // ---- Tab 1: Ride (Summary + Active Recording + Clock Error + Coordinates) ----
  s_rideMainVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_rideMainVp, 88);
    uiStatusBadgeCreate(s_rideStateBadge, c, UiBadgeTone::NEUTRAL, LV_SYMBOL_GPS, "SEARCHING SKY");
    s_rideHeadLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_rideHeadLbl, UI_FONT_TITLE, LV_PART_MAIN);
    lv_label_set_text(s_rideHeadLbl, "Waiting for GPS fix");
    s_rideSubLbl = lv_label_create(c);
    lv_obj_set_width(s_rideSubLbl, 276);
    lv_label_set_long_mode(s_rideSubLbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_rideSubLbl, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_rideSubLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
    lv_label_set_text(s_rideSubLbl, "0 satellites · 0 rides queued");

    lv_obj_t* row = uiCreateFlexRow(s_rideMainVp, 300, UI_TOUCH_MIN_H, UI_SPACE_SM);
    uiActionBtnCreate(s_rideStartBtn, row, 184, UI_TOUCH_MIN_H, LV_SYMBOL_PLAY " Record Ride", true, onRideStart);
    uiActionBtnCreate(s_rideDetailsBtn, row, 108, UI_TOUCH_MIN_H, "Coords " LV_SYMBOL_RIGHT, false, onRideOpenDetails);
  }

  s_rideRecVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_rideRecVp, 88);
    uiStatusBadgeCreate(s_rideRecBadge, c, UiBadgeTone::BRAND, LV_SYMBOL_PLAY, "RECORDING RIDE");
    s_rideTimerLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_rideTimerLbl, UI_FONT_HERO, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_rideTimerLbl, lv_color_hex(UI_COL_BRAND_ON_LIGHT), LV_PART_MAIN);
    lv_label_set_text(s_rideTimerLbl, "00:00");
    s_rideMetaLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_rideMetaLbl, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_rideMetaLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
    lv_label_set_text(s_rideMetaLbl, "0 points logged");

    uiActionBtnCreate(s_rideStopBtn, s_rideRecVp, 300, UI_TOUCH_MIN_H, LV_SYMBOL_STOP " Finish Ride", true, onRideRequestStop);
  }

  s_rideErrorVp = uiCreateScrollViewport(s_liveRoot);
  uiErrorCardCreate(s_rideErrorCard, s_rideErrorVp, onRideStart, onBreadcrumbBack, nullptr);

  s_rideCoordVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = uiCreateCard(s_rideCoordVp, 300, LV_SIZE_CONTENT, true);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 8, LV_PART_MAIN);
    s_rideCoordL1 = lv_label_create(c);
    s_rideCoordL2 = lv_label_create(c);
    s_rideCoordL3 = lv_label_create(c);
    lv_obj_set_style_text_font(s_rideCoordL1, UI_FONT_MONO_SM, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_rideCoordL2, UI_FONT_MONO_SM, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_rideCoordL3, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
  }

  // ---- Tab 2: Connect (Scrollable 48px Menu + QR/Hotspot + Bluetooth) ----
  s_linkMenuVp = uiCreateScrollViewport(s_liveRoot);
  {
    UiActionBtn b1, b2, b3;
    uiActionBtnCreate(b1, s_linkMenuVp, 300, UI_TOUCH_MIN_H, LV_SYMBOL_HOME "  Phone QR Sign-In",
                      true, onLinkSelectChoice, reinterpret_cast<void*>(1));
    uiActionBtnCreate(b2, s_linkMenuVp, 300, UI_TOUCH_MIN_H, LV_SYMBOL_BLUETOOTH "  Bluetooth Direct Pair",
                      false, onLinkSelectChoice, reinterpret_cast<void*>(3));
    uiActionBtnCreate(b3, s_linkMenuVp, 300, UI_TOUCH_MIN_H, LV_SYMBOL_WIFI "  Wi-Fi Hotspot Setup",
                      false, onLinkSelectChoice, reinterpret_cast<void*>(2));
  }

  s_linkQrVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* split = uiCreateFlexRow(s_linkQrVp, 300, 142, UI_SPACE_MD);

    lv_obj_t* qrBox = uiCreateCard(split, 134, 134, false);
    lv_obj_set_style_pad_all(qrBox, 6, LV_PART_MAIN);
    s_linkQrObj = lv_qrcode_create(qrBox);
    lv_qrcode_set_size(s_linkQrObj, 118);
    lv_qrcode_set_dark_color(s_linkQrObj, lv_color_hex(UI_COL_INK));
    lv_qrcode_set_light_color(s_linkQrObj, lv_color_hex(UI_COL_WHITE));
    lv_obj_center(s_linkQrObj);

    lv_obj_t* rightCol = lv_obj_create(split);
    lv_obj_remove_style_all(rightCol);
    lv_obj_set_size(rightCol, 156, 138);
    lv_obj_set_flex_flow(rightCol, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(rightCol, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(rightCol, false);

    uiStatusBadgeCreate(s_linkQrBadge, rightCol, UiBadgeTone::NEUTRAL, LV_SYMBOL_WIFI, "SCAN CAMERA");
    s_linkQrL1 = lv_label_create(rightCol);
    lv_obj_set_width(s_linkQrL1, 154);
    lv_label_set_long_mode(s_linkQrL1, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_linkQrL1, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_linkQrL1, lv_color_hex(UI_COL_INK), LV_PART_MAIN);

    s_linkQrL2 = lv_label_create(rightCol);
    lv_obj_set_width(s_linkQrL2, 154);
    lv_label_set_long_mode(s_linkQrL2, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_linkQrL2, UI_FONT_CAPTION, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_linkQrL2, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);

    uiActionBtnCreate(s_linkApBtn, rightCol, 154, UI_TOUCH_MIN_H, LV_SYMBOL_WIFI " Start AP",
                      true, onLinkToggleHotspot, &s_cachedApStateForBtn);
  }

  s_linkBleVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_linkBleVp, 88);
    uiStatusBadgeCreate(s_linkBleBadge, c, UiBadgeTone::NEUTRAL, LV_SYMBOL_BLUETOOTH, "IDLE");
    s_linkBleTitleLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_linkBleTitleLbl, UI_FONT_TITLE, LV_PART_MAIN);
    lv_label_set_text(s_linkBleTitleLbl, "Bluetooth Direct Link");
    s_linkBleSubLbl = lv_label_create(c);
    lv_obj_set_width(s_linkBleSubLbl, 276);
    lv_label_set_long_mode(s_linkBleSubLbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_linkBleSubLbl, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_linkBleSubLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);

    uiActionBtnCreate(s_linkBleBtn, s_linkBleVp, 300, UI_TOUCH_MIN_H,
                      LV_SYMBOL_BLUETOOTH " Pair via Bluetooth", true, onLinkToggleBle);
  }

  // ---- Tab 3: System (Summary + Advanced Diagnostics Sub-screen) ----
  s_sysMainVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = makeHeroCard(s_sysMainVp, 88);
    uiStatusBadgeCreate(s_sysStateBadge, c, UiBadgeTone::NEUTRAL, LV_SYMBOL_SD_CARD, "READY");
    s_sysHeadLbl = lv_label_create(c);
    lv_obj_set_style_text_font(s_sysHeadLbl, UI_FONT_TITLE, LV_PART_MAIN);
    s_sysSubLbl = lv_label_create(c);
    lv_obj_set_width(s_sysSubLbl, 276);
    lv_label_set_long_mode(s_sysSubLbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_sysSubLbl, UI_FONT_BODY, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sysSubLbl, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);

    lv_obj_t* row = uiCreateFlexRow(s_sysMainVp, 300, UI_TOUCH_MIN_H, UI_SPACE_SM);
    uiActionBtnCreate(s_sysSyncBtn, row, 146, UI_TOUCH_MIN_H, LV_SYMBOL_UPLOAD " Sync Rides", true, onSysSyncRides);
    uiActionBtnCreate(s_sysAdvBtn, row, 146, UI_TOUCH_MIN_H, LV_SYMBOL_SETTINGS " Advanced", false, onSysOpenAdv);
  }

  s_sysAdvVp = uiCreateScrollViewport(s_liveRoot);
  {
    lv_obj_t* c = uiCreateCard(s_sysAdvVp, 300, LV_SIZE_CONTENT, true);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 6, LV_PART_MAIN);
    s_sysDiagL1 = lv_label_create(c);
    s_sysDiagL2 = lv_label_create(c);
    s_sysDiagL3 = lv_label_create(c);
    s_sysDiagL4 = lv_label_create(c);
    lv_obj_set_style_text_font(s_sysDiagL1, UI_FONT_MONO_SM, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_sysDiagL2, UI_FONT_MONO_SM, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_sysDiagL3, UI_FONT_MONO_SM, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_sysDiagL4, UI_FONT_MONO_SM, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sysDiagL3, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sysDiagL4, lv_color_hex(UI_COL_MUTED), LV_PART_MAIN);

    UiActionBtn privBtn;
    uiActionBtnCreate(privBtn, s_sysAdvVp, 300, UI_TOUCH_MIN_H,
                      LV_SYMBOL_EYE_OPEN " Change GPS Privacy", false, onSysEditPrivacy);
  }

  // ---- Zone 3: Persistent 48px Bottom Navigation Bar (Topmost in s_liveRoot) ----
  s_navBar = lv_obj_create(s_liveRoot);
  lv_obj_remove_style_all(s_navBar);
  lv_obj_add_style(s_navBar, &st.navBar, LV_PART_MAIN);
  lv_obj_set_pos(s_navBar, 0, UI_NAV_BAR_Y);
  lv_obj_set_size(s_navBar, UI_SCREEN_W, UI_NAV_BAR_H);
  lv_obj_set_scrollable(s_navBar, false);

  static const char* kTabCaptions[UI_TAB_COUNT] = {
      LV_SYMBOL_HOME "\nClimate",
      LV_SYMBOL_GPS "\nRide",
      LV_SYMBOL_WIFI "\nConnect",
      LV_SYMBOL_SETTINGS "\nSystem",
  };

  for (uint8_t i = 0; i < UI_TAB_COUNT; ++i) {
    lv_obj_t* b = lv_button_create(s_navBar);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, &st.navTab, LV_PART_MAIN);
    lv_obj_add_style(b, &st.navTabActive, LV_STATE_CHECKED);
    lv_obj_add_style(b, &st.navTabPressed, LV_STATE_PRESSED);
    lv_obj_set_pos(b, i * 80 + 2, 3);
    lv_obj_set_size(b, 76, UI_NAV_BAR_H - 6);
    lv_obj_set_ext_click_area(b, 4);
    lv_obj_set_scrollable(b, false);
    lv_obj_add_event_cb(b, onNavTabEvent, LV_EVENT_PRESSED, reinterpret_cast<void*>(static_cast<uintptr_t>(i)));
    lv_obj_add_event_cb(b, onNavTabEvent, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<uintptr_t>(i)));

    lv_obj_t* lbl = lv_label_create(b);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_line_space(lbl, 1, LV_PART_MAIN);
    lv_label_set_text(lbl, kTabCaptions[i]);
    lv_obj_center(lbl);
    s_navTabs[i] = b;
  }

  // ---- Topmost Layer: Undo / Confirmation Toast ----
  uiUndoToastCreate(s_toast, lv_layer_top());
}

// ---------------- Per-Frame ViewModel Binding ----------------

void bindTopBarRoot(const UiViewModel& vm) {
  const char* linkStr = vm.apActive ? (LV_SYMBOL_WIFI " Hotspot")
                      : vm.mqttConnected ? (LV_SYMBOL_OK " Online")
                      : (vm.wifiConnected && vm.httpHealthy) ? (LV_SYMBOL_WIFI " Online")
                      : vm.bleConnected ? (LV_SYMBOL_BLUETOOTH " Paired")
                      : vm.bleAdvertising ? (LV_SYMBOL_BLUETOOTH " Ready")
                                          : (LV_SYMBOL_WARNING " Offline");

  const char* gpsStr = (vm.gpsConsent == 2) ? (LV_SYMBOL_EYE_CLOSE " Off")
                     : vm.gpsFix ? (LV_SYMBOL_GPS " Fix")
                     : vm.gpsHasData ? (LV_SYMBOL_GPS " Wait")
                                     : (LV_SYMBOL_WARNING " NoGPS");

  char qBuf[16];
  if (vm.rideActive) {
    std::snprintf(qBuf, sizeof(qBuf), vm.rideRows > 999 ? "REC+" : "R:%u",
                  static_cast<unsigned>(vm.rideRows));
  } else {
    std::snprintf(qBuf, sizeof(qBuf), "Q:%u", static_cast<unsigned>(vm.bufferedSamples));
  }

  uiTopBarSetRootStatus(s_topBar, linkStr, gpsStr, vm.utcHhMm, qBuf);
}

void bindClimateTab(const UiViewModel& vm) {
  if (s_envListOpen) {
    uiTopBarSetBreadcrumb(s_topBar, "Climate / All Sensors");
    showOnlyViewport(s_envListVp);

    char b0[24], b1[24], b2[24], b3[24];
    std::snprintf(b0, sizeof(b0), vm.tempValid ? "%.1f °C" : "--.- °C", vm.tempC);
    std::snprintf(b1, sizeof(b1), vm.humValid ? "%.1f %%" : "--.- %%", vm.humidity);
    std::snprintf(b2, sizeof(b2), vm.presValid ? "%.1f hPa" : "---- hPa", vm.pressureHpa);
    if (vm.aqiValid) std::snprintf(b3, sizeof(b3), "%d AQI", vm.aqi);
    else std::snprintf(b3, sizeof(b3), "-- AQI");

    uiSetLabelIfChanged(s_envRowVals[0], b0);
    uiSetLabelIfChanged(s_envRowVals[1], b1);
    uiSetLabelIfChanged(s_envRowVals[2], b2);
    uiSetLabelIfChanged(s_envRowVals[3], b3);
    return;
  }

  if (!vm.sensorDetected && !s_envSensorDismissed && vm.nowMs > 3000) {
    uiTopBarSetBreadcrumb(s_topBar, "Climate / Sensor Check");
    showOnlyViewport(s_envErrorVp);
    uiErrorCardBind(s_envErrorCard, "SENSOR OFFLINE", "No climate sensor found",
                    "Check the 4-pin CN1 sensor cable or continue in GPS-only mode.",
                    LV_SYMBOL_REFRESH " Dismiss", false);
    return;
  }

  bindTopBarRoot(vm);
  showOnlyViewport(s_envHeroVp);

  static const char* kTitles[4] = {"TEMPERATURE", "HUMIDITY", "PRESSURE", "AIR QUALITY"};
  char stepTxt[36];
  std::snprintf(stepTxt, sizeof(stepTxt), "%u / 4 · %s",
                static_cast<unsigned>((s_envStep % 4) + 1), kTitles[s_envStep % 4]);
  uiStatusBadgeUpdate(s_envStepBadge, UiBadgeTone::NEUTRAL, "", stepTxt);

  char valBuf[32] = "";
  char subBuf[64] = "";
  UiBadgeTone stateTone = UiBadgeTone::BRAND;
  const char* stateIcon = LV_SYMBOL_OK;
  const char* stateTxt = "Ready";

  switch (s_envStep % 4) {
    case 0:
      std::snprintf(valBuf, sizeof(valBuf), vm.tempValid ? "%.1f °C" : "--.- °C", vm.tempC);
      std::snprintf(subBuf, sizeof(subBuf), "Sensor: %s", vm.sensorName);
      if (!vm.tempValid) { stateTone = UiBadgeTone::NEUTRAL; stateIcon = LV_SYMBOL_REFRESH; stateTxt = "Waiting"; }
      break;
    case 1:
      std::snprintf(valBuf, sizeof(valBuf), vm.humValid ? "%.1f %%" : "--.- %%", vm.humidity);
      if (!vm.humValid) {
        std::snprintf(subBuf, sizeof(subBuf), "Waiting for humidity reading");
        stateTone = UiBadgeTone::NEUTRAL; stateIcon = LV_SYMBOL_REFRESH; stateTxt = "Waiting";
      } else if (vm.humidity >= 35.0f && vm.humidity <= 60.0f) {
        std::snprintf(subBuf, sizeof(subBuf), "Comfortable indoor range (35-60%%)");
        stateTxt = "Comfort";
      } else {
        std::snprintf(subBuf, sizeof(subBuf), "Outside ideal 35-60%% comfort band");
        stateTone = UiBadgeTone::ALERT; stateIcon = LV_SYMBOL_WARNING; stateTxt = "Dry/Humid";
      }
      break;
    case 2:
      std::snprintf(valBuf, sizeof(valBuf), vm.presValid ? "%.1f hPa" : "----.- hPa", vm.pressureHpa);
      if (vm.baroAltValid) {
        std::snprintf(subBuf, sizeof(subBuf), "Estimated altitude: %.0f m", vm.baroAltM);
      } else {
        std::snprintf(subBuf, sizeof(subBuf), "Barometric station pressure");
      }
      if (!vm.presValid) { stateTone = UiBadgeTone::NEUTRAL; stateIcon = LV_SYMBOL_REFRESH; stateTxt = "Waiting"; }
      break;
    default:
      if (vm.aqiValid) {
        std::snprintf(valBuf, sizeof(valBuf), "%d AQI", vm.aqi);
      } else {
        std::snprintf(valBuf, sizeof(valBuf), "-- AQI");
      }
      stateTxt = aqiPlainRating(vm.aqiValid, vm.aqi, stateTone, stateIcon);
      std::snprintf(subBuf, sizeof(subBuf), "Indoor air quality index (0-500)");
      break;
  }

  uiStatusBadgeUpdate(s_envStateBadge, stateTone, stateIcon, stateTxt);
  uiSetLabelIfChanged(s_envValueLbl, valBuf);
  uiSetLabelIfChanged(s_envSubLbl, subBuf);
}

void bindRideTab(const UiViewModel& vm) {
  if (vm.gpsConsent == 0 || s_consentEditOpen) {
    if (s_consentStep > 0 || s_consentEditOpen) {
      uiTopBarSetBreadcrumb(s_topBar, s_consentStep == 0 ? "Ride / GPS Privacy" : "Ride / GPS Accuracy");
    } else {
      bindTopBarRoot(vm);
    }
    showOnlyViewport(s_consentVp);
    if (s_consentStep == 0) {
      uiStatusBadgeUpdate(s_consentBadge, UiBadgeTone::NEUTRAL, LV_SYMBOL_EYE_OPEN, "STEP 1 OF 2 · PRIVACY");
      uiSetLabelIfChanged(s_consentTitleLbl, "Share GPS location?");
      uiSetLabelIfChanged(s_consentSubLbl, "Climate sensors work either way.");
      uiActionBtnSetText(s_consentPrimaryBtn, LV_SYMBOL_OK " Allow GPS");
      uiActionBtnSetText(s_consentSecondaryBtn, "Sensors Only");
    } else {
      uiStatusBadgeUpdate(s_consentBadge, UiBadgeTone::BRAND, LV_SYMBOL_GPS, "STEP 2 OF 2 · ACCURACY");
      uiSetLabelIfChanged(s_consentTitleLbl, "Choose coordinate precision");
      uiSetLabelIfChanged(s_consentSubLbl, "Offset shifts ~500m to protect home.");
      uiActionBtnSetText(s_consentPrimaryBtn, "Exact GPS");
      uiActionBtnSetText(s_consentSecondaryBtn, "~500m Offset");
    }
    return;
  }

  if (s_rideErrorOpen) {
    uiTopBarSetBreadcrumb(s_topBar, "Ride / Clock Sync Needed");
    showOnlyViewport(s_rideErrorVp);
    uiErrorCardBind(s_rideErrorCard, "CLOCK NOT READY", "Time sync needed first",
                    "Connect Wi-Fi or step outdoors for GPS satellite time before recording.",
                    LV_SYMBOL_REFRESH " Retry", true);
    return;
  }

  if (vm.rideActive && !s_rideStopUndoPending) {
    bindTopBarRoot(vm);
    showOnlyViewport(s_rideRecVp);
    char tBuf[24];
    std::snprintf(tBuf, sizeof(tBuf), "%02lu:%02lu",
                  static_cast<unsigned long>(vm.rideElapsedSec / 60),
                  static_cast<unsigned long>(vm.rideElapsedSec % 60));
    char mBuf[56];
    std::snprintf(mBuf, sizeof(mBuf), "%lu samples · Saving to %s",
                  static_cast<unsigned long>(vm.rideRows), vm.storageName);
    uiSetLabelIfChanged(s_rideTimerLbl, tBuf);
    uiSetLabelIfChanged(s_rideMetaLbl, mBuf);
    return;
  }

  if (s_rideDetailsOpen) {
    uiTopBarSetBreadcrumb(s_topBar, "Ride / Live Coordinates");
    showOnlyViewport(s_rideCoordVp);
    char l1[56] = "", l2[56] = "", l3[56] = "";
    if (vm.gpsConsent != 1) {
      std::snprintf(l1, sizeof(l1), "GPS disabled (Sensors-Only mode)");
      std::snprintf(l2, sizeof(l2), "Change anytime in System > Advanced");
    } else if (vm.gpsFix && vm.latLonValid) {
      std::snprintf(l1, sizeof(l1), "Lat %.4f   Lon %.4f", vm.lat, vm.lon);
      std::snprintf(l2, sizeof(l2), "Alt %.0f m   Speed %.1f km/h",
                    vm.altValid ? vm.altM : 0.0f, vm.speedValid ? vm.speedKmh : 0.0f);
      std::snprintf(l3, sizeof(l3), "%u satellites · HDOP %.1f%s",
                    vm.gpsSats, vm.hdopValid ? vm.hdop : 0.0f,
                    vm.gpsOffsetEnabled ? " · ~500m offset" : "");
    } else {
      std::snprintf(l1, sizeof(l1), "Searching sky (%u satellites visible)", vm.gpsSats);
      std::snprintf(l2, sizeof(l2), "Move outdoors for a clear sky view.");
    }
    uiSetLabelIfChanged(s_rideCoordL1, l1);
    uiSetLabelIfChanged(s_rideCoordL2, l2);
    uiSetLabelIfChanged(s_rideCoordL3, l3);
    return;
  }

  bindTopBarRoot(vm);
  showOnlyViewport(s_rideMainVp);
  char sub[64];
  if (vm.gpsConsent != 1) {
    uiStatusBadgeUpdate(s_rideStateBadge, UiBadgeTone::NEUTRAL, LV_SYMBOL_EYE_CLOSE, "SENSORS ONLY");
    uiSetLabelIfChanged(s_rideHeadLbl, "Climate-only ride logging");
    std::snprintf(sub, sizeof(sub), "Location hidden · %u rides queued", static_cast<unsigned>(vm.pendingRides));
  } else if (vm.gpsFix) {
    uiStatusBadgeUpdate(s_rideStateBadge, UiBadgeTone::BRAND, LV_SYMBOL_OK, "GPS LOCKED");
    uiSetLabelIfChanged(s_rideHeadLbl, "Ready to record route");
    std::snprintf(sub, sizeof(sub), "%u sats (%s) · %u queued",
                  vm.gpsSats, vm.gpsOffsetEnabled ? "~500m offset" : "exact",
                  static_cast<unsigned>(vm.pendingRides));
  } else {
    uiStatusBadgeUpdate(s_rideStateBadge, UiBadgeTone::NEUTRAL, LV_SYMBOL_REFRESH, "SEARCHING SKY");
    uiSetLabelIfChanged(s_rideHeadLbl, "Acquiring GPS satellites...");
    std::snprintf(sub, sizeof(sub), "%u sats seen · %u rides queued",
                  vm.gpsSats, static_cast<unsigned>(vm.pendingRides));
  }
  uiSetLabelIfChanged(s_rideSubLbl, sub);
}

void bindConnectTab(const UiViewModel& vm) {
  if (vm.apActive && s_linkSub == 0 && !vm.hasWifiCreds) {
    s_linkSub = 2;
  }

  if (s_linkSub == 0) {
    bindTopBarRoot(vm);
    showOnlyViewport(s_linkMenuVp);
    return;
  }

  if (s_linkSub == 3) {
    uiTopBarSetBreadcrumb(s_topBar, "Connect / Bluetooth");
    showOnlyViewport(s_linkBleVp);
    bool active = vm.bleConnected || vm.bleAdvertising;
    bool busy = (s_bleBusyUntilMs != 0 && static_cast<int32_t>(s_bleBusyUntilMs - vm.nowMs) > 0);
    if (!busy) s_bleBusyUntilMs = 0;

    if (vm.bleConnected) {
      uiStatusBadgeUpdate(s_linkBleBadge, UiBadgeTone::BRAND, LV_SYMBOL_OK, "CONNECTED");
      uiSetLabelIfChanged(s_linkBleTitleLbl, "Paired with Web Dashboard");
    } else if (vm.bleAdvertising) {
      uiStatusBadgeUpdate(s_linkBleBadge, UiBadgeTone::BRAND, LV_SYMBOL_BLUETOOTH, "VISIBLE (5 MIN)");
      uiSetLabelIfChanged(s_linkBleTitleLbl, "Ready to pair in browser");
    } else {
      uiStatusBadgeUpdate(s_linkBleBadge, UiBadgeTone::NEUTRAL, LV_SYMBOL_BLUETOOTH, "STANDBY");
      uiSetLabelIfChanged(s_linkBleTitleLbl, "Bluetooth radio is off");
    }
    char sub[64];
    std::snprintf(sub, sizeof(sub), "Name: WSB-CYD-%s", vm.deviceId);
    uiSetLabelIfChanged(s_linkBleSubLbl, sub);

    uiActionBtnSetRole(s_linkBleBtn, !active);
    uiActionBtnSetBusy(s_linkBleBtn, busy,
                       busy ? "Switching..."
                            : (active ? (LV_SYMBOL_CLOSE " Turn Bluetooth Off")
                                      : (LV_SYMBOL_BLUETOOTH " Start Bluetooth Pairing")));
    return;
  }

  bool isAp = (s_linkSub == 2);
  uiTopBarSetBreadcrumb(s_topBar, isAp ? "Connect / Wi-Fi Hotspot" : "Connect / Phone QR");
  showOnlyViewport(s_linkQrVp);

  char qrPayload[196];
  if (isAp) {
    std::snprintf(qrPayload, sizeof(qrPayload), "WIFI:T:WPA;S:%s;P:%s;;", vm.apSsid, vm.apPass);
  } else if (vm.pairUrl[0] != '\0') {
    std::snprintf(qrPayload, sizeof(qrPayload), "%s", vm.pairUrl);
  } else {
    std::snprintf(qrPayload, sizeof(qrPayload), "https://wsbtelemetry.pl/?device=%s", vm.deviceId);
  }

  if (std::strcmp(qrPayload, s_lastQrPayload) != 0) {
    std::snprintf(s_lastQrPayload, sizeof(s_lastQrPayload), "%s", qrPayload);
    lv_qrcode_update(s_linkQrObj, qrPayload, std::strlen(qrPayload));
  }

  if (isAp) {
    s_cachedApStateForBtn = vm.apActive;
    bool busy = (s_apBusyUntilMs != 0 && static_cast<int32_t>(s_apBusyUntilMs - vm.nowMs) > 0);
    if (!busy) s_apBusyUntilMs = 0;

    uiStatusBadgeUpdate(s_linkQrBadge, vm.apActive ? UiBadgeTone::BRAND : UiBadgeTone::NEUTRAL,
                        LV_SYMBOL_WIFI, vm.apActive ? "AP ACTIVE" : "AP STANDBY");
    uiSetLabelIfChanged(s_linkQrL1, vm.apSsid);
    char pLine[64];
    std::snprintf(pLine, sizeof(pLine), "Pass: %s · 192.168.4.1", vm.apPass);
    uiSetLabelIfChanged(s_linkQrL2, pLine);
    uiSetVisible(s_linkApBtn.btn, true);
    uiActionBtnSetRole(s_linkApBtn, !vm.apActive);
    uiActionBtnSetBusy(s_linkApBtn, busy,
                       busy ? "Switching..."
                            : (vm.apActive ? "Stop Hotspot" : "Start Hotspot"));
  } else {
    uiStatusBadgeUpdate(s_linkQrBadge, UiBadgeTone::BRAND, LV_SYMBOL_HOME, "PHONE SIGN-IN");
    char cLine[40];
    std::snprintf(cLine, sizeof(cLine), "Code: %s", vm.claimCode[0] ? vm.claimCode : "syncing...");
    uiSetLabelIfChanged(s_linkQrL1, cLine);
    uiSetLabelIfChanged(s_linkQrL2, vm.wifiConnected ? vm.ip : "Scan with phone camera");
    uiSetVisible(s_linkApBtn.btn, false);
  }
}

void bindSystemTab(const UiViewModel& vm) {
  if (s_sysAdvOpen) {
    uiTopBarSetBreadcrumb(s_topBar, "System / Diagnostics");
    showOnlyViewport(s_sysAdvVp);

    char l1[56], l2[56], l3[56], l4[56];
    std::snprintf(l1, sizeof(l1), "Uptime %02lu:%02lu:%02lu · Config v%u",
                  static_cast<unsigned long>(vm.uptimeSec / 3600),
                  static_cast<unsigned long>((vm.uptimeSec % 3600) / 60),
                  static_cast<unsigned long>(vm.uptimeSec % 60),
                  vm.cfgVersion);
    std::snprintf(l2, sizeof(l2), "Free RAM %lu KB · Buffer %u",
                  static_cast<unsigned long>(vm.freeHeapKb),
                  static_cast<unsigned>(vm.bufferedSamples));
    std::snprintf(l3, sizeof(l3), "MQTT: %lu sent / %lu errors",
                  static_cast<unsigned long>(vm.mqttSent),
                  static_cast<unsigned long>(vm.mqttFailed));
    std::snprintf(l4, sizeof(l4), "HTTP: %lu sent / %lu errors",
                  static_cast<unsigned long>(vm.httpSent),
                  static_cast<unsigned long>(vm.httpFailed));
    uiSetLabelIfChanged(s_sysDiagL1, l1);
    uiSetLabelIfChanged(s_sysDiagL2, l2);
    uiSetLabelIfChanged(s_sysDiagL3, l3);
    uiSetLabelIfChanged(s_sysDiagL4, l4);
    return;
  }

  bindTopBarRoot(vm);
  showOnlyViewport(s_sysMainVp);

  if (vm.mqttConnected || (vm.wifiConnected && vm.httpHealthy)) {
    uiStatusBadgeUpdate(s_sysStateBadge, UiBadgeTone::BRAND, LV_SYMBOL_OK, "CLOUD SYNCED");
  } else {
    uiStatusBadgeUpdate(s_sysStateBadge, UiBadgeTone::ALERT, LV_SYMBOL_WARNING, "OFFLINE BUFFERING");
  }

  char head[64], sub[64];
  std::snprintf(head, sizeof(head), "%s · FW v%s", vm.deviceId, vm.fwVersion);
  std::snprintf(sub, sizeof(sub), "%s storage · %u rides waiting",
                vm.storageName, static_cast<unsigned>(vm.pendingRides));
  uiSetLabelIfChanged(s_sysHeadLbl, head);
  uiSetLabelIfChanged(s_sysSubLbl, sub);

  bool syncBusy = (s_syncBusyUntilMs != 0 && static_cast<int32_t>(s_syncBusyUntilMs - vm.nowMs) > 0);
  if (!syncBusy) s_syncBusyUntilMs = 0;
  uiActionBtnSetBusy(s_sysSyncBtn, syncBusy,
                     syncBusy ? "Syncing..." : (LV_SYMBOL_UPLOAD " Sync Rides"));
}

}  // namespace

// ============================================================================
// Public Portable Screen Controller API
// ============================================================================

void uiScreensInit(const UiActions& actions) {
  s_actions = actions;
  buildAllScreens();
}

void uiScreensShowSplash(const char* fwVersion, const char* deviceId) {
  s_splashCount = 0;
  s_liveMode = false;
  uiSetVisible(s_liveRoot, false);
  uiSetVisible(s_splashRoot, true);
  char sub[64];
  std::snprintf(sub, sizeof(sub), "Node %s · v%s",
                deviceId ? deviceId : "cyd-01", fwVersion ? fwVersion : "1.4.0");
  uiSetLabelIfChanged(s_splashSubLbl, sub);
  lv_bar_set_value(s_splashBar, 0, LV_ANIM_OFF);
}

void uiScreensSplashStep(bool ok, const char* text) {
  ++s_splashCount;
  char line[64];
  std::snprintf(line, sizeof(line), "%s %s",
                ok ? LV_SYMBOL_OK : LV_SYMBOL_WARNING, text ? text : "");
  uiSetLabelIfChanged(s_splashStepLbl, line);
  lv_bar_set_value(s_splashBar, s_splashCount > 7 ? 7 : s_splashCount, LV_ANIM_OFF);
}

void uiScreensBeginLive(uint8_t initialTab) {
  s_activeTab = initialTab % UI_TAB_COUNT;
  s_liveMode = true;
  uiSetVisible(s_splashRoot, false);
  uiSetVisible(s_liveRoot, true);
}

void uiScreensSetTab(uint8_t tab) {
  s_activeTab = tab % UI_TAB_COUNT;
  s_consentEditOpen = false;
  s_rideErrorOpen = false;
}

uint8_t uiScreensGetTab() {
  return s_activeTab % UI_TAB_COUNT;
}

void uiScreensRequestRefresh() {
  s_lastQrPayload[0] = '\0';
}

void uiScreensShowToast(const char* iconAndMsg, uint32_t nowMs, uint32_t durationMs) {
  s_lastNowMs = nowMs;
  uiUndoToastShowInfo(s_toast, iconAndMsg, nowMs, durationMs);
}

void uiScreensBind(const UiViewModel& vm) {
  if (!s_liveMode) return;
  s_lastNowMs = vm.nowMs;

  uiUndoToastTick(s_toast, vm.nowMs);

  // Sync active tab checked highlight
  for (uint8_t i = 0; i < UI_TAB_COUNT; ++i) {
    bool sel = (i == s_activeTab);
    bool checked = lv_obj_has_state(s_navTabs[i], LV_STATE_CHECKED);
    if (sel && !checked) lv_obj_add_state(s_navTabs[i], LV_STATE_CHECKED);
    else if (!sel && checked) lv_obj_remove_state(s_navTabs[i], LV_STATE_CHECKED);
  }

  // High-priority full modals (OTA & BLE 6-digit PIN)
  if (vm.otaActive) {
    bindTopBarRoot(vm);
    showOnlyViewport(s_otaVp);
    char t[48], p[16];
    std::snprintf(t, sizeof(t), "Installing v%s", vm.otaVersion[0] ? vm.otaVersion : "OTA");
    std::snprintf(p, sizeof(p), "%u%%", static_cast<unsigned>(vm.otaPct));
    uiSetLabelIfChanged(s_otaTitleLbl, t);
    uiSetLabelIfChanged(s_otaStageLbl, vm.otaStage[0] ? vm.otaStage : "Writing flash...");
    lv_bar_set_value(s_otaBar, vm.otaPct, LV_ANIM_OFF);
    uiSetLabelIfChanged(s_otaPctLbl, p);
    return;
  }

  if (vm.blePasskeyVisible) {
    bindTopBarRoot(vm);
    showOnlyViewport(s_blePinVp);
    char pin[16];
    std::snprintf(pin, sizeof(pin), "%06lu", static_cast<unsigned long>(vm.blePasskey));
    uiSetLabelIfChanged(s_blePinCodeLbl, pin);
    return;
  }

  switch (s_activeTab) {
    case UI_TAB_CLIMATE:
      bindClimateTab(vm);
      break;
    case UI_TAB_RIDE:
      bindRideTab(vm);
      break;
    case UI_TAB_CONNECT:
      bindConnectTab(vm);
      break;
    case UI_TAB_SYSTEM:
      bindSystemTab(vm);
      break;
    default:
      break;
  }
}

#include "platform_controls.hpp"

#include <algorithm>
#include "NXConsoleLog.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace swplatform {
namespace {
bool initialized = false;
bool backlightAvailable = false;
bool appletBacklightAvailable = false;
bool screenOff = false;
bool hasSavedBrightness = false;
float savedBrightness = 0.5f;
bool modelProbed = false;
SwitchModel cachedModel = SwitchModel::Unknown;
}  // namespace

void initialize() {
  if (initialized) return;
  initialized = true;
#ifdef __SWITCH__
  const Result result = lblInitialize();
  backlightAvailable = R_SUCCEEDED(result);
  Result appletResult = 0;
  if (!backlightAvailable) {
    appletResult = appletSetLcdBacklightOffEnabled(false);
    appletBacklightAvailable = R_SUCCEEDED(appletResult);
  }
  nxlog::pushf("Backlight service: %s (0x%x)",
               backlightAvailable
                   ? "lbl ready"
                   : (appletBacklightAvailable ? "applet fallback ready"
                                               : "unavailable"),
               backlightAvailable ? result : appletResult);
#endif
}

void preventSleep(bool enable) {
#ifdef __SWITCH__
  appletSetAutoSleepDisabled(enable);
  appletSetMediaPlaybackState(enable);
#endif
}

SwitchModel getSwitchModel() {
  if (modelProbed) return cachedModel;
  modelProbed = true;
#ifdef __SWITCH__
  SetSysProductModel model = SetSysProductModel_Invalid;
  if (R_SUCCEEDED(setsysGetProductModel(&model))) {
    switch (model) {
      case SetSysProductModel_Aula:
        cachedModel = SwitchModel::Oled;
        break;
      case SetSysProductModel_Hoag:
        cachedModel = SwitchModel::Lite;
        break;
      case SetSysProductModel_Nx:
      case SetSysProductModel_Copper:
      case SetSysProductModel_Iowa:
      case SetSysProductModel_Calcio:
        cachedModel = SwitchModel::Normal;
        break;
      default:
        cachedModel = SwitchModel::Unknown;
        break;
    }
  }
#endif
  return cachedModel;
}

bool isDockedMode() {
#ifdef __SWITCH__
  return appletGetOperationMode() != AppletOperationMode_Handheld;
#else
  return false;
#endif
}

bool setBacklightOff(bool off) {
  initialize();
#ifdef __SWITCH__
  if (off && isDockedMode()) return false;
  if (screenOff == off) return true;
  if (!backlightAvailable && !appletBacklightAvailable) return false;

  const Result result = backlightAvailable
                            ? (off ? lblSwitchBacklightOff(250000000ULL)
                                   : lblSwitchBacklightOn(250000000ULL))
                            : appletSetLcdBacklightOffEnabled(off);
  if (R_FAILED(result)) {
    nxlog::pushf("Backlight %s failed: 0x%x", off ? "off" : "on", result);
    return false;
  }
  screenOff = off;
  nxlog::pushf("Backlight switched %s", screenOff ? "off" : "on");
  return true;
#else
  screenOff = off;
  return false;
#endif
}

bool isBacklightOff() { return screenOff; }

bool toggleScreenOff() {
  return setBacklightOff(!screenOff);
}

bool isScreenOff() { return screenOff; }

void pushDimmedBrightness(float targetBrightness) {
  initialize();
#ifdef __SWITCH__
  if (!backlightAvailable || isDockedMode()) return;
  if (!hasSavedBrightness) {
    float cur = 0.5f;
    if (R_SUCCEEDED(lblGetCurrentBrightnessSetting(&cur))) {
      savedBrightness = std::clamp(cur, 0.0f, 1.0f);
      hasSavedBrightness = true;
    }
  }
  float clampedTarget = std::clamp(targetBrightness, 0.03f, 1.0f);
  float applied = hasSavedBrightness ? std::min(savedBrightness, clampedTarget) : clampedTarget;
  lblSetCurrentBrightnessSetting(applied);
#endif
}

void restoreBrightness() {
#ifdef __SWITCH__
  if (!hasSavedBrightness || !backlightAvailable) return;
  lblSetCurrentBrightnessSetting(savedBrightness);
  hasSavedBrightness = false;
#endif
}

void shutdown() {
  if (!initialized) return;
  restoreBrightness();
#ifdef __SWITCH__
  if (screenOff) {
    if (backlightAvailable) lblSwitchBacklightOn(0);
    else if (appletBacklightAvailable) appletSetLcdBacklightOffEnabled(false);
  }
  appletSetMediaPlaybackState(false);
  if (backlightAvailable) lblExit();
#endif
  screenOff = false;
  backlightAvailable = false;
  appletBacklightAvailable = false;
  initialized = false;
}

}  // namespace swplatform

#pragma once

namespace swplatform {

enum class SwitchModel { Unknown, Normal, Lite, Oled };

void initialize();
void shutdown();
void preventSleep(bool enable);

SwitchModel getSwitchModel();
bool isDockedMode();

bool setBacklightOff(bool off);
bool isBacklightOff();
bool toggleScreenOff();
bool isScreenOff();

void pushDimmedBrightness(float targetBrightness);
void restoreBrightness();

}  // namespace swplatform

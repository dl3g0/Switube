#pragma once

#include <chrono>
#include <cstdint>

namespace brls {
class Activity;
}

namespace switube {

enum class ScreenOffTimeout : int {
  Manual = 0,
  Sec15 = 15,
  Sec30 = 30,
  Min1 = 60,
  Min2 = 120
};

enum class ScreenOffStyle : int {
  AodBlack = 0,
  BacklightOff = 1
};

enum class AodSafetyTimeout : int {
  Off = 0,
  Min5 = 300,
  Min15 = 900,
  Min30 = 1800
};

class ScreenOffManager {
 public:
  static ScreenOffManager& getInstance();

  void init();

  ScreenOffTimeout getTimeout() const { return timeout_; }
  void setTimeout(ScreenOffTimeout timeout);

  ScreenOffStyle getStyle() const { return style_; }
  void setStyle(ScreenOffStyle style);

  AodSafetyTimeout getAodSafetyTimeout() const { return safetyTimeout_; }
  void setAodSafetyTimeout(AodSafetyTimeout timeout);

  bool isKeepAwakeOnLyrics() const { return keepAwakeOnLyrics_; }
  void setKeepAwakeOnLyrics(bool enabled);

  void notifyUserActivity();
  void notifyLyricsVisibleFrame();
  void setIdleInhibited(bool inhibited);
  bool isIdleInhibited() const { return idleInhibited_; }
  void tickIdle();
  void activateNow();
  void onOverlayClosed(brls::Activity* owner = nullptr);
  bool isActive() const { return active_; }

 private:
  ScreenOffManager() = default;
  void loadConfig();
  void saveConfig();

  ScreenOffTimeout timeout_ = ScreenOffTimeout::Manual;
  ScreenOffStyle style_ = ScreenOffStyle::AodBlack;
  AodSafetyTimeout safetyTimeout_ = AodSafetyTimeout::Min15;
  bool active_ = false;
  brls::Activity* activeActivity_ = nullptr;
  bool idleInhibited_ = false;
  bool keepAwakeOnLyrics_ = true;
  bool hasLyricsVisibleFrame_ = false;
  std::chrono::steady_clock::time_point lastLyricsVisibleFrame_{};
  std::chrono::steady_clock::time_point lastActivity_ = std::chrono::steady_clock::now();
};

}  // namespace switube

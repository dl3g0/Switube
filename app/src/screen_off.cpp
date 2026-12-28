#include "screen_off.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <nlohmann/json.hpp>
#include <borealis.hpp>
#include <borealis/core/touch/tap_gesture.hpp>

#ifdef __SWITCH__
#include <switch.h>
#include <sys/stat.h>
#endif

#include "NXConsoleLog.h"
#include "i18n.hpp"
#include "platform_controls.hpp"
#include "ui_helpers.hpp"
#include "yt_engine.hpp"

using json = nlohmann::json;

namespace switube {
namespace {

constexpr const char* kConfigPaths[] = {
    "/config/Switube/screen_settings.json",
    "sdmc:/config/Switube/screen_settings.json",
    "screen_settings.json"
};

struct MacroSlot {
  float left;
  float top;
};

// 6 zonas sin solapamiento entre sí en 1280x720 (tarjeta 480x195)
constexpr std::array<MacroSlot, 6> kMacroSlots = {{
    {400.0f, 260.0f},  // Centro
    {80.0f,  60.0f},   // Arriba izquierda
    {720.0f, 460.0f},  // Abajo derecha
    {720.0f, 60.0f},   // Arriba derecha
    {80.0f,  460.0f},  // Abajo izquierda
    {400.0f, 60.0f},   // Arriba centro
}};

constexpr int64_t kMacroShiftIntervalSec = 40;

class AodTransportIcon : public brls::View {
 public:
  enum class Kind { Prev, PlayPause, Next };

  explicit AodTransportIcon(Kind kind, float size, NVGcolor color)
      : kind_(kind), color_(color) {
    setDimensions(size, size);
    setFocusable(false);
  }

  void setPlaying(bool playing) { isPlaying_ = playing; }

  void draw(NVGcontext* vg, float x, float y, float width, float height,
            brls::Style, brls::FrameContext*) override {
    const float cx = x + width * 0.5f;
    const float cy = y + height * 0.5f;

    nvgSave(vg);
    nvgFillColor(vg, color_);

    if (kind_ == Kind::PlayPause) {
      if (isPlaying_) {
        float bh = height * 0.62f;
        float bw = height * 0.20f;
        float gap = height * 0.18f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, cx - gap * 0.5f - bw, cy - bh * 0.5f, bw, bh, 2.0f);
        nvgRoundedRect(vg, cx + gap * 0.5f, cy - bh * 0.5f, bw, bh, 2.0f);
        nvgFill(vg);
      } else {
        float r = height * 0.36f;
        float nudgeX = r * 0.16f;
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - r * 0.70f + nudgeX, cy - r);
        nvgLineTo(vg, cx + r * 1.05f + nudgeX, cy);
        nvgLineTo(vg, cx - r * 0.70f + nudgeX, cy + r);
        nvgClosePath(vg);
        nvgFill(vg);
      }
    } else if (kind_ == Kind::Prev) {
      float r = height * 0.32f;
      float barW = 3.0f;
      float barH = r * 2.0f;
      float gap = 3.0f;
      nvgBeginPath(vg);
      nvgRoundedRect(vg, cx - r * 0.85f - barW, cy - barH * 0.5f, barW, barH, 1.5f);
      nvgMoveTo(vg, cx + r * 0.85f, cy - r);
      nvgLineTo(vg, cx - r * 0.85f + gap, cy);
      nvgLineTo(vg, cx + r * 0.85f, cy + r);
      nvgClosePath(vg);
      nvgFill(vg);
    } else {
      float r = height * 0.32f;
      float barW = 3.0f;
      float barH = r * 2.0f;
      float gap = 3.0f;
      nvgBeginPath(vg);
      nvgMoveTo(vg, cx - r * 0.85f, cy - r);
      nvgLineTo(vg, cx + r * 0.85f - gap, cy);
      nvgLineTo(vg, cx - r * 0.85f, cy + r);
      nvgClosePath(vg);
      nvgRoundedRect(vg, cx + r * 0.85f, cy - barH * 0.5f, barW, barH, 1.5f);
      nvgFill(vg);
    }

    nvgRestore(vg);
  }

 private:
  Kind kind_;
  NVGcolor color_;
  bool isPlaying_ = false;
};

brls::Box* makeAodIconCircle(float diameter, NVGcolor bg, brls::View* icon,
                             std::function<bool(brls::View*)> action) {
  auto* btn = new brls::Box();
  btn->setFocusable(true);
  btn->setAxis(brls::Axis::ROW);
  btn->setAlignItems(brls::AlignItems::CENTER);
  btn->setJustifyContent(brls::JustifyContent::CENTER);
  btn->setDimensions(diameter, diameter);
  btn->setCornerRadius(diameter * 0.5f);
  btn->setHighlightCornerRadius(diameter * 0.5f);
  btn->setBackgroundColor(bg);
  btn->addGestureRecognizer(new brls::TapGestureRecognizer(btn));
  btn->addView(icon);
  btn->registerClickAction(std::move(action));
  return btn;
}

brls::Box* makeAodPill(const std::string& text,
                       std::function<bool(brls::View*)> action,
                       brls::Label** labelOut = nullptr) {
  auto* btn = new brls::Box();
  btn->setFocusable(true);
  btn->setAxis(brls::Axis::ROW);
  btn->setAlignItems(brls::AlignItems::CENTER);
  btn->setJustifyContent(brls::JustifyContent::CENTER);
  btn->setPadding(8, 16, 8, 16);
  btn->setCornerRadius(14);
  btn->setHighlightCornerRadius(14);
  btn->setBackgroundColor(nvgRGB(16, 16, 20));
  btn->addGestureRecognizer(new brls::TapGestureRecognizer(btn));
  auto* lbl = swui::makeLabel(text, 15, nvgRGB(130, 135, 146), true);
  btn->addView(lbl);
  btn->registerClickAction(std::move(action));
  if (labelOut) *labelOut = lbl;
  return btn;
}

class AodRootBox : public brls::Box {
 public:
  AodRootBox(brls::Activity* ownerActivity, ScreenOffStyle style, AodSafetyTimeout safetyTimeout)
      : ownerActivity_(ownerActivity),
        style_(style),
        safetyTimeout_(safetyTimeout),
        alive_(std::make_shared<std::atomic_bool>(true)) {
    setAxis(brls::Axis::COLUMN);
    setGrow(1.0f);
    setAlignItems(brls::AlignItems::FLEX_START);
    setJustifyContent(brls::JustifyContent::FLEX_START);
    setBackgroundColor(nvgRGB(0, 0, 0));
    setFocusable(true);
    setHideHighlight(true);

    aodCard_ = new brls::Box();
    aodCard_->setAxis(brls::Axis::COLUMN);
    aodCard_->setWidth(480);
    aodCard_->setPadding(16, 20, 16, 20);
    aodCard_->setBackgroundColor(nvgRGB(0, 0, 0));
    aodCard_->setMargins(kMacroSlots[0].top, 0, 0, kMacroSlots[0].left);

    titleLabel_ = swui::makeLabel("", 21, nvgRGB(134, 138, 148), true);
    aodCard_->addView(titleLabel_);

    artistLabel_ = swui::makeLabel("", 15, nvgRGB(92, 97, 108), true);
    artistLabel_->setMarginTop(4);
    aodCard_->addView(artistLabel_);

    timeLabel_ = swui::makeLabel("0:00 / 0:00", 14, nvgRGB(96, 102, 114), true);
    timeLabel_->setMarginTop(10);
    aodCard_->addView(timeLabel_);

    auto* controlsRow = new brls::Box();
    controlsRow->setAxis(brls::Axis::ROW);
    controlsRow->setAlignItems(brls::AlignItems::CENTER);
    controlsRow->setMarginTop(16);

    auto* prevIcon = new AodTransportIcon(
        AodTransportIcon::Kind::Prev, 20.0f, nvgRGB(150, 155, 166));
    auto* prevBtn = makeAodIconCircle(42.0f, nvgRGB(20, 20, 25), prevIcon,
                                      [this](brls::View*) {
      noteAodInteraction();
      YtEngine::getInstance().previous();
      return true;
    });
    prevBtn->setMarginRight(10);

    playBtnIcon_ = new AodTransportIcon(
        AodTransportIcon::Kind::PlayPause, 22.0f, nvgRGB(14, 14, 18));
    playBtn_ = makeAodIconCircle(46.0f, nvgRGB(150, 155, 166), playBtnIcon_,
                                 [this](brls::View*) {
      noteAodInteraction();
      YtEngine::getInstance().playPause();
      return true;
    });
    playBtn_->setMarginRight(10);

    auto* nextIcon = new AodTransportIcon(
        AodTransportIcon::Kind::Next, 20.0f, nvgRGB(150, 155, 166));
    auto* nextBtn = makeAodIconCircle(42.0f, nvgRGB(20, 20, 25), nextIcon,
                                      [this](brls::View*) {
      noteAodInteraction();
      YtEngine::getInstance().next();
      return true;
    });
    nextBtn->setMarginRight(12);

    unlockBtn_ = makeAodPill(tr("aod.unlock"), [this](brls::View*) {
      closeSelf();
      return true;
    });

    controlsRow->addView(prevBtn);
    controlsRow->addView(playBtn_);
    controlsRow->addView(nextBtn);
    controlsRow->addView(unlockBtn_);
    aodCard_->addView(controlsRow);

    auto* hintLbl = swui::makeLabel(tr("aod.hint_controls"), 12, nvgRGB(66, 70, 80), true);
    hintLbl->setMarginTop(12);
    aodCard_->addView(hintLbl);

    addView(aodCard_);

    // Controles físicos funcionales tanto en AOD como con la retroiluminación apagada
    registerAction(tr("action.play_pause"), brls::BUTTON_Y, [this](brls::View*) {
      if (!isPanelBlackedOut()) noteAodInteraction();
      YtEngine::getInstance().playPause();
      return true;
    }, true);

    registerAction(tr("action.previous"), brls::BUTTON_LB, [this](brls::View*) {
      if (!isPanelBlackedOut()) noteAodInteraction();
      YtEngine::getInstance().previous();
      return true;
    }, true);

    registerAction(tr("action.next"), brls::BUTTON_RB, [this](brls::View*) {
      if (!isPanelBlackedOut()) noteAodInteraction();
      YtEngine::getInstance().next();
      return true;
    }, true);

    registerAction("Vol -", brls::BUTTON_LT, [this](brls::View*) {
      if (!isPanelBlackedOut()) noteAodInteraction();
      auto& eng = YtEngine::getInstance();
      eng.setVolume(std::max(0.0f, eng.getNowPlaying().volume - 0.05f));
      return true;
    }, true, true);

    registerAction("Vol +", brls::BUTTON_RT, [this](brls::View*) {
      if (!isPanelBlackedOut()) noteAodInteraction();
      auto& eng = YtEngine::getInstance();
      eng.setVolume(std::min(1.0f, eng.getNowPlaying().volume + 0.05f));
      return true;
    }, true, true);

    auto wakeOrExit = [this](brls::View*) {
      handleWakeAction();
      return true;
    };
    registerAction(tr("aod.unlock"), brls::BUTTON_B, wakeOrExit, false);
    registerAction(tr("aod.unlock"), brls::BUTTON_A, wakeOrExit, true);
    registerAction(tr("aod.unlock"), brls::BUTTON_X, wakeOrExit, true);

    const bool canTurnOffPanel = !swplatform::isDockedMode();
    if (style_ == ScreenOffStyle::BacklightOff && canTurnOffPanel) {
      backlightOffStart_ = true;
      aodCard_->setVisibility(brls::Visibility::GONE);
      swplatform::setBacklightOff(true);
    } else {
      float dimTarget = (swplatform::getSwitchModel() == swplatform::SwitchModel::Oled) ? 0.18f : 0.05f;
      swplatform::pushDimmedBrightness(dimTarget);
    }

    lastShiftAt_ = std::chrono::steady_clock::now();
    lastAodInteraction_ = lastShiftAt_;

    auto token = alive_;
    engineObsId_ = YtEngine::getInstance().addObserver([this, token]() {
      brls::sync([this, token]() {
        if (token->load()) refreshMetadata();
      });
    });

    refreshMetadata();
  }

  ~AodRootBox() override {
    alive_->store(false);
    if (engineObsId_ != 0) {
      YtEngine::getInstance().removeObserver(engineObsId_);
      engineObsId_ = 0;
    }
    swplatform::setBacklightOff(false);
    swplatform::restoreBrightness();
    ScreenOffManager::getInstance().onOverlayClosed(ownerActivity_);
  }

  void willDisappear(bool resetState = false) override {
    swplatform::setBacklightOff(false);
    swplatform::restoreBrightness();
    ScreenOffManager::getInstance().onOverlayClosed(ownerActivity_);
    brls::Box::willDisappear(resetState);
  }

  brls::View* getDefaultFocus() override {
    if (!isPanelBlackedOut() && unlockBtn_) return unlockBtn_;
    return this;
  }

  void draw(NVGcontext* vg, float x, float y, float width, float height,
            brls::Style style, brls::FrameContext* ctx) override {
    auto nowTp = std::chrono::steady_clock::now();

    // Doble toque en pantalla para despertar cuando la retroiluminación está apagada
    if (isPanelBlackedOut()) {
#ifdef __SWITCH__
      HidTouchScreenState touchState{};
      hidGetTouchScreenStates(&touchState, 1);
      bool touched = (touchState.count > 0);
      if (touched && !prevTouchDown_) {
        auto msSinceLast = std::chrono::duration_cast<std::chrono::milliseconds>(
            nowTp - lastTapTp_).count();
        if (hasPendingTap_ && msSinceLast <= 600) {
          hasPendingTap_ = false;
          handleWakeAction();
        } else {
          hasPendingTap_ = true;
          lastTapTp_ = nowTp;
        }
      }
      prevTouchDown_ = touched;
#endif
    } else {
      // Actualizar reloj de pista y Macro-Shift en modo AOD
      auto& eng = YtEngine::getInstance();
      const auto np = eng.getNowPlaying();
      std::string posStr = swui::formatDuration(np.positionMs);
      std::string durStr = swui::formatDuration(np.durationMs);
      if (posStr.empty()) posStr = "0:00";
      if (durStr.empty()) durStr = "0:00";
      std::string stateStr = (eng.getState() == PlaybackState::Playing) ? tr("state.playing") : tr("state.paused");
      std::string combined = posStr + " / " + durStr + "   |   " + stateStr;
      if (timeLabel_ && timeLabel_->getFullText() != combined) {
        timeLabel_->setText(combined);
      }

      auto shiftElapsed = std::chrono::duration_cast<std::chrono::seconds>(nowTp - lastShiftAt_).count();
      if (shiftElapsed >= kMacroShiftIntervalSec) {
        lastShiftAt_ = nowTp;
        slotIndex_ = (slotIndex_ + 1) % kMacroSlots.size();
        if (aodCard_) {
          aodCard_->setMargins(kMacroSlots[slotIndex_].top, 0, 0, kMacroSlots[slotIndex_].left);
        }
      }

      // Seguro anti-quemado: apagar retroiluminación completamente tras N minutos en AOD
      int safetySec = static_cast<int>(safetyTimeout_);
      if (safetySec > 0 && !safetyCutoffActive_ && !swplatform::isDockedMode()) {
        auto idleSec = std::chrono::duration_cast<std::chrono::seconds>(nowTp - lastAodInteraction_).count();
        if (idleSec >= safetySec) {
          safetyCutoffActive_ = true;
          if (aodCard_) aodCard_->setVisibility(brls::Visibility::GONE);
          brls::Application::giveFocus(this);
          swplatform::setBacklightOff(true);
        }
      }
    }

    brls::Box::draw(vg, x, y, width, height, style, ctx);
  }

 private:
  bool isPanelBlackedOut() const {
    return backlightOffStart_ || safetyCutoffActive_;
  }

  void noteAodInteraction() {
    lastAodInteraction_ = std::chrono::steady_clock::now();
  }

  void handleWakeAction() {
    if (safetyCutoffActive_ && !backlightOffStart_) {
      // Despertar de seguro anti-quemado de vuelta al modo AOD
      safetyCutoffActive_ = false;
      hasPendingTap_ = false;
      noteAodInteraction();
      swplatform::setBacklightOff(false);
      if (aodCard_) aodCard_->setVisibility(brls::Visibility::VISIBLE);
      if (unlockBtn_) brls::Application::giveFocus(unlockBtn_);
      return;
    }
    closeSelf();
  }

  void closeSelf() {
    if (closing_) return;
    closing_ = true;
    swplatform::setBacklightOff(false);
    swplatform::restoreBrightness();
    ScreenOffManager::getInstance().onOverlayClosed(ownerActivity_);
    brls::Application::popActivity(brls::TransitionAnimation::NONE);
  }

  void refreshMetadata() {
    auto& eng = YtEngine::getInstance();
    const auto np = eng.getNowPlaying();
    if (titleLabel_) {
      titleLabel_->setText(np.title.empty() ? tr("now_playing.no_playback") : np.title);
    }
    if (artistLabel_) {
      artistLabel_->setText(np.artist.empty() ? tr("now_playing.artist_fallback") : np.artist);
    }
    if (playBtnIcon_) {
      playBtnIcon_->setPlaying(eng.getState() == PlaybackState::Playing);
    }
  }

  brls::Activity* ownerActivity_ = nullptr;
  ScreenOffStyle style_;
  AodSafetyTimeout safetyTimeout_;
  bool backlightOffStart_ = false;
  bool safetyCutoffActive_ = false;
  bool closing_ = false;
  bool prevTouchDown_ = false;
  bool hasPendingTap_ = false;
  size_t slotIndex_ = 0;
  size_t engineObsId_ = 0;
  std::chrono::steady_clock::time_point lastShiftAt_{};
  std::chrono::steady_clock::time_point lastAodInteraction_{};
  std::chrono::steady_clock::time_point lastTapTp_{};
  std::shared_ptr<std::atomic_bool> alive_;

  brls::Box* aodCard_ = nullptr;
  brls::Label* titleLabel_ = nullptr;
  brls::Label* artistLabel_ = nullptr;
  brls::Label* timeLabel_ = nullptr;
  brls::Box* playBtn_ = nullptr;
  AodTransportIcon* playBtnIcon_ = nullptr;
  brls::Box* unlockBtn_ = nullptr;
};

class ScreenOffActivity : public brls::Activity {
 public:
  ScreenOffActivity(ScreenOffStyle style, AodSafetyTimeout safetyTimeout)
      : style_(style), safetyTimeout_(safetyTimeout) {}

  ~ScreenOffActivity() override {
    ScreenOffManager::getInstance().onOverlayClosed(this);
  }

  brls::View* createContentView() override {
    return new AodRootBox(this, style_, safetyTimeout_);
  }

 private:
  ScreenOffStyle style_;
  AodSafetyTimeout safetyTimeout_;
};

} // namespace

ScreenOffManager& ScreenOffManager::getInstance() {
  static ScreenOffManager instance;
  return instance;
}

void ScreenOffManager::init() {
  loadConfig();
  lastActivity_ = std::chrono::steady_clock::now();
}

void ScreenOffManager::loadConfig() {
  for (const char* path : kConfigPaths) {
    std::ifstream f(path);
    if (!f.is_open()) continue;
    try {
      json j;
      f >> j;
      int t = j.value("timeoutSec", 0);
      if (t == 15 || t == 30 || t == 60 || t == 120) {
        timeout_ = static_cast<ScreenOffTimeout>(t);
      } else {
        timeout_ = ScreenOffTimeout::Manual;
      }

      int st = j.value("style", 0);
      style_ = (st == 1) ? ScreenOffStyle::BacklightOff : ScreenOffStyle::AodBlack;

      int sf = j.value("aodSafetySec", 900);
      if (sf == 0 || sf == 300 || sf == 900 || sf == 1800) {
        safetyTimeout_ = static_cast<AodSafetyTimeout>(sf);
      } else {
        safetyTimeout_ = AodSafetyTimeout::Min15;
      }
      keepAwakeOnLyrics_ = j.value("keepAwakeLyrics", true);
      nxlog::pushf("ScreenOffManager: loaded config from %s (timeout=%ds, style=%d, safety=%ds, keepLyrics=%d)",
                   path, static_cast<int>(timeout_), static_cast<int>(style_),
                   static_cast<int>(safetyTimeout_), keepAwakeOnLyrics_ ? 1 : 0);
      return;
    } catch (...) {}
  }
  nxlog::pushf("ScreenOffManager: using defaults (timeout=%ds, style=%d, safety=%ds, keepLyrics=%d)",
               static_cast<int>(timeout_), static_cast<int>(style_),
               static_cast<int>(safetyTimeout_), keepAwakeOnLyrics_ ? 1 : 0);
}

void ScreenOffManager::saveConfig() {
#ifdef __SWITCH__
  mkdir("/config", 0755);
  mkdir("/config/Switube", 0755);
  constexpr const char* kSavePaths[] = {
      "/config/Switube/screen_settings.json",
      "sdmc:/config/Switube/screen_settings.json"
  };
#else
  constexpr const char* kSavePaths[] = {"screen_settings.json"};
#endif
  try {
    json j;
    j["timeoutSec"] = static_cast<int>(timeout_);
    j["style"] = static_cast<int>(style_);
    j["aodSafetySec"] = static_cast<int>(safetyTimeout_);
    j["keepAwakeLyrics"] = keepAwakeOnLyrics_;
    const std::string payload = j.dump(2);
    for (const char* savePath : kSavePaths) {
      std::ofstream f(savePath, std::ios::trunc);
      if (f.is_open()) {
        f << payload;
        f.flush();
        if (f.good()) {
          nxlog::pushf("ScreenOffManager: saved config to %s (timeout=%ds, style=%d, safety=%ds)",
                       savePath, static_cast<int>(timeout_), static_cast<int>(style_),
                       static_cast<int>(safetyTimeout_));
          return;
        }
      }
    }
    nxlog::push("ScreenOffManager: failed to write screen_settings.json");
  } catch (...) {}
}

void ScreenOffManager::setTimeout(ScreenOffTimeout timeout) {
  timeout_ = timeout;
  lastActivity_ = std::chrono::steady_clock::now();
  nxlog::pushf("ScreenOffManager: timeout set to %ds", static_cast<int>(timeout_));
  saveConfig();
}

void ScreenOffManager::setStyle(ScreenOffStyle style) {
  style_ = style;
  saveConfig();
}

void ScreenOffManager::setAodSafetyTimeout(AodSafetyTimeout timeout) {
  safetyTimeout_ = timeout;
  saveConfig();
}

void ScreenOffManager::setKeepAwakeOnLyrics(bool enabled) {
  keepAwakeOnLyrics_ = enabled;
  lastActivity_ = std::chrono::steady_clock::now();
  nxlog::pushf("ScreenOffManager: keepAwakeOnLyrics set to %d", enabled ? 1 : 0);
  saveConfig();
}

void ScreenOffManager::notifyUserActivity() {
  lastActivity_ = std::chrono::steady_clock::now();
}

void ScreenOffManager::notifyLyricsVisibleFrame() {
  lastLyricsVisibleFrame_ = std::chrono::steady_clock::now();
  hasLyricsVisibleFrame_ = true;
}

void ScreenOffManager::setIdleInhibited(bool inhibited) {
  idleInhibited_ = inhibited;
  lastActivity_ = std::chrono::steady_clock::now();
}

void ScreenOffManager::tickIdle() {
  // Autocuración: si el activity ya no está en el stack de Borealis, liberar active_
  if (active_ && activeActivity_ != nullptr) {
    const auto stack = brls::Application::getActivitiesStack();
    if (std::find(stack.begin(), stack.end(), activeActivity_) == stack.end()) {
      nxlog::push("ScreenOffManager: overlay missing from stack, clearing stale active state");
      active_ = false;
      activeActivity_ = nullptr;
      lastActivity_ = std::chrono::steady_clock::now();
    }
  }

  if (active_) return;
  const auto now = std::chrono::steady_clock::now();
  const bool lyricsVisibleNow =
      keepAwakeOnLyrics_ && hasLyricsVisibleFrame_ &&
      (now - lastLyricsVisibleFrame_ < std::chrono::milliseconds(500));
  if (idleInhibited_ || lyricsVisibleNow) {
    lastActivity_ = now;
    return;
  }
  int tSec = static_cast<int>(timeout_);
  if (tSec <= 0) return;

  const auto st = YtEngine::getInstance().getState();
  if (st == PlaybackState::Loading) {
    return;
  }
  if (st != PlaybackState::Playing) {
    lastActivity_ = now;
    return;
  }

  auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
      now - lastActivity_).count();
  if (elapsed >= tSec) {
    nxlog::pushf("ScreenOffManager: idle timeout %lds reached (target=%ds)",
                 static_cast<long>(elapsed), tSec);
    activateNow();
  }
}

void ScreenOffManager::activateNow() {
  if (active_ && activeActivity_ != nullptr) {
    const auto stack = brls::Application::getActivitiesStack();
    if (std::find(stack.begin(), stack.end(), activeActivity_) == stack.end()) {
      active_ = false;
      activeActivity_ = nullptr;
    }
  }
  if (active_) return;
  auto* act = new ScreenOffActivity(style_, safetyTimeout_);
  active_ = true;
  activeActivity_ = act;
  nxlog::pushf("ScreenOffManager: activating overlay (style=%d, safety=%ds)",
               static_cast<int>(style_), static_cast<int>(safetyTimeout_));
  brls::Application::pushActivity(act, brls::TransitionAnimation::NONE);
}

void ScreenOffManager::onOverlayClosed(brls::Activity* owner) {
  if (owner != nullptr && activeActivity_ != nullptr && owner != activeActivity_) {
    return;
  }
  if (active_ || activeActivity_ != nullptr) {
    nxlog::push("ScreenOffManager: overlay closed, resetting idle timer");
  }
  active_ = false;
  activeActivity_ = nullptr;
  lastActivity_ = std::chrono::steady_clock::now();
}

}  // namespace switube

#pragma once

#include <borealis.hpp>

#include <atomic>
#include <memory>
#include <string>

#include "yt_engine.hpp"

namespace swui {
class PlayPauseIcon;
class ShuffleIcon;
class RepeatIcon;
class DownloadBadge;
}

class MiniPlayer : public brls::Box {
 public:
  MiniPlayer();
  ~MiniPlayer() override;

  void draw(NVGcontext* vg, float x, float y, float width, float height,
            brls::Style style, brls::FrameContext* ctx) override;
  brls::View* getDefaultFocus() override;
  brls::Box* getPlayButton() const { return playBtn; }

  static MiniPlayer* activeInstance();
  static brls::View* create() { return new MiniPlayer(); }

 private:
  void refresh();
  void handleDownloadCurrentTrack();

  brls::Image* artwork = nullptr;
  brls::Label* title = nullptr;
  brls::Label* subtitle = nullptr;
  brls::Label* speedLabel = nullptr;
  brls::Label* timeLabel = nullptr;

  brls::Box* favBtn = nullptr;
  brls::Label* favBtnLabel = nullptr;
  brls::Box* downloadBtn = nullptr;
  swui::DownloadBadge* downloadBadge = nullptr;

  swui::ShuffleIcon* shuffleIcon = nullptr;
  brls::Box* shuffleBtn = nullptr;
  brls::Box* playBtn = nullptr;
  swui::PlayPauseIcon* playPauseIcon = nullptr;
  swui::RepeatIcon* repeatIcon = nullptr;
  brls::Box* repeatBtn = nullptr;
  std::string lastPlayHint;
  std::string lastShuffleHint;
  std::string lastRepeatHint;

  brls::Box* screenOffBtn = nullptr;

  bool isScrubbing = false;
  float scrubRatio = 0.0f;

  std::string loadedArtworkUrl;
  size_t observerId = 0;
  size_t i18nObserverId = 0;
  size_t downloadObsId = 0;
  std::shared_ptr<std::atomic_bool> alive;
};

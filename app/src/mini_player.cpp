#include "mini_player.hpp"

#include <borealis/core/touch/pan_gesture.hpp>
#include "ui_helpers.hpp"
#include "download_manager.hpp"
#include "screen_off.hpp"
#include "i18n.hpp"

namespace {
MiniPlayer* gActiveMiniPlayer = nullptr;

class MoonIcon : public brls::View {
 public:
  explicit MoonIcon(float size = 18.0f) {
    setDimensions(size, size);
    setFocusable(false);
  }

  void draw(NVGcontext* vg, float x, float y, float width, float height,
            brls::Style, brls::FrameContext*) override {
    const float cx = x + width * 0.5f;
    const float cy = y + height * 0.5f;
    const float r = std::min(width, height) * 0.42f;
    nvgSave(vg);
    nvgBeginPath(vg);
    nvgArc(vg, cx, cy, r, 0.4f, 5.2f, NVG_CW);
    nvgArc(vg, cx + r * 0.42f, cy - r * 0.22f, r * 0.72f, 4.9f, 0.7f, NVG_CCW);
    nvgClosePath(vg);
    nvgFillColor(vg, nvgRGBA(230, 228, 236, 220));
    nvgFill(vg);
    nvgRestore(vg);
  }
};
}  // namespace

MiniPlayer::MiniPlayer()
    : alive(std::make_shared<std::atomic_bool>(true)) {
  gActiveMiniPlayer = this;
  setAxis(brls::Axis::ROW);
  setAlignItems(brls::AlignItems::CENTER);
  setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
  setHeight(74);
  setMargins(0, 0, 0, 0);
  setPadding(10, 20, 8, 18);
  setCornerRadius(0);
  setBackgroundColor(nvgRGBA(0, 0, 0, 0));

  // ---------------- ZONA IZQUIERDA (Estilo Aeri): Carátula + Info + Like + Descarga ----------------
  auto* leftZone = new brls::Box();
  leftZone->setAxis(brls::Axis::ROW);
  leftZone->setAlignItems(brls::AlignItems::CENTER);
  leftZone->setWidth(365);

  artwork = new brls::Image();
  artwork->setDimensions(52, 52);
  artwork->setCornerRadius(6);
  artwork->setBackgroundColor(swui::surfaceRaised());
  artwork->setScalingType(brls::ImageScalingType::FILL);
  leftZone->addView(artwork);

  auto* text = new brls::Box();
  text->setAxis(brls::Axis::COLUMN);
  text->setGrow(1.0f);
  text->setMarginLeft(12);
  text->setMarginRight(10);
  title = swui::makeLabel("Switube", 15, swui::textPrimary(), true);
  subtitle = swui::makeLabel(switube::tr("mini_player.default_subtitle"), 12,
                             swui::textSecondary(), true);
  subtitle->setMarginTop(2);
  text->addView(title);
  text->addView(subtitle);
  leftZone->addView(text);

  favBtn = new brls::Box();
  favBtn->setFocusable(true);
  favBtn->setAxis(brls::Axis::ROW);
  favBtn->setAlignItems(brls::AlignItems::CENTER);
  favBtn->setJustifyContent(brls::JustifyContent::CENTER);
  favBtn->setDimensions(36, 36);
  favBtn->setCornerRadius(18);
  favBtn->setHighlightCornerRadius(18);
  favBtn->setBackgroundColor(nvgRGBA(255, 255, 255, 14));
  favBtn->setMarginRight(8);
  favBtn->addGestureRecognizer(new brls::TapGestureRecognizer(favBtn));
  favBtnLabel = swui::makeLabel("♡", 19, swui::textSecondary(), true);
  favBtn->addView(favBtnLabel);
  favBtn->registerClickAction([](brls::View*) {
    switube::YtEngine::getInstance().toggleFavoriteCurrent();
    return true;
  });
  favBtn->registerAction(switube::tr("action.like"), brls::BUTTON_A, [](brls::View*) {
    switube::YtEngine::getInstance().toggleFavoriteCurrent();
    return true;
  });
  leftZone->addView(favBtn);

  downloadBtn = new brls::Box();
  downloadBtn->setFocusable(true);
  downloadBtn->setAxis(brls::Axis::ROW);
  downloadBtn->setAlignItems(brls::AlignItems::CENTER);
  downloadBtn->setJustifyContent(brls::JustifyContent::CENTER);
  downloadBtn->setDimensions(36, 36);
  downloadBtn->setCornerRadius(18);
  downloadBtn->setHighlightCornerRadius(18);
  downloadBtn->setBackgroundColor(nvgRGBA(255, 255, 255, 14));
  downloadBtn->addGestureRecognizer(new brls::TapGestureRecognizer(downloadBtn));
  downloadBadge = new swui::DownloadBadge(20.0f);
  downloadBtn->addView(downloadBadge);
  downloadBtn->registerClickAction([this](brls::View*) {
    handleDownloadCurrentTrack();
    return true;
  });
  downloadBtn->registerAction(switube::tr("action.download"), brls::BUTTON_A, [this](brls::View*) {
    handleDownloadCurrentTrack();
    return true;
  });
  leftZone->addView(downloadBtn);

  addView(leftZone);

  // ---------------- ZONA CENTRAL (Estilo Aeri): Único lugar para controles de transporte ----------------
  auto* centerZone = new brls::Box();
  centerZone->setAxis(brls::Axis::ROW);
  centerZone->setAlignItems(brls::AlignItems::CENTER);
  centerZone->setJustifyContent(brls::JustifyContent::CENTER);
  centerZone->setGrow(1.0f);

  shuffleBtn = swui::makeShuffleButton(
      [](brls::View*) {
        switube::YtEngine::getInstance().toggleShuffle();
        return true;
      },
      &shuffleIcon);
  shuffleBtn->setDimensions(38, 38);
  shuffleBtn->setCornerRadius(19);
  shuffleBtn->setHighlightCornerRadius(19);
  shuffleBtn->setBackgroundColor(nvgRGBA(255, 255, 255, 0));
  shuffleBtn->setMarginRight(10);
  shuffleBtn->registerAction(switube::tr("action.shuffle"), brls::BUTTON_A, [](brls::View*) {
    switube::YtEngine::getInstance().toggleShuffle();
    return true;
  });

  auto* previous = swui::makePrevButton([](brls::View*) {
    switube::YtEngine::getInstance().previous();
    return true;
  });
  previous->setDimensions(40, 40);
  previous->setCornerRadius(20);
  previous->setHighlightCornerRadius(20);
  previous->setBackgroundColor(nvgRGBA(255, 255, 255, 0));
  previous->setMarginRight(10);
  previous->registerAction(switube::tr("action.previous"), brls::BUTTON_A, [](brls::View*) {
    switube::YtEngine::getInstance().previous();
    return true;
  });

  playBtn = swui::makePlayPauseButton(
      [](brls::View*) {
        switube::YtEngine::getInstance().playPause();
        return true;
      },
      &playPauseIcon, true);
  playBtn->setDimensions(46, 46);
  playBtn->setCornerRadius(23);
  playBtn->setHighlightCornerRadius(23);
  playBtn->setMarginRight(10);
  playBtn->registerAction(switube::tr("action.play_short"), brls::BUTTON_A, [](brls::View*) {
    switube::YtEngine::getInstance().playPause();
    return true;
  });

  auto* next = swui::makeNextButton([](brls::View*) {
    switube::YtEngine::getInstance().next();
    return true;
  });
  next->setDimensions(40, 40);
  next->setCornerRadius(20);
  next->setHighlightCornerRadius(20);
  next->setBackgroundColor(nvgRGBA(255, 255, 255, 0));
  next->setMarginRight(10);
  next->registerAction(switube::tr("action.next"), brls::BUTTON_A, [](brls::View*) {
    switube::YtEngine::getInstance().next();
    return true;
  });

  repeatBtn = swui::makeRepeatButton(
      [](brls::View*) {
        switube::YtEngine::getInstance().cycleRepeatMode();
        return true;
      },
      &repeatIcon);
  repeatBtn->setDimensions(38, 38);
  repeatBtn->setCornerRadius(19);
  repeatBtn->setHighlightCornerRadius(19);
  repeatBtn->setBackgroundColor(nvgRGBA(255, 255, 255, 0));
  repeatBtn->registerAction(switube::tr("action.repeat"), brls::BUTTON_A, [](brls::View*) {
    switube::YtEngine::getInstance().cycleRepeatMode();
    return true;
  });

  centerZone->addView(shuffleBtn);
  centerZone->addView(previous);
  centerZone->addView(playBtn);
  centerZone->addView(next);
  centerZone->addView(repeatBtn);
  addView(centerZone);

  // ---------------- ZONA DERECHA (Estilo Aeri): Tiempo + Pantalla apagada / AOD ----------------
  auto* rightZone = new brls::Box();
  rightZone->setAxis(brls::Axis::ROW);
  rightZone->setAlignItems(brls::AlignItems::CENTER);
  rightZone->setJustifyContent(brls::JustifyContent::FLEX_END);
  rightZone->setWidth(365);

  speedLabel = swui::makeLabel("", 12, swui::accent(), true);
  speedLabel->setMarginRight(12);
  speedLabel->setVisibility(brls::Visibility::GONE);
  rightZone->addView(speedLabel);

  timeLabel = swui::makeLabel("0:00 / 0:00", 13, swui::textSecondary(), true);
  timeLabel->setMarginRight(14);
  rightZone->addView(timeLabel);

  screenOffBtn = new brls::Box();
  screenOffBtn->setFocusable(true);
  screenOffBtn->setAxis(brls::Axis::ROW);
  screenOffBtn->setAlignItems(brls::AlignItems::CENTER);
  screenOffBtn->setJustifyContent(brls::JustifyContent::CENTER);
  screenOffBtn->setDimensions(36, 36);
  screenOffBtn->setCornerRadius(18);
  screenOffBtn->setHighlightCornerRadius(18);
  screenOffBtn->setBackgroundColor(nvgRGBA(255, 255, 255, 16));
  screenOffBtn->addGestureRecognizer(new brls::TapGestureRecognizer(screenOffBtn));
  screenOffBtn->addView(new MoonIcon(18.0f));
  screenOffBtn->registerClickAction([](brls::View*) {
    switube::ScreenOffManager::getInstance().activateNow();
    return true;
  });
  screenOffBtn->registerAction(switube::tr("now_playing.screen_off"), brls::BUTTON_A, [](brls::View*) {
    switube::ScreenOffManager::getInstance().activateNow();
    return true;
  });
  rightZone->addView(screenOffBtn);

  addView(rightZone);

  // Scrubber táctil en el borde superior de la barra de progreso (toque y arrastre)
  addGestureRecognizer(new brls::TapGestureRecognizer(
      [this](brls::TapGestureStatus status, brls::Sound*) {
        if (status.state != brls::GestureState::END) return;
        const float vx = getX();
        const float vy = getY();
        const float vw = getWidth();
        if (vw <= 0.0f) return;
        // Zona táctil generosa de 28px alrededor de la barra superior (sin interferir con los botones)
        if (status.position.x >= vx && status.position.x <= vx + vw &&
            status.position.y >= vy - 10.0f && status.position.y <= vy + 18.0f) {
          float ratio = std::clamp((status.position.x - vx) / vw, 0.0f, 1.0f);
          auto& eng = switube::YtEngine::getInstance();
          const auto now = eng.getNowPlaying();
          if (!now.id.empty() && now.durationMs > 0) {
            eng.seekTo(static_cast<uint32_t>(ratio * static_cast<float>(now.durationMs)));
          }
        }
      }));

  addGestureRecognizer(new brls::PanGestureRecognizer(
      [this](brls::PanGestureStatus status, brls::Sound*) {
        const float vx = getX();
        const float vy = getY();
        const float vw = getWidth();
        if (vw <= 0.0f) return;

        if (status.state == brls::GestureState::START) {
          if (status.startPosition.y >= vy - 12.0f && status.startPosition.y <= vy + 22.0f &&
              status.startPosition.x >= vx && status.startPosition.x <= vx + vw) {
            const auto now = switube::YtEngine::getInstance().getNowPlaying();
            if (!now.id.empty() && now.durationMs > 0) {
              isScrubbing = true;
              scrubRatio = std::clamp((status.position.x - vx) / vw, 0.0f, 1.0f);
            }
          }
        } else if (status.state == brls::GestureState::STAY && isScrubbing) {
          scrubRatio = std::clamp((status.position.x - vx) / vw, 0.0f, 1.0f);
        } else if (status.state == brls::GestureState::END && isScrubbing) {
          scrubRatio = std::clamp((status.position.x - vx) / vw, 0.0f, 1.0f);
          isScrubbing = false;
          auto& eng = switube::YtEngine::getInstance();
          const auto now = eng.getNowPlaying();
          if (!now.id.empty() && now.durationMs > 0) {
            eng.seekTo(static_cast<uint32_t>(scrubRatio * static_cast<float>(now.durationMs)));
          }
        } else if (status.state == brls::GestureState::FAILED) {
          isScrubbing = false;
        }
      },
      brls::PanAxis::HORIZONTAL));

  auto token = alive;
  observerId = switube::YtEngine::getInstance().addObserver([this, token] {
    brls::sync([this, token] {
      if (token->load()) refresh();
    });
  });
  i18nObserverId = switube::I18n::getInstance().addObserver([this, token] {
    brls::sync([this, token] {
      if (token->load()) refresh();
    });
  });
  downloadObsId = switube::DownloadManager::getInstance().addObserver([this, token] {
    if (token->load()) refresh();
  });
  refresh();
}

MiniPlayer::~MiniPlayer() {
  if (gActiveMiniPlayer == this) gActiveMiniPlayer = nullptr;
  alive->store(false);
  switube::YtEngine::getInstance().removeObserver(observerId);
  switube::I18n::getInstance().removeObserver(i18nObserverId);
  if (downloadObsId != 0) {
    switube::DownloadManager::getInstance().removeObserver(downloadObsId);
    downloadObsId = 0;
  }
}

MiniPlayer* MiniPlayer::activeInstance() { return gActiveMiniPlayer; }

brls::View* MiniPlayer::getDefaultFocus() {
  if (playBtn) return playBtn;
  return brls::Box::getDefaultFocus();
}

void MiniPlayer::draw(NVGcontext* vg, float x, float y, float width, float height,
                      brls::Style style, brls::FrameContext* ctx) {
  auto& engine = switube::YtEngine::getInstance();
  const auto now = engine.getNowPlaying();

  if (playPauseIcon) {
    playPauseIcon->setPlaying(engine.getState() == switube::PlaybackState::Playing);
    playPauseIcon->setInverted(
        playBtn && playBtn->isFocused() &&
        brls::Application::getInputType() == brls::InputType::GAMEPAD);
  }
  if (speedLabel) {
    float dlFrac = 0.0f;
    double dlSpeed = 0.0;
    size_t dlCount = 0;
    if (switube::DownloadManager::getInstance().getActiveDownloadSummary(dlFrac, dlSpeed, dlCount)) {
      int pct = static_cast<int>(std::clamp(dlFrac, 0.0f, 0.99f) * 100.0f);
      std::string txt = "↓ " + switube::DownloadManager::formatSpeed(dlSpeed) +
                        " • " + std::to_string(pct) + "%";
      if (dlCount > 1) {
        txt = "↓" + std::to_string(dlCount) + " " + switube::DownloadManager::formatSpeed(dlSpeed);
      }
      if (speedLabel->getFullText() != txt) speedLabel->setText(txt);
      if (speedLabel->getVisibility() != brls::Visibility::VISIBLE) {
        speedLabel->setVisibility(brls::Visibility::VISIBLE);
      }
    } else if (speedLabel->getVisibility() != brls::Visibility::GONE) {
      speedLabel->setVisibility(brls::Visibility::GONE);
    }
  }

  if (timeLabel) {
    if (!now.id.empty() && now.durationMs > 0) {
      uint32_t shownPosMs = isScrubbing
          ? static_cast<uint32_t>(scrubRatio * static_cast<float>(now.durationMs))
          : now.positionMs;
      std::string posStr = swui::formatDuration(shownPosMs);
      std::string durStr = swui::formatDuration(now.durationMs);
      if (posStr.empty()) posStr = "0:00";
      if (durStr.empty()) durStr = "0:00";
      std::string combined = posStr + " / " + durStr;
      if (timeLabel->getFullText() != combined) {
        timeLabel->setText(combined);
      }
    } else if (timeLabel->getFullText() != "0:00 / 0:00") {
      timeLabel->setText("0:00 / 0:00");
    }
  }

  nvgSave(vg);
  // Barra inferior unificada estilo Aeri: fondo obsidiana y barra de progreso en el borde superior
  nvgBeginPath(vg);
  nvgRect(vg, x, y, width, height);
  nvgFillColor(vg, nvgRGBA(10, 10, 14, 248));
  nvgFill(vg);

  const float barH = isScrubbing ? 4.5f : 2.5f;
  nvgBeginPath(vg);
  nvgRect(vg, x, y, width, barH);
  nvgFillColor(vg, isScrubbing ? nvgRGBA(255, 255, 255, 55) : nvgRGBA(255, 255, 255, 22));
  nvgFill(vg);

  if (!now.id.empty() && now.durationMs > 0) {
    float progress = isScrubbing
        ? scrubRatio
        : std::clamp(static_cast<float>(now.positionMs) / static_cast<float>(now.durationMs),
                     0.0f, 1.0f);
    if (progress > 0.002f) {
      nvgBeginPath(vg);
      nvgRect(vg, x, y, width * progress, barH);
      nvgFillColor(vg, isScrubbing ? swui::accent() : swui::textPrimary());
      nvgFill(vg);
    }
    if (isScrubbing) {
      float thumbX = std::clamp(x + width * progress, x + 7.0f, x + width - 7.0f);
      nvgBeginPath(vg);
      nvgCircle(vg, thumbX, y + barH * 0.5f, 7.0f);
      nvgFillColor(vg, nvgRGB(255, 255, 255));
      nvgFill(vg);
    }
  }
  nvgRestore(vg);

  brls::Box::draw(vg, x, y, width, height, style, ctx);
}

void MiniPlayer::handleDownloadCurrentTrack() {
  auto& engine = switube::YtEngine::getInstance();
  const auto now = engine.getNowPlaying();
  if (now.id.empty()) return;
  auto& dm = switube::DownloadManager::getInstance();
  if (dm.isDownloaded(now.id)) {
    dm.deleteDownload(now.id);
  } else if (!dm.isDownloading(now.id)) {
    switube::YtTrack trk;
    trk.id = now.id;
    trk.title = now.title;
    trk.artist = now.artist;
    trk.album = now.album;
    trk.imageUrl = now.imageUrl;
    trk.durationMs = now.durationMs;
    dm.startDownload(trk);
  }
  refresh();
}

void MiniPlayer::refresh() {
  auto& engine = switube::YtEngine::getInstance();
  const auto snapshot = engine.getNowPlaying();
  auto playState = engine.getState();

  bool hintsChanged = false;
  if (shuffleIcon) {
    bool isShuf = engine.isShuffle();
    shuffleIcon->setActive(isShuf);
    std::string sh = isShuf ? switube::tr("action.shuffle_off") : switube::tr("action.shuffle");
    if (shuffleBtn && sh != lastShuffleHint) {
      lastShuffleHint = sh;
      shuffleBtn->updateActionHint(brls::BUTTON_A, sh);
      if (shuffleBtn->isFocused()) hintsChanged = true;
    }
  }
  if (repeatIcon) {
    std::string rh = switube::tr("action.repeat");
    switch (engine.getRepeatMode()) {
      case switube::YtRepeatMode::One:
        repeatIcon->setMode(swui::RepeatMode::One);
        rh = switube::tr("action.repeat_one");
        break;
      case switube::YtRepeatMode::All:
        repeatIcon->setMode(swui::RepeatMode::All);
        rh = switube::tr("action.repeat_all");
        break;
      default:
        repeatIcon->setMode(swui::RepeatMode::Off);
        rh = switube::tr("action.repeat_off");
        break;
    }
    if (repeatBtn && rh != lastRepeatHint) {
      lastRepeatHint = rh;
      repeatBtn->updateActionHint(brls::BUTTON_A, rh);
      if (repeatBtn->isFocused()) hintsChanged = true;
    }
  }
  if (playPauseIcon) {
    bool playing = (playState == switube::PlaybackState::Playing);
    playPauseIcon->setPlaying(playing);
    std::string ph = playing ? switube::tr("action.pause") : switube::tr("action.play_short");
    if (playBtn && ph != lastPlayHint) {
      lastPlayHint = ph;
      playBtn->updateActionHint(brls::BUTTON_A, ph);
      if (playBtn->isFocused()) hintsChanged = true;
    }
  }
  if (hintsChanged) {
    brls::Application::getGlobalHintsUpdateEvent()->fire();
  }

  if (!snapshot.id.empty()) {
    title->setText(snapshot.title);
    std::string detail = snapshot.artist;
    if (!snapshot.album.empty()) detail += " • " + snapshot.album;
    subtitle->setText(detail);

    if (!snapshot.imageUrl.empty() && snapshot.imageUrl != loadedArtworkUrl) {
      loadedArtworkUrl = snapshot.imageUrl;
      swui::loadRemoteImage(artwork, snapshot.imageUrl, 240);
    }

    if (favBtn && favBtnLabel) {
      favBtn->setVisibility(brls::Visibility::VISIBLE);
      favBtnLabel->setText(snapshot.isFavorite ? "♥" : "♡");
      favBtnLabel->setTextColor(snapshot.isFavorite ? swui::accent() : swui::textSecondary());
    }

    if (downloadBtn && downloadBadge) {
      downloadBtn->setVisibility(brls::Visibility::VISIBLE);
      auto& dm = switube::DownloadManager::getInstance();
      bool downloaded = dm.isDownloaded(snapshot.id);
      bool downloading = dm.isDownloading(snapshot.id);

      if (downloaded) {
        downloadBadge->setState(swui::DownloadVisualState::Downloaded);
      } else if (downloading) {
        downloadBadge->setState(swui::DownloadVisualState::Downloading);
      } else {
        downloadBadge->setState(swui::DownloadVisualState::NotDownloaded);
      }

      std::string hint = downloaded ? switube::tr("action.delete_download")
                                    : (downloading ? switube::tr("action.downloading")
                                                   : switube::tr("action.download"));
      downloadBtn->updateActionHint(brls::BUTTON_A, hint);
    }
  } else {
    if (favBtn) favBtn->setVisibility(brls::Visibility::GONE);
    if (downloadBtn) downloadBtn->setVisibility(brls::Visibility::GONE);
    title->setText("Switube");
    subtitle->setText(switube::tr("mini_player.default_subtitle"));
    if (timeLabel) timeLabel->setText("0:00 / 0:00");
  }
}

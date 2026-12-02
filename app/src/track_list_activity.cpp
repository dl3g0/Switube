#include "track_list_activity.hpp"

#include "playback_shortcuts.hpp"
#include "ui_helpers.hpp"
#include "thread_helper.hpp"
#include "NXConsoleLog.h"
#include "i18n.hpp"

using switube::tr;

TrackListActivity::TrackListActivity(switube::YtTrack collection)
    : collection(std::move(collection)),
      alive(std::make_shared<std::atomic_bool>(true)) {}

TrackListActivity::~TrackListActivity() {
  alive->store(false);
  if (engineObserverId != 0) {
    switube::YtEngine::getInstance().removeObserver(engineObserverId);
    engineObserverId = 0;
  }
}

void TrackListActivity::updatePlayModeButtons() {
  if (currentTracks.empty()) return;
  bool shuf = switube::YtEngine::getInstance().isShuffle();
  playAllLabel->setText((shuf ? "" : "▶ ") + tr("tracklist.play_all"));
  playAll->setFocusable(true);
  playAll->setBackgroundColor(shuf ? swui::surfaceRaised() : swui::accent());
  playAllLabel->setTextColor(swui::textPrimary());

  playShuffleLabel->setText((shuf ? "▶ " : "") + tr("tracklist.play_shuffle"));
  playShuffle->setFocusable(true);
  playShuffle->setBackgroundColor(shuf ? swui::accent() : swui::surfaceRaised());
  playShuffleLabel->setTextColor(swui::textPrimary());
}

void TrackListActivity::onContentAvailable() {
  registerPlaybackShortcuts(this);

  title->setText(collection.title.empty() ? tr("tracklist.collection") : collection.title);
  subtitle->setText(collection.artist.empty() ? tr("tracklist.loading") : collection.artist);
  description->setVisibility(brls::Visibility::GONE);

  if (!collection.imageUrl.empty()) {
    swui::loadRemoteImage(artwork, collection.imageUrl, 640);
  }

  playAll->setFocusable(false);
  playAll->setBackgroundColor(swui::surfaceRaised());
  playAllLabel->setText(tr("tracklist.loading"));
  playAllLabel->setTextColor(swui::textSecondary());

  playAll->registerClickAction([this](brls::View*) {
    if (!currentTracks.empty()) {
      switube::YtEngine::getInstance().playQueueWithMode(
          currentTracks, 0, false, currentTracks.size() == 1);
    }
    return true;
  });
  playAll->addGestureRecognizer(new brls::TapGestureRecognizer(playAll));
  playAll->getFocusEvent()->subscribe([this](brls::View*) {
    playAllLabel->setTextColor(swui::textPrimary());
  });
  playAll->getFocusLostEvent()->subscribe([this](brls::View*) {
    playAllLabel->setTextColor(playAll->isFocusable() ? swui::textPrimary() : swui::textSecondary());
  });

  playShuffle->setFocusable(false);
  playShuffle->setBackgroundColor(swui::surfaceRaised());
  playShuffleLabel->setText(tr("tracklist.play_shuffle"));
  playShuffleLabel->setTextColor(swui::textSecondary());

  playShuffle->registerClickAction([this](brls::View*) {
    if (!currentTracks.empty()) {
      switube::YtEngine::getInstance().playQueueShuffled(currentTracks);
    }
    return true;
  });
  playShuffle->addGestureRecognizer(new brls::TapGestureRecognizer(playShuffle));
  playShuffle->getFocusEvent()->subscribe([this](brls::View*) {
    playShuffleLabel->setTextColor(swui::textPrimary());
  });
  playShuffle->getFocusLostEvent()->subscribe([this](brls::View*) {
    playShuffleLabel->setTextColor(playShuffle->isFocusable() ? swui::textPrimary() : swui::textSecondary());
  });

  list->addView(swui::makeStatePanel(
      tr("tracklist.loading_panel_title"),
      tr("tracklist.loading_panel_desc")));

  auto token = alive;
  engineObserverId = switube::YtEngine::getInstance().addObserver([this, token]() {
    brls::sync([this, token]() {
      if (token->load()) updatePlayModeButtons();
    });
  });

  switube::launchWorkerWithStack([this, token]() {
    std::vector<switube::YtTrack> tracks;
    std::string nextTok;
    bool ok = switube::YtEngine::getInstance().getClient().getPlaylistTracks(
        collection.id, tracks, nextTok, "");
    nxlog::pushf("TrackListActivity: fetched %zu tracks for collection '%s' (hasMore: %s)",
                 tracks.size(), collection.title.c_str(), nextTok.empty() ? "NO" : "YES");

    brls::sync([this, token, ok, tracks = std::move(tracks), nextTok]() mutable {
      if (!token->load()) return;
      continuationToken = nextTok;
      showTracks(tracks, false);
    });
  });
}

void TrackListActivity::loadMore() {
  if (continuationToken.empty() || isLoadingMore) return;
  isLoadingMore = true;
  std::string tokToFetch = continuationToken;
  auto token = alive;

  switube::launchWorkerWithStack([this, token, tokToFetch]() {
    std::vector<switube::YtTrack> moreTracks;
    std::string nextTok;
    bool ok = switube::YtEngine::getInstance().getClient().getPlaylistTracks(
        collection.id, moreTracks, nextTok, tokToFetch);

    brls::sync([this, token, ok, moreTracks = std::move(moreTracks), nextTok]() mutable {
      if (!token->load()) return;
      isLoadingMore = false;
      continuationToken = nextTok;
      if (ok && !moreTracks.empty()) {
        showTracks(moreTracks, true);
      }
    });
  });
}

void TrackListActivity::showTracks(const std::vector<switube::YtTrack>& tracks, bool append) {
  if (!append) {
    swui::safeClearViews(list, playAll);
    scrollSentinel = nullptr;
    currentTracks.clear();

    if (tracks.empty()) {
      subtitle->setText(tr("tracklist.empty_title"));
      playAll->setFocusable(false);
      playAll->setBackgroundColor(swui::surfaceRaised());
      playAllLabel->setText(tr("tracklist.empty_title"));
      playAllLabel->setTextColor(swui::textSecondary());
      playShuffle->setFocusable(false);
      playShuffle->setBackgroundColor(swui::surfaceRaised());
      playShuffleLabel->setText(tr("tracklist.empty_title"));
      playShuffleLabel->setTextColor(swui::textSecondary());
      list->addView(swui::makeStatePanel(
          tr("tracklist.empty_title"),
          tr("tracklist.empty_desc")));
      return;
    }
  } else {
    if (scrollSentinel) {
      swui::safeRemoveView(list, scrollSentinel, playAll);
      scrollSentinel = nullptr;
    }
  }

  size_t startIdx = currentTracks.size();
  for (const auto& t : tracks) {
    bool dup = false;
    for (const auto& existing : currentTracks) {
      if (existing.id == t.id) {
        dup = true;
        break;
      }
    }
    if (!dup) {
      currentTracks.push_back(t);
    }
  }

  std::string info = tr("tracklist.songs_count", std::to_string(currentTracks.size()));
  if (!collection.artist.empty()) {
    info += "  |  " + collection.artist;
  }
  subtitle->setText(info);

  updatePlayModeButtons();

  for (size_t i = startIdx; i < currentTracks.size(); ++i) {
    auto* row = new swui::TrackRow();
    row->setTrack(currentTracks[i], i, [this, i]() {
      auto& eng = switube::YtEngine::getInstance();
      eng.playQueueWithMode(currentTracks, i, eng.isShuffle(), currentTracks.size() == 1);
    });
    row->getFocusEvent()->subscribe([this, i](brls::View*) {
      if (!continuationToken.empty() && !isLoadingMore && i + 5 >= currentTracks.size()) {
        loadMore();
      }
    });
    list->addView(row);
  }

  if (!continuationToken.empty()) {
    scrollSentinel = new swui::ScrollSentinel([this]() {
      loadMore();
    });
    list->addView(scrollSentinel);
  }
}

#pragma once

#include <string>
#include <vector>
#include <functional>
#include <mutex>
#include <atomic>
#include <memory>
#include <chrono>

#include "yt_music_client.hpp"

namespace switube {

enum class PlaybackState {
  Stopped,
  Loading,
  Playing,
  Paused,
  Error
};

enum class YtRepeatMode {
  Off = 0,
  One = 1,
  All = 2
};

struct NowPlayingInfo {
  std::string id;
  std::string title;
  std::string artist;
  std::string album;
  std::string imageUrl;
  uint32_t durationMs = 0;
  uint32_t positionMs = 0;
  float volume = 1.0f;
  bool isFavorite = false;
};

using EngineObserver = std::function<void()>;

class YtEngine {
 public:
  static YtEngine& getInstance();

  bool init();
  void shutdown();

  // Control de reproducción
  void playTrack(const YtTrack& track);
  void playQueue(const std::vector<YtTrack>& tracks, size_t startIndex = 0);
  void playQueueWithMode(const std::vector<YtTrack>& tracks, size_t startIndex, bool shuffled,
                         bool allowRadioSeed = false);
  void playQueueShuffled(const std::vector<YtTrack>& tracks);
  void playPause();
  void next();
  void previous();
  void seekTo(uint32_t positionMs);
  void setVolume(float volume);
  void setShuffle(bool enabled);
  void toggleShuffle();
  bool isShuffle() const { return shuffle_.load(); }
  void setRepeatMode(YtRepeatMode mode);
  void cycleRepeatMode();
  YtRepeatMode getRepeatMode() const { return repeatMode_.load(); }
  void onTrackDeleted(const std::string& trackId);

  // Favoritos y Biblioteca sincronizada
  void toggleFavoriteCurrent();
  bool isFavorite(const std::string& trackId);
  std::vector<YtTrack> getFavorites();
  std::vector<YtTrack> getUserPlaylists();
  void syncAccountLibrary();
  void clearAccountLibrary();
  bool isSyncingLibrary() const { return syncingLibrary_.load(); }
  bool hasMoreFavorites() const;
  bool hasMorePlaylists() const;
  void loadMoreFavorites();
  void loadMorePlaylists();
  bool isLoadingMoreFavorites() const { return loadingMoreFavorites_.load(); }
  bool isLoadingMorePlaylists() const { return loadingMorePlaylists_.load(); }

  // Estado
  PlaybackState getState() const { return state_; }
  NowPlayingInfo getNowPlaying() const;
  std::vector<YtTrack> getQueue() const;

  // Cliente de YouTube Music
  YtMusicClient& getClient() { return client_; }

  // Observadores para actualización de UI
  size_t addObserver(EngineObserver observer);
  void removeObserver(size_t id);

 private:
  YtEngine();
  ~YtEngine();

  void notifyObservers();
  void playQueueIndex(size_t index);
  void playQueueIndexInternal(size_t index, bool isRetry, uint32_t resumePosMs, bool forceHls = false);
  void playbackThreadLoop();
  void loadFavorites();
  void saveFavorites();
  void loadUserPlaylists();
  void saveUserPlaylists();

  YtMusicClient client_;
  PlaybackState state_ = PlaybackState::Stopped;
  NowPlayingInfo nowPlaying_;
  std::vector<YtTrack> originalQueue_;
  std::vector<YtTrack> queue_;
  size_t currentQueueIndex_ = 0;
  std::atomic<bool> shuffle_{false};
  std::atomic<YtRepeatMode> repeatMode_{YtRepeatMode::All};
  std::vector<YtTrack> favorites_;
  std::vector<YtTrack> userPlaylists_;
  std::string likedContinuationToken_;
  std::string playlistsContinuationToken_;
  std::string cachedStreamTrackId_;
  AudioStreamUrl cachedStream_;
  std::atomic<bool> syncingLibrary_{false};
  std::atomic<bool> loadingMoreFavorites_{false};
  std::atomic<bool> loadingMorePlaylists_{false};

  mutable std::recursive_mutex dataMutex_;
  std::vector<std::pair<size_t, EngineObserver>> observers_;
  size_t nextObserverId_ = 1;

  std::atomic<bool> isRunning_{false};
  std::atomic<uint64_t> playRequestGen_{0};
  std::atomic<uint64_t> queueGen_{0};
  std::atomic<int> consecutiveResolveFails_{0};
  std::atomic<int> currentTrackRetries_{0};
  std::atomic<bool> radioSeedInFlight_{false};
  std::atomic<bool> pendingAdvanceAfterRadio_{false};
  std::chrono::steady_clock::time_point positionMeasuredAt_;
  void seedRadioForTrack(const std::string& seedVideoId, uint64_t expectedQueueGen);
};

} // namespace switube

#include "download_manager.hpp"

#include <curl/curl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <borealis.hpp>

#include "NXConsoleLog.h"
#include "thread_helper.hpp"
#include "yt_engine.hpp"

using json = nlohmann::json;

namespace switube {

namespace {

bool fileExists(const std::string& path) {
  if (path.empty()) return false;
  struct stat st{};
  return stat(path.c_str(), &st) == 0 && st.st_size > 0;
}

uint64_t getFileLength(const std::string& path) {
  if (path.empty()) return 0;
  struct stat st{};
  if (stat(path.c_str(), &st) == 0) {
    return static_cast<uint64_t>(st.st_size);
  }
  return 0;
}

struct DownloadWriteCtx {
  std::vector<uint8_t>* vec = nullptr;
  DownloadManager* mgr = nullptr;
  std::string videoId;
  uint64_t expectedTotal = 0;
  int httpStatus = 0;
  uint64_t lastSampleBytes = 0;
  double smoothedBps = 0.0;
  std::chrono::steady_clock::time_point lastUpdate{};
  std::chrono::steady_clock::time_point lastSpeedSample{};
};

static size_t CurlHeaderDownload(char* buffer, size_t size, size_t nitems, void* userp) {
  auto* ctx = static_cast<DownloadWriteCtx*>(userp);
  const size_t total = size * nitems;
  if (ctx && total >= 12 && std::strncmp(buffer, "HTTP/", 5) == 0) {
    const char* sp = std::strchr(buffer, ' ');
    if (sp) {
      ctx->httpStatus = std::atoi(sp + 1);
    }
  }
  return total;
}

static size_t CurlWriteDownload(void* contents, size_t size, size_t nmemb, void* userp) {
  auto* ctx = static_cast<DownloadWriteCtx*>(userp);
  if (!ctx || !ctx->vec) return 0;
  size_t total = size * nmemb;

  // Discard HTTP 4xx/5xx error bodies so HTML never corrupts the audio buffer
  if (ctx->httpStatus >= 400) return total;

  const auto* bytes = static_cast<const uint8_t*>(contents);
  ctx->vec->insert(ctx->vec->end(), bytes, bytes + total);

  if (ctx->mgr) {
    auto now = std::chrono::steady_clock::now();
    const double dt = std::chrono::duration<double>(now - ctx->lastSpeedSample).count();
    if (dt >= 0.25) {
      const uint64_t curBytes = static_cast<uint64_t>(ctx->vec->size());
      const uint64_t delta = (curBytes > ctx->lastSampleBytes) ? (curBytes - ctx->lastSampleBytes) : 0;
      const double instantBps = static_cast<double>(delta) / dt;
      ctx->smoothedBps = (ctx->smoothedBps > 0.0)
                             ? (ctx->smoothedBps * 0.60 + instantBps * 0.40)
                             : instantBps;
      ctx->lastSampleBytes = curBytes;
      ctx->lastSpeedSample = now;
    }

    if (now - ctx->lastUpdate >= std::chrono::milliseconds(350)) {
      ctx->lastUpdate = now;
      float frac = 0.01f;
      if (ctx->expectedTotal > 0) {
        frac = static_cast<float>(ctx->vec->size()) / static_cast<float>(ctx->expectedTotal);
        if (frac > 0.99f) frac = 0.99f;
      }
      ctx->mgr->updateProgress(ctx->videoId, frac, ctx->smoothedBps);
    }
  }
  return total;
}

static size_t CurlWriteVector(void* contents, size_t size, size_t nmemb, void* userp) {
  auto* vec = static_cast<std::vector<uint8_t>*>(userp);
  if (!vec) return 0;
  size_t total = size * nmemb;
  const auto* bytes = static_cast<const uint8_t*>(contents);
  vec->insert(vec->end(), bytes, bytes + total);
  return total;
}

} // namespace

DownloadManager& DownloadManager::getInstance() {
  static DownloadManager instance;
  return instance;
}

bool DownloadManager::init() {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  mkdir("/config", 0755);
  mkdir("/config/Switube", 0755);
  mkdir("/config/Switube/downloads", 0755);
  mkdir("sdmc:/config", 0755);
  mkdir("sdmc:/config/Switube", 0755);
  mkdir("sdmc:/config/Switube/downloads", 0755);

  loadIndex();
  nxlog::pushf("DownloadManager initialized: %zu downloaded songs", downloads_.size());
  return true;
}

void DownloadManager::loadIndex() {
  std::ifstream file(indexPath_);
  if (!file.is_open()) {
    file.open("sdmc:" + indexPath_);
  }
  if (!file.is_open()) return;

  try {
    json j;
    file >> j;
    file.close();

    bool needsResave = false;
    downloads_.clear();

    if (j.is_array()) {
      for (const auto& item : j) {
        DownloadedSong song;
        song.id = item.value("id", "");
        song.title = item.value("title", "");
        song.artist = item.value("artist", "");
        song.album = item.value("album", "");
        song.durationMs = item.value("durationMs", 0u);
        song.audioPath = item.value("audioPath", "");
        song.imagePath = item.value("imagePath", "");
        song.imageUrl = item.value("imageUrl", "");
        song.fileSize = item.value("fileSize", uint64_t{0});
        song.downloadedAt = item.value("downloadedAt", uint64_t{0});

        if (song.id.empty() || song.audioPath.empty()) continue;

        // Verify that the file actually exists
        if (fileExists(song.audioPath) || fileExists("sdmc:" + song.audioPath)) {
          if (song.fileSize == 0) {
            song.fileSize = getFileLength(song.audioPath);
            if (song.fileSize == 0) song.fileSize = getFileLength("sdmc:" + song.audioPath);
          }
          downloads_[song.id] = song;
        } else {
          nxlog::pushf("DownloadManager: local file missing for '%s', dropping from index", song.id.c_str());
          needsResave = true;
        }
      }
    }

    if (needsResave) {
      saveIndex();
    }
  } catch (const std::exception& e) {
    nxlog::pushf("DownloadManager: error reading index: %s", e.what());
  }
}

void DownloadManager::saveIndex() {
  try {
    json arr = json::array();
    for (const auto& [_, song] : downloads_) {
      arr.push_back({
          {"id", song.id},
          {"title", song.title},
          {"artist", song.artist},
          {"album", song.album},
          {"durationMs", song.durationMs},
          {"audioPath", song.audioPath},
          {"imagePath", song.imagePath},
          {"imageUrl", song.imageUrl},
          {"fileSize", song.fileSize},
          {"downloadedAt", song.downloadedAt}
      });
    }

    std::ofstream file(indexPath_, std::ios::trunc);
    if (!file.is_open()) {
      file.open("sdmc:" + indexPath_, std::ios::trunc);
    }
    if (file.is_open()) {
      file << arr.dump(2);
      file.close();
    }
  } catch (const std::exception& e) {
    nxlog::pushf("DownloadManager: error saving index: %s", e.what());
  }
}

bool DownloadManager::isDownloaded(const std::string& videoId) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto it = downloads_.find(videoId);
  if (it == downloads_.end()) return false;
  return fileExists(it->second.audioPath) || fileExists("sdmc:" + it->second.audioPath);
}

bool DownloadManager::isDownloading(const std::string& videoId) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  return activeProgress_.find(videoId) != activeProgress_.end();
}

void DownloadManager::clearActiveDownloadLocked(const std::string& videoId) {
  activeProgress_.erase(videoId);
  activeSpeed_.erase(videoId);
}

float DownloadManager::getProgress(const std::string& videoId) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto it = activeProgress_.find(videoId);
  if (it != activeProgress_.end()) {
    return it->second;
  }
  return isDownloaded(videoId) ? 1.0f : 0.0f;
}

double DownloadManager::getSpeedBytesPerSec(const std::string& videoId) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto it = activeSpeed_.find(videoId);
  return (it != activeSpeed_.end()) ? it->second : 0.0;
}

bool DownloadManager::getActiveDownloadSummary(float& outFraction, double& outSpeedBps, size_t& outCount) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  outCount = activeProgress_.size();
  if (outCount == 0) {
    outFraction = 0.0f;
    outSpeedBps = 0.0;
    return false;
  }
  double totalSpeed = 0.0;
  float totalFrac = 0.0f;
  for (const auto& [id, frac] : activeProgress_) {
    totalFrac += frac;
    auto sit = activeSpeed_.find(id);
    if (sit != activeSpeed_.end()) totalSpeed += sit->second;
  }
  outFraction = totalFrac / static_cast<float>(outCount);
  outSpeedBps = totalSpeed;
  return true;
}

void DownloadManager::updateProgress(const std::string& videoId, float fraction, double speedBps) {
  {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    activeProgress_[videoId] = fraction;
    if (speedBps >= 0.0) {
      activeSpeed_[videoId] = speedBps;
    }
  }
  notifyObservers();
}

std::string DownloadManager::formatSpeed(double bytesPerSec) {
  char buf[48];
  if (bytesPerSec >= 1024.0 * 1024.0) {
    std::snprintf(buf, sizeof(buf), "%.1f MB/s", bytesPerSec / (1024.0 * 1024.0));
  } else if (bytesPerSec >= 1024.0) {
    std::snprintf(buf, sizeof(buf), "%.0f KB/s", bytesPerSec / 1024.0);
  } else if (bytesPerSec > 0.0) {
    std::snprintf(buf, sizeof(buf), "%.0f B/s", bytesPerSec);
  } else {
    return "...";
  }
  return std::string(buf);
}

std::string DownloadManager::getDownloadedAudioPath(const std::string& videoId) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto it = downloads_.find(videoId);
  if (it != downloads_.end()) {
    if (fileExists(it->second.audioPath)) return it->second.audioPath;
    std::string sdmcPath = "sdmc:" + it->second.audioPath;
    if (fileExists(sdmcPath)) return sdmcPath;
  }
  return "";
}

std::string DownloadManager::getDownloadedImagePath(const std::string& videoId) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  auto it = downloads_.find(videoId);
  if (it != downloads_.end() && !it->second.imagePath.empty()) {
    if (fileExists(it->second.imagePath)) return it->second.imagePath;
    std::string sdmcPath = "sdmc:" + it->second.imagePath;
    if (fileExists(sdmcPath)) return sdmcPath;
  }
  std::string defaultImg = downloadsDir_ + "/" + videoId + ".jpg";
  if (fileExists(defaultImg)) return defaultImg;
  std::string sdmcDefaultImg = "sdmc:" + defaultImg;
  if (fileExists(sdmcDefaultImg)) return sdmcDefaultImg;
  return "";
}

std::vector<DownloadedSong> DownloadManager::getDownloadedSongs() {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  std::vector<DownloadedSong> list;
  list.reserve(downloads_.size());
  for (const auto& [_, song] : downloads_) {
    list.push_back(song);
  }
  return list;
}

std::vector<YtTrack> DownloadManager::getDownloadedAsTracks() {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  std::vector<YtTrack> list;
  list.reserve(downloads_.size());
  for (const auto& [_, song] : downloads_) {
    YtTrack t;
    t.id = song.id;
    t.title = song.title;
    t.artist = song.artist;
    t.album = song.album;
    t.durationMs = song.durationMs;
    std::string localImg = getDownloadedImagePath(song.id);
    t.imageUrl = !localImg.empty() ? localImg : song.imageUrl;
    list.push_back(t);
  }
  return list;
}

size_t DownloadManager::getDownloadCount() {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  return downloads_.size();
}

uint64_t DownloadManager::getTotalDownloadedBytes() {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  uint64_t total = 0;
  for (const auto& [_, s] : downloads_) {
    total += s.fileSize;
  }
  return total;
}

bool DownloadManager::deleteDownload(const std::string& videoId) {
  if (videoId.empty()) return false;
  std::string idCopy = videoId;

  // Si la canción que se va a eliminar se está reproduciendo, detenerla antes de borrar el archivo
  YtEngine::getInstance().onTrackDeleted(idCopy);

  {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto it = downloads_.find(idCopy);
    if (it == downloads_.end()) return false;

    const auto song = it->second;
    unlink(song.audioPath.c_str());
    unlink(("sdmc:" + song.audioPath).c_str());
    if (!song.imagePath.empty()) {
      unlink(song.imagePath.c_str());
      unlink(("sdmc:" + song.imagePath).c_str());
    }

    downloads_.erase(it);
    clearActiveDownloadLocked(idCopy);
    saveIndex();
  }
  notifyObservers();
  nxlog::pushf("DownloadManager: deleted download '%s'", idCopy.c_str());
  return true;
}

bool DownloadManager::startDownload(const YtTrack& track, std::function<void(bool)> onComplete) {
  if (track.id.empty()) return false;

  auto safeComplete = [onComplete](bool success) {
    if (onComplete) {
      brls::sync([onComplete, success]() {
        onComplete(success);
      });
    }
  };

  {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (isDownloaded(track.id)) {
      nxlog::pushf("DownloadManager: '%s' is already downloaded", track.id.c_str());
      safeComplete(true);
      return false;
    }
    if (isDownloading(track.id)) {
      nxlog::pushf("DownloadManager: '%s' is already downloading", track.id.c_str());
      return false;
    }

    activeProgress_[track.id] = 0.01f;
    activeSpeed_[track.id] = 0.0;
  }
  notifyObservers();

  launchWorkerWithStack([this, track, safeComplete]() {
    try {
      const auto dlStartTp = std::chrono::steady_clock::now();
      nxlog::pushf("DownloadManager: starting download for '%s' ('%s')...",
                   track.id.c_str(), track.title.c_str());

      // 1. Resolve Audio Stream
      YtMusicClient client;
      AudioStreamUrl stream;
      bool ok = client.resolveAudioStream(track.id, stream, 0);
      if (!ok || stream.url.empty()) {
        nxlog::pushf("DownloadManager: failed to resolve audio stream for '%s'", track.id.c_str());
        {
          std::lock_guard<std::recursive_mutex> lock(mutex_);
          clearActiveDownloadLocked(track.id);
        }
        notifyObservers();
        safeComplete(false);
        return;
      }

      std::string ext = (stream.codec == "opus") ? ".opus" : ".m4a";
      std::string finalAudioPath = downloadsDir_ + "/" + track.id + ext;
      std::string finalImagePath = downloadsDir_ + "/" + track.id + ".jpg";

      // 2. Fetch Audio into RAM buffer using bounded 512 KiB Range chunks (exact YtAudioPlayer pattern).
      // googlevideo throttles unbounded GETs to ~50 KB/s playback bitrate, whereas bounded Range chunks
      // download at full burst speed (350-900+ KB/s, 10x+ faster).
      std::vector<uint8_t> audioData;
      if (stream.contentLength > 0) {
        audioData.reserve(stream.contentLength + 32 * 1024);
      } else {
        audioData.reserve(3 * 1024 * 1024);
      }

      CURL* curl = curl_easy_init();
      if (!curl) {
        nxlog::push("DownloadManager: curl_easy_init failed");
        {
          std::lock_guard<std::recursive_mutex> lock(mutex_);
          clearActiveDownloadLocked(track.id);
        }
        notifyObservers();
        safeComplete(false);
        return;
      }

      DownloadWriteCtx writeCtx;
      writeCtx.vec = &audioData;
      writeCtx.mgr = this;
      writeCtx.videoId = track.id;
      writeCtx.expectedTotal = stream.contentLength > 0 ? stream.contentLength : (3 * 1024 * 1024);
      writeCtx.lastUpdate = std::chrono::steady_clock::now();
      writeCtx.lastSpeedSample = writeCtx.lastUpdate;

      uint64_t totalContentLen = stream.contentLength;
      constexpr uint64_t kChunkBytes = 512 * 1024;
      bool downloadFailed = false;

      std::string streamUa = stream.userAgent;
      std::string streamOrigin = stream.origin;
      if (streamUa.empty()) {
        resolveStreamHeadersForUrl(stream.url, streamUa, streamOrigin);
      }
      std::string savedHlsManifestUrl = stream.hlsManifestUrl;
      std::string savedHlsTrackId = stream.audioTrackId;
      std::string savedHlsUa = streamUa;

      int retries = 0;
      int urlRefreshCount = 0;
      bool useRangeParam = false;
      bool sawHttp403 = false;
      constexpr int kMaxRetries = 5;
      constexpr int kMaxUrlRefreshes = 2;

      while (true) {
        if (totalContentLen > 0 && audioData.size() >= totalContentLen) {
          break;
        }

        curl_easy_reset(curl);

        std::string reqUrl = stream.url;
        std::string uaHdr = "User-Agent: " + streamUa;
        struct curl_slist* headers = nullptr;
        if (totalContentLen > 0) {
          const uint64_t offset = static_cast<uint64_t>(audioData.size());
          uint64_t endByte = offset + kChunkBytes - 1;
          if (endByte >= totalContentLen) {
            endByte = totalContentLen - 1;
          }
          if (useRangeParam) {
            reqUrl = appendRangeQueryParam(stream.url, offset, endByte);
          } else {
            std::string rangeHdr = "Range: bytes=" + std::to_string(offset) + "-" + std::to_string(endByte);
            headers = curl_slist_append(headers, rangeHdr.c_str());
          }
        }
        headers = curl_slist_append(headers, uaHdr.c_str());
        if (!streamOrigin.empty()) {
          std::string originHdr = "Origin: " + streamOrigin;
          std::string refererHdr = "Referer: " + streamOrigin + "/";
          headers = curl_slist_append(headers, originHdr.c_str());
          headers = curl_slist_append(headers, refererHdr.c_str());
        }

        writeCtx.httpStatus = 0;
        curl_easy_setopt(curl, CURLOPT_URL, reqUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 18000L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 8L);
        curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, CurlHeaderDownload);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &writeCtx);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteDownload);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &writeCtx);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

        const size_t beforeBytes = audioData.size();
        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_slist_free_all(headers);

        const size_t afterBytes = audioData.size();
        const size_t received = (afterBytes > beforeBytes) ? (afterBytes - beforeBytes) : 0;

        if (httpCode == 416) {
          if (totalContentLen > 0 && afterBytes + 1024 < totalContentLen) {
            downloadFailed = true;
          }
          break;
        }

        if (res == CURLE_OK && (httpCode == 206 || httpCode == 200)) {
          if (totalContentLen == 0) {
            break;
          }
          if (received > 0) {
            retries = 0;
            if (afterBytes >= totalContentLen) {
              break;
            }
            continue;
          }
        }

        // First HTTP 403 fallback: retry the same chunk using &range=a-b query param instead of Range header
        if (httpCode == 403 && totalContentLen > 0 && !useRangeParam) {
          sawHttp403 = true;
          useRangeParam = true;
          nxlog::pushf("DownloadManager: HTTP 403 with Range header at %zu/%llu, retrying with &range= query param",
                       audioData.size(), static_cast<unsigned long long>(totalContentLen));
          continue;
        }
        if (httpCode == 403) {
          sawHttp403 = true;
          // If both Range header and &range= failed with HTTP 403 and we already have an HLS VOD
          // manifest, skip slow IOS/ANDROID_VR rotations and retries and jump straight to HLS.
          if (useRangeParam && !savedHlsManifestUrl.empty()) {
            nxlog::pushf("DownloadManager: HTTP 403 with &range= at %zu/%llu, jumping straight to HLS fallback",
                         audioData.size(), static_cast<unsigned long long>(totalContentLen));
            downloadFailed = true;
            break;
          }
        }

        // Auto-re-resolve with next InnerTube client (VISIONOS -> IOS -> ANDROID_VR) on HTTP 403/404/410
        if ((httpCode == 403 || httpCode == 404 || httpCode == 410) &&
            urlRefreshCount < kMaxUrlRefreshes) {
          urlRefreshCount++;
          retries = 0;
          useRangeParam = false;
          nxlog::pushf("DownloadManager: HTTP %ld at %zu/%llu, rotating client (%d/%d)...",
                       httpCode, audioData.size(),
                       static_cast<unsigned long long>(totalContentLen),
                       urlRefreshCount, kMaxUrlRefreshes);
          std::this_thread::sleep_for(std::chrono::milliseconds(300 * urlRefreshCount));
          AudioStreamUrl freshStream;
          if (client.resolveAudioStream(track.id, freshStream, urlRefreshCount) && !freshStream.url.empty()) {
            const uint64_t prevLen = totalContentLen;
            if (!freshStream.hlsManifestUrl.empty()) {
              savedHlsManifestUrl = freshStream.hlsManifestUrl;
              savedHlsTrackId = freshStream.audioTrackId;
              savedHlsUa = freshStream.userAgent;
            }
            stream = std::move(freshStream);
            totalContentLen = stream.contentLength;
            writeCtx.expectedTotal = totalContentLen > 0 ? totalContentLen : (3 * 1024 * 1024);
            streamUa = stream.userAgent;
            streamOrigin = stream.origin;
            if (streamUa.empty()) {
              resolveStreamHeadersForUrl(stream.url, streamUa, streamOrigin);
            }
            if (prevLen > 0 && totalContentLen != prevLen) {
              audioData.clear();
              writeCtx.lastSampleBytes = 0;
            }
            continue;
          }
        }

        if ((httpCode == 206 || httpCode == 200) && received > 0 && totalContentLen > 0 && afterBytes < totalContentLen) {
          retries = 0;
          continue;
        }

        retries++;
        nxlog::pushf("DownloadManager: chunk failed at %zu/%llu (curl=%d, HTTP=%ld, retry=%d/%d)",
                     audioData.size(), static_cast<unsigned long long>(totalContentLen),
                     res, httpCode, retries, kMaxRetries);
        if (retries >= kMaxRetries) {
          downloadFailed = true;
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250 * retries));
      }

      if (!downloadFailed && totalContentLen > 0 && audioData.size() != totalContentLen) {
        nxlog::pushf("DownloadManager: size mismatch for '%s' (%zu vs %llu)",
                     track.id.c_str(), audioData.size(),
                     static_cast<unsigned long long>(totalContentLen));
        downloadFailed = true;
      }

      // HLS fallback (Aeri pattern): when progressive googlevideo URLs get cut with HTTP 403,
      // fetch VOD HLS itag 234 (AAC-LC) segments in parallel (3 workers), strip leading ID3v2 headers,
      // and save as pure ADTS .aac.
      if (downloadFailed && sawHttp403 && !savedHlsManifestUrl.empty()) {
        nxlog::pushf("DownloadManager: progressive download hit HTTP 403 for '%s', falling back to HLS itag 234...",
                     track.id.c_str());
        std::vector<std::string> segments;
        uint32_t hlsDurMs = 0;
        if (YtMusicClient::resolveHlsAudioSegments(savedHlsManifestUrl, savedHlsUa, segments, hlsDurMs, savedHlsTrackId) &&
            !segments.empty()) {
          struct HlsBatchState {
            std::vector<std::string> segments;
            std::string ua;
            std::vector<std::vector<uint8_t>> segData;
            std::atomic<size_t> nextIdx{0};
            std::atomic<size_t> completedSegs{0};
            std::atomic<uint64_t> totalBytes{0};
            std::atomic<bool> failed{false};
            std::atomic<int> doneWorkers{0};
            std::mutex mtx;
            std::condition_variable cv;
          };

          const size_t totalSegs = segments.size();
          const size_t workerCount = std::min<size_t>(3, totalSegs);
          auto batch = std::make_shared<HlsBatchState>();
          batch->segments = std::move(segments);
          batch->ua = savedHlsUa;
          batch->segData.resize(totalSegs);

          int launched = 0;
          for (size_t w = 0; w < workerCount; ++w) {
            if (isAppShuttingDown()) {
              batch->failed.store(true);
              break;
            }
            launched++;
            launchWorkerWithStack([batch]() {
              CURL* wCurl = curl_easy_init();
              std::vector<uint8_t> segBuf;
              segBuf.reserve(160 * 1024);
              DownloadWriteCtx segCtx;
              segCtx.vec = &segBuf;
              segCtx.mgr = nullptr;

              while (!batch->failed.load() && !isAppShuttingDown()) {
                const size_t idx = batch->nextIdx.fetch_add(1);
                if (idx >= batch->segments.size()) break;

                bool segOk = false;
                for (int attempt = 0; attempt < 4 && !batch->failed.load() && !isAppShuttingDown(); ++attempt) {
                  if (!wCurl) {
                    wCurl = curl_easy_init();
                    if (!wCurl) break;
                  } else {
                    curl_easy_reset(wCurl);
                  }
                  segBuf.clear();
                  segCtx.httpStatus = 0;
                  std::string uaHdr = "User-Agent: " + batch->ua;
                  struct curl_slist* headers = nullptr;
                  headers = curl_slist_append(headers, uaHdr.c_str());

                  curl_easy_setopt(wCurl, CURLOPT_URL, batch->segments[idx].c_str());
                  curl_easy_setopt(wCurl, CURLOPT_HTTPHEADER, headers);
                  curl_easy_setopt(wCurl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
                  curl_easy_setopt(wCurl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
                  curl_easy_setopt(wCurl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
                  curl_easy_setopt(wCurl, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
                  curl_easy_setopt(wCurl, CURLOPT_TIMEOUT_MS, 18000L);
                  curl_easy_setopt(wCurl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
                  curl_easy_setopt(wCurl, CURLOPT_LOW_SPEED_TIME, 8L);
                  curl_easy_setopt(wCurl, CURLOPT_TCP_NODELAY, 1L);
                  curl_easy_setopt(wCurl, CURLOPT_FOLLOWLOCATION, 1L);
                  curl_easy_setopt(wCurl, CURLOPT_NOSIGNAL, 1L);
                  curl_easy_setopt(wCurl, CURLOPT_HEADERFUNCTION, CurlHeaderDownload);
                  curl_easy_setopt(wCurl, CURLOPT_HEADERDATA, &segCtx);
                  curl_easy_setopt(wCurl, CURLOPT_WRITEFUNCTION, CurlWriteDownload);
                  curl_easy_setopt(wCurl, CURLOPT_WRITEDATA, &segCtx);
                  curl_easy_setopt(wCurl, CURLOPT_SSL_VERIFYPEER, 0L);
                  curl_easy_setopt(wCurl, CURLOPT_SSL_VERIFYHOST, 0L);

                  CURLcode res = curl_easy_perform(wCurl);
                  long httpCode = 0;
                  curl_easy_getinfo(wCurl, CURLINFO_RESPONSE_CODE, &httpCode);
                  curl_slist_free_all(headers);

                  if (res == CURLE_OK && httpCode == 200 && !segBuf.empty()) {
                    size_t off = stripId3v2Header(segBuf.data(), segBuf.size());
                    if (off < segBuf.size()) {
                      batch->segData[idx].assign(segBuf.begin() + static_cast<ptrdiff_t>(off), segBuf.end());
                      batch->totalBytes.fetch_add(static_cast<uint64_t>(batch->segData[idx].size()));
                    }
                    batch->completedSegs.fetch_add(1);
                    segOk = true;
                    break;
                  }
                  nxlog::pushf("DownloadManager: HLS seg %zu/%zu failed (curl=%d, HTTP=%ld, retry=%d/4)",
                               idx + 1, batch->segments.size(), res, httpCode, attempt + 1);
                  curl_easy_cleanup(wCurl);
                  wCurl = nullptr;
                  std::this_thread::sleep_for(std::chrono::milliseconds(200 * (attempt + 1)));
                }
                if (!segOk) {
                  batch->failed.store(true);
                  break;
                }
              }

              if (wCurl) {
                curl_easy_cleanup(wCurl);
              }
              {
                std::lock_guard<std::mutex> lock(batch->mtx);
                batch->doneWorkers.fetch_add(1);
              }
              batch->cv.notify_all();
            }, 256 * 1024);
          }

          auto hlsSpeedTp = std::chrono::steady_clock::now();
          uint64_t lastSpeedBytes = 0;
          double hlsBps = 0.0;
          {
            std::unique_lock<std::mutex> lock(batch->mtx);
            while (batch->doneWorkers.load() < launched && !isAppShuttingDown()) {
              batch->cv.wait_for(lock, std::chrono::milliseconds(350));
              auto now = std::chrono::steady_clock::now();
              const double dt = std::chrono::duration<double>(now - hlsSpeedTp).count();
              const uint64_t curBytes = batch->totalBytes.load();
              if (dt >= 0.25) {
                const double instantBps = static_cast<double>(curBytes - lastSpeedBytes) / dt;
                hlsBps = (hlsBps > 0.0) ? (hlsBps * 0.60 + instantBps * 0.40) : instantBps;
                lastSpeedBytes = curBytes;
                hlsSpeedTp = now;
              }
              float frac = static_cast<float>(batch->completedSegs.load()) / static_cast<float>(totalSegs);
              if (frac > 0.99f) frac = 0.99f;
              lock.unlock();
              updateProgress(track.id, frac, hlsBps);
              lock.lock();
            }
          }

          const bool hlsOk = !batch->failed.load() && !isAppShuttingDown() &&
                             batch->doneWorkers.load() == launched &&
                             batch->completedSegs.load() == totalSegs;
          if (hlsOk) {
            audioData.clear();
            audioData.reserve(static_cast<size_t>(batch->totalBytes.load()) + 4096);
            for (size_t i = 0; i < totalSegs; ++i) {
              if (!batch->segData[i].empty()) {
                audioData.insert(audioData.end(), batch->segData[i].begin(), batch->segData[i].end());
                std::vector<uint8_t>().swap(batch->segData[i]);
              }
            }
            if (!audioData.empty()) {
              downloadFailed = false;
              ext = ".aac";
              finalAudioPath = downloadsDir_ + "/" + track.id + ext;
              if (hlsDurMs > 0) stream.approxDurationMs = hlsDurMs;
              nxlog::pushf("DownloadManager: HLS fallback succeeded for '%s' (%zu segments, %d workers, %zu bytes)",
                           track.id.c_str(), totalSegs, launched, audioData.size());
            }
          }
        }
      }

      curl_easy_cleanup(curl);

      if (downloadFailed || audioData.empty()) {
        nxlog::pushf("DownloadManager: audio download failed for '%s' (bytes: %zu)",
                     track.id.c_str(), audioData.size());
        {
          std::lock_guard<std::recursive_mutex> lock(mutex_);
          clearActiveDownloadLocked(track.id);
        }
        notifyObservers();
        safeComplete(false);
        return;
      }

      // Write audio to SD card atomically in a single flush
      unlink(finalAudioPath.c_str());
      unlink(("sdmc:" + finalAudioPath).c_str());

      FILE* fp = fopen(finalAudioPath.c_str(), "wb");
      if (!fp) {
        fp = fopen(("sdmc:" + finalAudioPath).c_str(), "wb");
      }
      if (!fp) {
        nxlog::pushf("DownloadManager: cannot create destination file '%s'", finalAudioPath.c_str());
        {
          std::lock_guard<std::recursive_mutex> lock(mutex_);
          activeProgress_.erase(track.id);
        }
        notifyObservers();
        safeComplete(false);
        return;
      }

      size_t written = fwrite(audioData.data(), 1, audioData.size(), fp);
      fclose(fp);

      if (written != audioData.size()) {
        nxlog::pushf("DownloadManager: incomplete file write (%zu of %zu)", written, audioData.size());
        unlink(finalAudioPath.c_str());
        unlink(("sdmc:" + finalAudioPath).c_str());
        {
          std::lock_guard<std::recursive_mutex> lock(mutex_);
          activeProgress_.erase(track.id);
        }
        notifyObservers();
        safeComplete(false);
        return;
      }

      // 3. Download Thumbnail into memory buffer then write to disk
      if (!track.imageUrl.empty()) {
        std::vector<uint8_t> imgData;
        imgData.reserve(128 * 1024);
        CURL* imgCurl = curl_easy_init();
        if (imgCurl) {
          curl_easy_setopt(imgCurl, CURLOPT_URL, track.imageUrl.c_str());
          curl_easy_setopt(imgCurl, CURLOPT_WRITEFUNCTION, CurlWriteVector);
          curl_easy_setopt(imgCurl, CURLOPT_WRITEDATA, &imgData);
          curl_easy_setopt(imgCurl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
          curl_easy_setopt(imgCurl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
          curl_easy_setopt(imgCurl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
          curl_easy_setopt(imgCurl, CURLOPT_NOSIGNAL, 1L);
          curl_easy_setopt(imgCurl, CURLOPT_FOLLOWLOCATION, 1L);
          curl_easy_setopt(imgCurl, CURLOPT_SSL_VERIFYPEER, 0L);
          curl_easy_setopt(imgCurl, CURLOPT_SSL_VERIFYHOST, 0L);
          curl_easy_setopt(imgCurl, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
          curl_easy_setopt(imgCurl, CURLOPT_TIMEOUT_MS, 15000L);
          CURLcode imgRes = curl_easy_perform(imgCurl);
          curl_easy_cleanup(imgCurl);

          if (imgRes == CURLE_OK && !imgData.empty()) {
            unlink(finalImagePath.c_str());
            unlink(("sdmc:" + finalImagePath).c_str());
            FILE* imgFp = fopen(finalImagePath.c_str(), "wb");
            if (!imgFp) imgFp = fopen(("sdmc:" + finalImagePath).c_str(), "wb");
            if (imgFp) {
              fwrite(imgData.data(), 1, imgData.size(), imgFp);
              fclose(imgFp);
            }
          }
        }
      }

      // 4. Save metadata
      uint64_t fileSize = getFileLength(finalAudioPath);
      if (fileSize == 0) fileSize = getFileLength("sdmc:" + finalAudioPath);

      DownloadedSong ds;
      ds.id = track.id;
      ds.title = track.title;
      ds.artist = track.artist;
      ds.album = track.album;
      ds.durationMs = track.durationMs > 0 ? track.durationMs : stream.approxDurationMs;
      ds.audioPath = finalAudioPath;
      ds.imagePath = fileExists(finalImagePath) ? finalImagePath : (fileExists("sdmc:" + finalImagePath) ? "sdmc:" + finalImagePath : "");
      ds.imageUrl = track.imageUrl;
      ds.fileSize = fileSize;
      ds.downloadedAt = static_cast<uint64_t>(time(nullptr));

      {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        downloads_[track.id] = ds;
        clearActiveDownloadLocked(track.id);
        saveIndex();
      }

      const double elapsedSec = std::max(0.001, std::chrono::duration<double>(std::chrono::steady_clock::now() - dlStartTp).count());
      nxlog::pushf("DownloadManager: SUCCESS downloading '%s' (%llu bytes in %.1fs, %s)",
                   track.title.c_str(), static_cast<unsigned long long>(fileSize),
                   elapsedSec, formatSpeed(static_cast<double>(fileSize) / elapsedSec).c_str());
      notifyObservers();
      safeComplete(true);

    } catch (const std::exception& e) {
      nxlog::pushf("DownloadManager exception: %s", e.what());
      {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        activeProgress_.erase(track.id);
      }
      notifyObservers();
      safeComplete(false);
    } catch (...) {
      nxlog::push("DownloadManager unknown fatal exception");
      {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        activeProgress_.erase(track.id);
      }
      notifyObservers();
      safeComplete(false);
    }
  }, 1024 * 1024);

  return true;
}

size_t DownloadManager::addObserver(std::function<void()> observer) {
  std::lock_guard<std::mutex> lock(obsMutex_);
  size_t id = nextObserverId_++;
  observers_[id] = std::move(observer);
  return id;
}

void DownloadManager::removeObserver(size_t id) {
  std::lock_guard<std::mutex> lock(obsMutex_);
  observers_.erase(id);
}

void DownloadManager::notifyObservers() {
  std::vector<std::function<void()>> callbacks;
  {
    std::lock_guard<std::mutex> lock(obsMutex_);
    callbacks.reserve(observers_.size());
    for (const auto& [_, cb] : observers_) {
      if (cb) callbacks.push_back(cb);
    }
  }

  // Despachar siempre en el hilo de UI de Borealis para evitar race conditions y crasheos
  brls::sync([cbs = std::move(callbacks)]() {
    for (const auto& cb : cbs) {
      try {
        if (cb) cb();
      } catch (...) {}
    }
  });
}

} // namespace switube

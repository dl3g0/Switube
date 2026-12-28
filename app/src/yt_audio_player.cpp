#include "yt_audio_player.hpp"

#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <curl/curl.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
}

#include "NXAudioSink.h"
#include "NXConsoleLog.h"
#include "thread_helper.hpp"
#include "yt_music_client.hpp"

namespace switube {

namespace {

#ifdef SWITUBE_BACKGROUND_SERVICE
constexpr size_t AVIO_BUFFER_SIZE = 8 * 1024;
alignas(0x1000) uint8_t s_audioDecoderStack[128 * 1024];
#else
constexpr size_t AVIO_BUFFER_SIZE = 32 * 1024;
#endif
constexpr size_t CHUNK_SIZE = 512 * 1024; // 512 KiB per HTTP range

struct BufferReader {
  std::vector<uint8_t> buffer;
  size_t readPos = 0;
  FILE* localFp = nullptr;
  long localFileSize = 0;
  std::atomic<bool> isDownloading{true};
  std::atomic<bool> downloadFailed{false};
  std::atomic<bool> hadHttp403{false};
  std::atomic<bool> isHls{false};
  std::atomic<uint32_t> hlsBufferedMs{0};
  std::shared_ptr<std::atomic<bool>> stopToken;
  std::mutex mutex;

  ~BufferReader() {
    if (localFp) {
      fclose(localFp);
      localFp = nullptr;
    }
  }
};

struct ChunkWriteCtx {
  BufferReader* reader = nullptr;
  long httpStatus = 0;
  std::vector<uint8_t>* scratch = nullptr;
};

size_t CurlHeaderStatus(char* buffer, size_t size, size_t nitems, void* userp) {
  size_t total = size * nitems;
  auto* ctx = static_cast<ChunkWriteCtx*>(userp);
  if (total >= 7 && std::strncmp(buffer, "HTTP/", 5) == 0) {
    const char* sp = static_cast<const char*>(std::memchr(buffer, ' ', total));
    if (sp) {
      ctx->httpStatus = std::strtol(sp + 1, nullptr, 10);
    }
  }
  return total;
}

size_t CurlChunkWrite(void* contents, size_t size, size_t nmemb, void* userp) {
  auto* ctx = static_cast<ChunkWriteCtx*>(userp);
  auto* reader = ctx->reader;
  if (reader->stopToken && reader->stopToken->load()) {
    return 0; // Aborta curl inmediatamente
  }
  size_t total = size * nmemb;
  // Nunca contaminar el buffer de audio con páginas HTML/error (ej. HTTP 403/404/503)
  if (ctx->httpStatus != 0 && ctx->httpStatus != 200 && ctx->httpStatus != 206) {
    return total;
  }
  const auto* bytes = static_cast<const uint8_t*>(contents);
  if (ctx->scratch) {
    ctx->scratch->insert(ctx->scratch->end(), bytes, bytes + total);
    return total;
  }
  {
    std::lock_guard<std::mutex> lock(reader->mutex);
    reader->buffer.insert(reader->buffer.end(), bytes, bytes + total);
  }
  return total;
}

int AvioRead(void* opaque, uint8_t* buf, int buf_size) {
  auto* reader = static_cast<BufferReader*>(opaque);
  while (!reader->stopToken->load()) {
    {
      std::lock_guard<std::mutex> lock(reader->mutex);
      if (reader->localFp) {
        size_t n = fread(buf, 1, static_cast<size_t>(buf_size), reader->localFp);
        if (n > 0) {
          reader->readPos += n;
          return static_cast<int>(n);
        }
        return AVERROR_EOF;
      }
      if (reader->readPos < reader->buffer.size()) {
        int avail = static_cast<int>(reader->buffer.size() - reader->readPos);
        int toRead = std::min(buf_size, avail);
        std::memcpy(buf, reader->buffer.data() + reader->readPos, toRead);
        reader->readPos += toRead;
        return toRead;
      }
    }
    if (reader->downloadFailed.load()) {
      return AVERROR(EIO);
    }
    if (!reader->isDownloading.load()) {
      return AVERROR_EOF;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return AVERROR_EXIT;
}

int64_t AvioSeek(void* opaque, int64_t offset, int whence) {
  auto* reader = static_cast<BufferReader*>(opaque);
  std::lock_guard<std::mutex> lock(reader->mutex);

  // IMPORTANTE: Para streams WebM/Opus de YouTube, NUNCA devolver el tamaño estático en AVSEEK_SIZE.
  // Si FFmpeg recibe el tamaño total, asume que es un archivo estático indexado e intenta
  // hacer seek al final del buffer buscando Cues/Index, alcanzando EOF prematuramente y
  // deteniendo la reproducción a los pocos segundos. Devolver -1 garantiza reproducción secuencial fluida.
  if (whence & AVSEEK_SIZE) {
    return -1;
  }

  int baseWhence = whence & ~AVSEEK_FORCE;

  if (reader->localFp) {
    if (baseWhence != SEEK_SET && baseWhence != SEEK_CUR && baseWhence != SEEK_END) {
      return -1;
    }
    if (fseek(reader->localFp, static_cast<long>(offset), baseWhence) != 0) {
      return -1;
    }
    long pos = ftell(reader->localFp);
    if (pos < 0) return -1;
    reader->readPos = static_cast<size_t>(pos);
    return pos;
  }

  int64_t newPos = 0;
  if (baseWhence == SEEK_SET) {
    newPos = offset;
  } else if (baseWhence == SEEK_CUR) {
    newPos = static_cast<int64_t>(reader->readPos) + offset;
  } else if (baseWhence == SEEK_END) {
    newPos = static_cast<int64_t>(reader->buffer.size()) + offset;
  } else {
    return -1;
  }

  if (newPos < 0) return -1;
  if (!reader->isDownloading.load() && static_cast<size_t>(newPos) > reader->buffer.size()) {
    newPos = static_cast<int64_t>(reader->buffer.size());
  }
  reader->readPos = static_cast<size_t>(newPos);
  return reader->readPos;
}

} // namespace

YtAudioPlayer& YtAudioPlayer::getInstance() {
  static YtAudioPlayer instance;
  return instance;
}

YtAudioPlayer::YtAudioPlayer() {
  sink_ = std::make_unique<NXAudioSink>();
  sink_->setParams(48000, 2, 16);
  sink_->setVolume(volume_.load());
}

YtAudioPlayer::~YtAudioPlayer() {
  shutdown();
}

bool YtAudioPlayer::init() {
  ensureWorkerStarted();
  return sink_ && sink_->ok();
}

void YtAudioPlayer::shutdown() {
  stop();
  stopWorker();
}

void YtAudioPlayer::ensureWorkerStarted() {
  std::lock_guard<std::mutex> lock(jobMutex_);
  if (workerStarted_) return;
  workerStop_ = false;

#ifdef SWITUBE_BACKGROUND_SERVICE
  Result rc = threadCreate(
      &nxWorkerThread_,
      [](void* arg) {
        static_cast<YtAudioPlayer*>(arg)->workerLoop();
      },
      this,
      s_audioDecoderStack,
      sizeof(s_audioDecoderStack),
      50,
      3);
  if (R_SUCCEEDED(rc)) {
    rc = threadStart(&nxWorkerThread_);
    if (R_SUCCEEDED(rc)) {
      workerStarted_ = true;
      nxlog::push("YtAudioPlayer: persistent decoder thread started (128 KiB static stack)");
    } else {
      threadClose(&nxWorkerThread_);
      nxlog::pushf("YtAudioPlayer: threadStart failed: 0x%08X", rc);
    }
  } else {
    nxlog::pushf("YtAudioPlayer: threadCreate failed: 0x%08X", rc);
  }
#else
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 1024 * 1024);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
  int err = pthread_create(
      &pthreadWorker_,
      &attr,
      [](void* arg) -> void* {
        static_cast<YtAudioPlayer*>(arg)->workerLoop();
        return nullptr;
      },
      this);
  pthread_attr_destroy(&attr);
  if (err == 0) {
    workerStarted_ = true;
    nxlog::push("YtAudioPlayer: persistent decoder thread started");
  } else {
    nxlog::pushf("YtAudioPlayer: pthread_create failed: %d", err);
  }
#endif
}

void YtAudioPlayer::stopWorker() {
  bool wasStarted = false;
  {
    std::lock_guard<std::mutex> lock(jobMutex_);
    if (!workerStarted_) return;
    workerStop_ = true;
    hasPendingJob_ = false;
    wasStarted = true;
  }
  jobCv_.notify_all();

  if (wasStarted) {
#ifdef SWITUBE_BACKGROUND_SERVICE
    threadWaitForExit(&nxWorkerThread_);
    threadClose(&nxWorkerThread_);
#else
    pthread_join(pthreadWorker_, nullptr);
#endif
    std::lock_guard<std::mutex> lock(jobMutex_);
    workerStarted_ = false;
  }
}

void YtAudioPlayer::play(const std::string& streamUrl,
                         uint32_t durationMs,
                         uint64_t contentLength,
                         const std::string& userAgent,
                         const std::string& origin,
                         uint32_t initialSeekMs,
                         const std::string& hlsManifestUrl,
                         const std::string& videoId,
                         bool forceHls,
                         const std::string& audioTrackId) {
  ensureWorkerStarted();

  uint64_t gen = 0;
  std::shared_ptr<std::atomic<bool>> newToken;

  {
    std::lock_guard<std::mutex> lock(controlMutex_);
    if (currentToken_) {
      currentToken_->store(true);
    }

    newToken = std::make_shared<std::atomic<bool>>(false);
    currentToken_ = newToken;

    isPaused_ = false;
    isPlaying_ = true;
    lastFailureHttp403_.store(false);
    currentPositionMs_ = initialSeekMs;
    durationMs_ = durationMs;
    seekTargetMs_.store(initialSeekMs > 0 ? static_cast<int64_t>(initialSeekMs) : -1);
    gen = ++currentGeneration_;
  }

  // flush() only sets an atomic flag; avoid blocking the UI thread on sinkMutex_
  if (sink_) {
    sink_->flush();
  }

  nxlog::pushf("YtAudioPlayer: queueing playback (gen %llu, bytes: %llu, mode: %s)...",
               static_cast<unsigned long long>(gen),
               static_cast<unsigned long long>(contentLength),
               forceHls ? "HLS" : "DIRECT");

  std::string resolvedUa = userAgent;
  std::string resolvedOrigin = origin;
  if (resolvedUa.empty() && streamUrl.rfind("http", 0) == 0) {
    resolveStreamHeadersForUrl(streamUrl, resolvedUa, resolvedOrigin);
  }

  {
    std::lock_guard<std::mutex> lock(jobMutex_);
    pendingJob_ = PlayJob{streamUrl, durationMs, contentLength, std::move(resolvedUa),
                          std::move(resolvedOrigin), hlsManifestUrl, videoId, audioTrackId,
                          forceHls, gen, newToken};
    hasPendingJob_ = true;
  }
  jobCv_.notify_one();
}

void YtAudioPlayer::pause() {
  isPaused_ = true;
  isPlaying_ = false;
}

void YtAudioPlayer::resume() {
  isPaused_ = false;
  isPlaying_ = true;
}

void YtAudioPlayer::stop() {
  {
    std::lock_guard<std::mutex> lock(controlMutex_);
    if (currentToken_) {
      currentToken_->store(true);
    }
    isPlaying_ = false;
    isPaused_ = false;
    currentPositionMs_ = 0;
  }
  // flush() only sets an atomic flag; avoid blocking the UI thread on sinkMutex_
  if (sink_) {
    sink_->flush();
  }
}

void YtAudioPlayer::seekTo(uint32_t positionMs) {
  currentPositionMs_ = positionMs;
  seekTargetMs_.store(static_cast<int64_t>(positionMs));
}

void YtAudioPlayer::setVolume(float volume) {
  volume_ = volume;
  // setVolume() stores to an atomic float; avoid blocking the UI thread on sinkMutex_
  if (sink_) {
    sink_->setVolume(volume);
  }
}

void YtAudioPlayer::workerLoop() {
  constexpr int MAX_OUT_SAMPLES = 8192;
  std::vector<uint8_t> pcmOut(MAX_OUT_SAMPLES * 2 * sizeof(int16_t));

  while (true) {
    PlayJob job;
    {
      std::unique_lock<std::mutex> lock(jobMutex_);
      jobCv_.wait(lock, [this]() { return workerStop_ || hasPendingJob_; });
      if (workerStop_) break;
      job = std::move(pendingJob_);
      hasPendingJob_ = false;
    }

    if (!job.stopToken || job.stopToken->load() || job.generation != currentGeneration_.load()) {
      continue;
    }

    bool shouldAdvance = runDecodeSession(job, pcmOut);
    {
      bool pendingNext = false;
      {
        std::lock_guard<std::mutex> lock(jobMutex_);
        pendingNext = hasPendingJob_ || workerStop_;
      }
      if (!pendingNext && !shouldAdvance) {
        std::lock_guard<std::mutex> lock(sinkMutex_);
        if (sink_) sink_->release();
      }
    }
    if (!job.stopToken->load() && job.generation == currentGeneration_.load()) {
      if (shouldAdvance) {
        std::function<void()> cb;
        {
          std::lock_guard<std::mutex> lock(controlMutex_);
          cb = onComplete_;
        }
        if (cb) cb();
      } else {
        uint32_t failedAtMs = currentPositionMs_.load();
        isPlaying_ = false;
        std::function<void(uint32_t)> errCb;
        {
          std::lock_guard<std::mutex> lock(controlMutex_);
          errCb = onPrematureEnd_;
        }
        if (errCb) errCb(failedAtMs);
      }
    }
  }
}

bool YtAudioPlayer::runDecodeSession(const PlayJob& job, std::vector<uint8_t>& pcmOut) {
  const std::string& url = job.url;
  uint32_t durMs = job.durationMs;
  uint64_t contentLength = job.contentLength;
  uint64_t generation = job.generation;
  const auto& stopToken = job.stopToken;

  if (stopToken->load() || generation != currentGeneration_.load()) {
    return false;
  }

  bool isLocal = (url.rfind("/", 0) == 0 || url.rfind("sdmc:/", 0) == 0);
  AVFormatContext* fmtCtx = nullptr;
  AVIOContext* avioCtx = nullptr;
  auto reader = std::make_shared<BufferReader>();
  reader->stopToken = stopToken;

  if (isLocal) {
    nxlog::pushf("YtAudioPlayer: playing local file '%s'", url.c_str());
    FILE* fp = fopen(url.c_str(), "rb");
    if (!fp && url.rfind("/", 0) == 0) {
      std::string sdmcUrl = "sdmc:" + url;
      fp = fopen(sdmcUrl.c_str(), "rb");
    }
    if (!fp) {
      nxlog::pushf("YtAudioPlayer error: cannot open local file: %s", url.c_str());
      return false;
    }
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize <= 0) {
      fclose(fp);
      nxlog::pushf("YtAudioPlayer error: empty local file: %s", url.c_str());
      return false;
    }
#ifdef SWITUBE_BACKGROUND_SERVICE
    reader->localFp = fp;
    reader->localFileSize = fsize;
    reader->isDownloading = false;
#else
    reader->buffer.resize(static_cast<size_t>(fsize));
    size_t readBytes = fread(reader->buffer.data(), 1, static_cast<size_t>(fsize), fp);
    fclose(fp);
    if (readBytes == 0) {
      nxlog::pushf("YtAudioPlayer error: fread failed on local file: %s", url.c_str());
      return false;
    }
    reader->buffer.resize(readBytes);
    reader->isDownloading = false;
#endif
  } else {
  // Pre-reservar memoria para evitar realocaciones continuas durante la reproducción
  {
    std::lock_guard<std::mutex> lock(reader->mutex);
    size_t reserveBytes = (contentLength > 0) ? (contentLength + 64 * 1024) : (6 * 1024 * 1024);
    reader->buffer.reserve(reserveBytes);
  }

  std::string streamUa = job.userAgent;
  std::string streamOrigin = job.origin;
  if (streamUa.empty()) {
    resolveStreamHeadersForUrl(url, streamUa, streamOrigin);
  }
  const bool forceHls = job.forceHls;
  const std::string hlsManifestUrl = job.hlsManifestUrl;
  const std::string audioTrackId = job.audioTrackId;
  const uint32_t expectedDurMs = durMs;

  if (forceHls && !hlsManifestUrl.empty()) {
    reader->isHls = true;
    launchWorkerWithStack([reader, hlsManifestUrl, audioTrackId, streamUa, stopToken, expectedDurMs]() {
      std::vector<std::string> segments;
      uint32_t hlsDurMs = 0;
      if (!YtMusicClient::resolveHlsAudioSegments(hlsManifestUrl, streamUa, segments, hlsDurMs, audioTrackId) ||
          segments.empty()) {
        reader->downloadFailed = true;
        reader->isDownloading = false;
        nxlog::push("YtAudioPlayer: HLS fallback failed to resolve segments");
        return;
      }

      CURL* curl = curl_easy_init();
      std::vector<uint8_t> segBuf;
      segBuf.reserve(160 * 1024);
      const uint32_t avgSegMs = (segments.size() > 0)
                                    ? ((hlsDurMs > 0 ? hlsDurMs : expectedDurMs) / static_cast<uint32_t>(segments.size()))
                                    : 5333;

      for (size_t i = 0; i < segments.size() && !stopToken->load(); ++i) {
        bool segOk = false;
        for (int attempt = 0; attempt < 4 && !stopToken->load(); ++attempt) {
          if (!curl) {
            curl = curl_easy_init();
            if (!curl) break;
          } else {
            curl_easy_reset(curl);
          }

          segBuf.clear();
          std::string uaHdr = "User-Agent: " + streamUa;
          struct curl_slist* headers = nullptr;
          headers = curl_slist_append(headers, uaHdr.c_str());

          ChunkWriteCtx writeCtx{reader.get(), 0, &segBuf};
          curl_easy_setopt(curl, CURLOPT_URL, segments[i].c_str());
          curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
          curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
          curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
          curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
          curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
          curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 15000L);
          curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1000L);
          curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 5L);
          curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
          curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
          curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
          curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, CurlHeaderStatus);
          curl_easy_setopt(curl, CURLOPT_HEADERDATA, &writeCtx);
          curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlChunkWrite);
          curl_easy_setopt(curl, CURLOPT_WRITEDATA, &writeCtx);
          curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
          curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

          CURLcode res = curl_easy_perform(curl);
          long httpCode = 0;
          curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
          curl_slist_free_all(headers);

          if (stopToken->load()) break;

          if (res == CURLE_OK && httpCode == 200 && !segBuf.empty()) {
            size_t off = stripId3v2Header(segBuf.data(), segBuf.size());
            if (off < segBuf.size()) {
              std::lock_guard<std::mutex> lock(reader->mutex);
              reader->buffer.insert(reader->buffer.end(), segBuf.begin() + static_cast<ptrdiff_t>(off), segBuf.end());
            }
            reader->hlsBufferedMs.store(static_cast<uint32_t>(i + 1) * (avgSegMs > 0 ? avgSegMs : 5333));
            segOk = true;
            break;
          }

          nxlog::pushf("YtAudioPlayer: HLS seg %zu/%zu failed (%s, HTTP %ld, retry %d/4)",
                       i + 1, segments.size(), curl_easy_strerror(res), httpCode, attempt + 1);
          curl_easy_cleanup(curl);
          curl = nullptr;
          std::this_thread::sleep_for(std::chrono::milliseconds(200 * (attempt + 1)));
        }

        if (!segOk && !stopToken->load()) {
          reader->downloadFailed = true;
          break;
        }
      }

      if (curl) {
        curl_easy_cleanup(curl);
      }
      reader->isDownloading = false;
      nxlog::pushf("YtAudioPlayer: HLS download finished (%zu total bytes, failed: %s)",
                   reader->buffer.size(), reader->downloadFailed.load() ? "YES" : "NO");
    }, 256 * 1024);
  } else {
  // Descarga concurrente por bloques finitos (burst a velocidad máxima sin estrangulamiento de YouTube)
  launchWorkerWithStack([reader, url, stopToken, contentLength, streamUa, streamOrigin, hlsManifestUrl]() {
    constexpr size_t kChunkBytes = 512 * 1024; // 512 KiB por fragmento
    size_t offset = 0;
    int consecutiveFails = 0;
    bool useRangeParam = false;
    CURL* curl = curl_easy_init();

    while (!stopToken->load()) {
      if (contentLength > 0 && offset >= contentLength) {
        break;
      }

      if (!curl) {
        curl = curl_easy_init();
        if (!curl) {
          reader->downloadFailed = true;
          break;
        }
      } else {
        curl_easy_reset(curl);
      }

      size_t endByte = offset + kChunkBytes - 1;
      if (contentLength > 0 && endByte >= contentLength) {
        endByte = contentLength - 1;
      }

      std::string reqUrl = useRangeParam ? appendRangeQueryParam(url, offset, endByte) : url;
      std::string uaHdr = "User-Agent: " + streamUa;
      struct curl_slist* headers = nullptr;
      if (!useRangeParam) {
        std::string rangeHdr = "Range: bytes=" + std::to_string(offset) + "-" + std::to_string(endByte);
        headers = curl_slist_append(headers, rangeHdr.c_str());
      }
      headers = curl_slist_append(headers, uaHdr.c_str());
      if (!streamOrigin.empty()) {
        std::string originHdr = "Origin: " + streamOrigin;
        std::string refererHdr = "Referer: " + streamOrigin + "/";
        headers = curl_slist_append(headers, originHdr.c_str());
        headers = curl_slist_append(headers, refererHdr.c_str());
      }

      ChunkWriteCtx writeCtx{reader.get(), 0, nullptr};
      curl_easy_setopt(curl, CURLOPT_URL, reqUrl.c_str());
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
      curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
      curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
      curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 15000L);
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1000L);
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 5L);
      curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
      curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, CurlHeaderStatus);
      curl_easy_setopt(curl, CURLOPT_HEADERDATA, &writeCtx);
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlChunkWrite);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &writeCtx);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

      size_t prevSize = 0;
      {
        std::lock_guard<std::mutex> lock(reader->mutex);
        prevSize = reader->buffer.size();
      }

      CURLcode res = curl_easy_perform(curl);
      long httpCode = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

      curl_slist_free_all(headers);

      if (stopToken->load()) {
        break;
      }

      size_t newSize = 0;
      {
        std::lock_guard<std::mutex> lock(reader->mutex);
        newSize = reader->buffer.size();
      }
      size_t received = (newSize >= prevSize) ? (newSize - prevSize) : 0;
      offset = newSize;

      if (httpCode == 416) {
        nxlog::pushf("YtAudioPlayer: HTTP 416 (end of stream at %zu bytes)", offset);
        if (contentLength > 0 && offset + 1024 < contentLength) {
          reader->downloadFailed = true;
        }
        break;
      }

      if (res == CURLE_OK && (httpCode == 206 || httpCode == 200)) {
        if (contentLength > 0 && offset >= contentLength) {
          consecutiveFails = 0;
          break;
        }
        if (received == 0) {
          if (contentLength == 0) {
            break;
          }
          // Transferencia incompleta de 0 bytes con contentLength pendiente -> reintentar
          consecutiveFails++;
          nxlog::pushf("YtAudioPlayer: empty 200/206 chunk (HTTP %ld, %zu/%llu, retry %d/5)",
                       httpCode, offset, static_cast<unsigned long long>(contentLength), consecutiveFails);
          if (consecutiveFails >= 5) {
            reader->downloadFailed = true;
            break;
          }
          curl_easy_cleanup(curl);
          curl = nullptr;
          std::this_thread::sleep_for(std::chrono::milliseconds(200 * consecutiveFails));
          continue;
        }
        consecutiveFails = 0;
        if (httpCode == 200 && contentLength == 0) {
          break;
        }
      } else {
        if (res == CURLE_WRITE_ERROR && stopToken->load()) {
          break;
        }
        if (httpCode == 403 && !useRangeParam) {
          useRangeParam = true;
          nxlog::pushf("YtAudioPlayer: HTTP 403 with Range header at %zu/%llu, retrying with &range= query param",
                       offset, static_cast<unsigned long long>(contentLength));
          curl_easy_cleanup(curl);
          curl = nullptr;
          continue;
        }
        if (httpCode == 403 && useRangeParam) {
          reader->hadHttp403 = true;
          if (!hlsManifestUrl.empty()) {
            nxlog::pushf("YtAudioPlayer: HTTP 403 also with &range= at %zu/%llu, aborting direct for HLS fallback",
                         offset, static_cast<unsigned long long>(contentLength));
            reader->downloadFailed = true;
            break;
          }
        }
        consecutiveFails++;
        nxlog::pushf("YtAudioPlayer: chunk interrupted (%s, HTTP %ld, total %zu/%llu, retry %d/5)",
                     curl_easy_strerror(res), httpCode, offset,
                     static_cast<unsigned long long>(contentLength), consecutiveFails);
        if (consecutiveFails >= 5) {
          nxlog::push("YtAudioPlayer: max retries reached, aborting stream download");
          reader->downloadFailed = true;
          break;
        }
        curl_easy_cleanup(curl);
        curl = nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(200 * consecutiveFails));
      }
    }
    if (curl) {
      curl_easy_cleanup(curl);
      curl = nullptr;
    }
    reader->isDownloading = false;
    nxlog::pushf("YtAudioPlayer: stream download finished (%zu total bytes, failed: %s, http403: %s)",
                 reader->buffer.size(),
                 reader->downloadFailed.load() ? "YES" : "NO",
                 reader->hadHttp403.load() ? "YES" : "NO");
  }, 256 * 1024);
  }

  // Pre-buffer ultrarrápido de 32 KiB: inicia en menos de 0.1s sin espera
  size_t targetPrebuffer = 32 * 1024;
  if (contentLength > 0 && contentLength < targetPrebuffer) {
    targetPrebuffer = contentLength;
  }

  while (!stopToken->load() && generation == currentGeneration_.load()) {
    {
      std::lock_guard<std::mutex> lock(reader->mutex);
      if (reader->buffer.size() >= targetPrebuffer || !reader->isDownloading.load()) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  if (stopToken->load()) return false;
  }

  if (stopToken->load()) return false;

  uint8_t* avioBuffer = static_cast<uint8_t*>(av_malloc(AVIO_BUFFER_SIZE));
  if (!avioBuffer) {
    nxlog::push("YtAudioPlayer error: av_malloc(AVIO_BUFFER_SIZE) failed");
    return false;
  }
  avioCtx = avio_alloc_context(avioBuffer, AVIO_BUFFER_SIZE, 0, reader.get(), AvioRead, nullptr, AvioSeek);
  if (!avioCtx) {
    av_free(avioBuffer);
    nxlog::push("YtAudioPlayer error: avio_alloc_context failed");
    return false;
  }

  fmtCtx = avformat_alloc_context();
  if (!fmtCtx) {
    if (avioCtx->buffer) av_freep(&avioCtx->buffer);
    avio_context_free(&avioCtx);
    nxlog::push("YtAudioPlayer error: avformat_alloc_context failed");
    return false;
  }
  fmtCtx->pb = avioCtx;
  fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;

  if (avformat_open_input(&fmtCtx, nullptr, nullptr, nullptr) < 0) {
    nxlog::push("YtAudioPlayer error: avformat_open_input failed");
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }

  if (stopToken->load() || generation != currentGeneration_.load()) {
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }

  if (avformat_find_stream_info(fmtCtx, nullptr) < 0) {
    nxlog::push("YtAudioPlayer error: avformat_find_stream_info failed");
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }

  const AVCodec* codec = nullptr;
  int streamIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
  if (streamIdx < 0 || !codec) {
    nxlog::push("YtAudioPlayer error: no audio stream or codec found");
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }

  AVCodecContext* codecCtx = avcodec_alloc_context3(codec);
  if (!codecCtx) {
    nxlog::push("YtAudioPlayer error: avcodec_alloc_context3 failed (OOM)");
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }
  if (avcodec_parameters_to_context(codecCtx, fmtCtx->streams[streamIdx]->codecpar) < 0 ||
      avcodec_open2(codecCtx, codec, nullptr) < 0) {
    nxlog::push("YtAudioPlayer error: avcodec_open2 failed");
    avcodec_free_context(&codecCtx);
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }

  // Configurar SwrContext para remuestrear a 48000 Hz, S16 estéreo
  SwrContext* swrCtx = nullptr;
  AVChannelLayout outChLayout = AV_CHANNEL_LAYOUT_STEREO;
  AVChannelLayout inChLayout = {};
  if (codecCtx->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC && codecCtx->ch_layout.nb_channels > 0) {
    av_channel_layout_copy(&inChLayout, &codecCtx->ch_layout);
  } else {
    int channels = codecCtx->ch_layout.nb_channels > 0 ? codecCtx->ch_layout.nb_channels : 2;
    av_channel_layout_default(&inChLayout, channels);
  }
  int swrAllocRet = swr_alloc_set_opts2(&swrCtx,
                                        &outChLayout,
                                        AV_SAMPLE_FMT_S16,
                                        48000,
                                        &inChLayout,
                                        codecCtx->sample_fmt,
                                        codecCtx->sample_rate,
                                        0, nullptr);
  av_channel_layout_uninit(&inChLayout);
  if (swrAllocRet < 0 || !swrCtx || swr_init(swrCtx) < 0) {
    nxlog::push("YtAudioPlayer error: swr_init failed");
    if (swrCtx) swr_free(&swrCtx);
    avcodec_free_context(&codecCtx);
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }

  AVPacket* pkt = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  if (!pkt || !frame) {
    nxlog::push("YtAudioPlayer error: av_packet_alloc/av_frame_alloc failed");
    if (frame) av_frame_free(&frame);
    if (pkt) av_packet_free(&pkt);
    swr_free(&swrCtx);
    avcodec_free_context(&codecCtx);
    if (fmtCtx) {
      fmtCtx->pb = nullptr;
      avformat_close_input(&fmtCtx);
    }
    if (avioCtx) {
      if (avioCtx->buffer) av_freep(&avioCtx->buffer);
      avio_context_free(&avioCtx);
    }
    return false;
  }
  AVRational tb = fmtCtx->streams[streamIdx]->time_base;
  if (durMs == 0 && fmtCtx->duration != AV_NOPTS_VALUE && fmtCtx->duration > 0) {
    durMs = static_cast<uint32_t>(fmtCtx->duration / (AV_TIME_BASE / 1000));
    durationMs_.store(durMs);
  }

  constexpr int MAX_OUT_SAMPLES = 8192;
  if (pcmOut.size() < static_cast<size_t>(MAX_OUT_SAMPLES * 2 * sizeof(int16_t))) {
    pcmOut.resize(MAX_OUT_SAMPLES * 2 * sizeof(int16_t));
  }

  nxlog::pushf("YtAudioPlayer: audio decoding started (%d Hz -> 48000 Hz, codec: %s)",
               codecCtx->sample_rate, codec->name);

  bool completed = false;
  bool firstFrameNotified = false;
  int lastReadRet = 0;

  while (!stopToken->load() && generation == currentGeneration_.load()) {
    if (!reader->isHls.load() && reader->hadHttp403.load() && !job.hlsManifestUrl.empty()) {
      nxlog::pushf("YtAudioPlayer: switching immediately from HTTP 403 direct stream at %u ms",
                   currentPositionMs_.load());
      break;
    }

    int64_t seekMs = seekTargetMs_.exchange(-1);
    if (seekMs >= 0) {
      if (reader->isHls.load() && reader->isDownloading.load() &&
          reader->hlsBufferedMs.load() < static_cast<uint32_t>(seekMs) + 2000) {
        seekTargetMs_.store(seekMs);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        continue;
      } else {
        int64_t targetPts = static_cast<int64_t>((static_cast<double>(seekMs) / 1000.0) / av_q2d(tb));
        int retSeek = av_seek_frame(fmtCtx, streamIdx, targetPts, AVSEEK_FLAG_BACKWARD);
        if (retSeek >= 0) {
          avcodec_flush_buffers(codecCtx);
          {
            std::lock_guard<std::mutex> lock(sinkMutex_);
            if (sink_) sink_->flush();
          }
          currentPositionMs_.store(static_cast<uint32_t>(seekMs));
          nxlog::pushf("YtAudioPlayer: seeked to %lld ms", seekMs);
        } else {
          nxlog::pushf("YtAudioPlayer: av_seek_frame failed (%d) for %lld ms", retSeek, seekMs);
        }
      }
    }

    if (isPaused_.load()) {
      {
        std::lock_guard<std::mutex> lock(sinkMutex_);
        if (sink_) sink_->release();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      continue;
    }

    int ret = av_read_frame(fmtCtx, pkt);
    if (ret < 0) {
      lastReadRet = ret;
      if (ret == AVERROR_EOF && !reader->downloadFailed.load()) {
        completed = true;
      }
      break;
    }

    if (pkt->stream_index == streamIdx) {
      if (avcodec_send_packet(codecCtx, pkt) == 0) {
        while (avcodec_receive_frame(codecCtx, frame) == 0) {
          if (stopToken->load()) break;

          uint8_t* outPtr = pcmOut.data();
          const uint8_t** inData = frame->extended_data
                                       ? const_cast<const uint8_t**>(frame->extended_data)
                                       : const_cast<const uint8_t**>(frame->data);
          int outSamples = swr_convert(swrCtx,
                                       &outPtr,
                                       MAX_OUT_SAMPLES,
                                       inData,
                                       frame->nb_samples);
          if (outSamples > 0 && !stopToken->load()) {
            if (!firstFrameNotified) {
              firstFrameNotified = true;
              std::function<void()> startCb;
              {
                std::lock_guard<std::mutex> lock(controlMutex_);
                startCb = onStart_;
              }
              if (startCb && !stopToken->load()) {
                startCb();
              }
            }
            std::lock_guard<std::mutex> lock(sinkMutex_);
            if (!stopToken->load() && sink_) {
              size_t bytes = static_cast<size_t>(outSamples) * 2 * sizeof(int16_t);
              sink_->feedPCMFrames(pcmOut.data(), bytes);
            }
          }

          if (frame->pts != AV_NOPTS_VALUE) {
            double secs = std::max(0.0, static_cast<double>(frame->pts) * av_q2d(tb));
            currentPositionMs_ = static_cast<uint32_t>(secs * 1000.0);
          }
        }
      }
    }
    av_packet_unref(pkt);
  }

  if (frame) av_frame_free(&frame);
  if (pkt) av_packet_free(&pkt);
  if (swrCtx) swr_free(&swrCtx);
  if (codecCtx) avcodec_free_context(&codecCtx);
  if (fmtCtx) {
    fmtCtx->pb = nullptr;
    avformat_close_input(&fmtCtx);
  }
  if (avioCtx) {
    if (avioCtx->buffer) av_freep(&avioCtx->buffer);
    avio_context_free(&avioCtx);
  }

  const size_t bufBytes = reader->buffer.size();
  const bool dlFailed = reader->downloadFailed.load();
  const bool hitHttp403 = reader->hadHttp403.load();
  const bool hlsMode = reader->isHls.load();
  if (hitHttp403 && !stopToken->load() && generation == currentGeneration_.load()) {
    lastFailureHttp403_.store(true);
  }
  nxlog::pushf("YtAudioPlayer: playback loop ended (completed: %s, stopped: %s, ret: %d, pos: %u/%u ms, buf: %zu/%llu, dlFailed: %s, hls: %s, http403: %s)",
               completed ? "YES" : "NO",
               stopToken->load() ? "YES" : "NO",
               lastReadRet,
               currentPositionMs_.load(),
               durMs,
               bufBytes,
               static_cast<unsigned long long>(contentLength),
               dlFailed ? "YES" : "NO",
               hlsMode ? "YES" : "NO",
               hitHttp403 ? "YES" : "NO");

  bool streamComplete = !dlFailed && (isLocal || hlsMode || contentLength == 0 || bufBytes >= contentLength);
  bool isActualEnd = isLocal ||
                     (durMs > 0
                          ? (currentPositionMs_.load() >= static_cast<uint32_t>(durMs * 0.80f))
                          : (streamComplete && (contentLength > 0 || currentPositionMs_.load() >= 15000)));
  if (completed && isActualEnd && !stopToken->load() && generation == currentGeneration_.load()) {
    return true;
  }
  if (!stopToken->load()) {
    nxlog::pushf("YtAudioPlayer: playback ended prematurely at %u ms (expected %u ms)",
                 currentPositionMs_.load(), durMs);
  }
  return false;
}

} // namespace switube

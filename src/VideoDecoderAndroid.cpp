#ifdef __ANDROID__
#include "VideoDecoder.hpp"
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

namespace {
struct Source {
    int fd = -1;
    AMediaExtractor* extractor = nullptr;
    AMediaFormat* format = nullptr;
    char const* mime = nullptr;
    int width = 0, height = 0, rotation = 0;

    ~Source() {
        if (format) AMediaFormat_delete(format);
        if (extractor) AMediaExtractor_delete(extractor);
        if (fd >= 0) close(fd);
    }

    bool open(std::string const& path) {
        fd = ::open(path.c_str(), O_RDONLY);
        struct stat info{};
        if (fd < 0 || fstat(fd, &info) != 0) return false;
        extractor = AMediaExtractor_new();
        if (AMediaExtractor_setDataSourceFd(extractor, fd, 0, info.st_size) != AMEDIA_OK) return false;
        size_t tracks = AMediaExtractor_getTrackCount(extractor);
        for (size_t i = 0; i < tracks; ++i) {
            auto f = AMediaExtractor_getTrackFormat(extractor, i);
            char const* m = nullptr;
            if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && std::strncmp(m, "video/", 6) == 0) {
                format = f;
                mime = m;
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &width);
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &height);
                AMediaFormat_getInt32(f, "rotation-degrees", &rotation);
                AMediaExtractor_selectTrack(extractor, i);
                return width > 0 && height > 0;
            }
            AMediaFormat_delete(f);
        }
        return false;
    }

    bool turned() const { return rotation == 90 || rotation == 270; }
};

struct Layout {
    int stride = 0, slice = 0, color = 21, left = 0, top = 0;
};

uint8_t clampByte(int v) { return static_cast<uint8_t>(std::clamp(v, 0, 255)); }

bool toRgba(uint8_t const* data, size_t size, Layout const& l, Source const& s, std::vector<uint8_t>& out) {
    int w = s.width, h = s.height;
    int stride = std::max(l.stride, w + l.left);
    int slice = std::max(l.slice, h + l.top);
    bool planar = l.color == 19;
    size_t luma = static_cast<size_t>(stride) * slice;
    size_t chromaStride = planar ? stride / 2 : stride;
    size_t vPlane = luma + chromaStride * (slice / 2);
    size_t lastRow = (l.top + h - 1) / 2;
    size_t lastCol = l.left + w - 1;
    size_t needed = planar
        ? vPlane + lastRow * chromaStride + lastCol / 2 + 1
        : luma + lastRow * chromaStride + (lastCol & ~size_t(1)) + 2;
    if (needed > size) return false;

    int outW = s.turned() ? h : w;
    int outH = s.turned() ? w : h;
    out.resize(static_cast<size_t>(outW) * outH * 4);
    uint8_t* dst = out.data();
    for (int dy = 0; dy < outH; ++dy) {
        for (int dx = 0; dx < outW; ++dx, dst += 4) {
            int x = dx, y = dy;
            if (s.rotation == 90) { x = dy; y = h - 1 - dx; }
            else if (s.rotation == 180) { x = w - 1 - dx; y = h - 1 - dy; }
            else if (s.rotation == 270) { x = w - 1 - dy; y = dx; }
            x += l.left;
            y += l.top;

            int c = 298 * (data[static_cast<size_t>(y) * stride + x] - 16);
            int d, e;
            if (planar) {
                size_t i = static_cast<size_t>(y / 2) * chromaStride + x / 2;
                d = data[luma + i] - 128;
                e = data[vPlane + i] - 128;
            }
            else {
                size_t i = luma + static_cast<size_t>(y / 2) * stride + (x & ~1);
                d = data[i] - 128;
                e = data[i + 1] - 128;
            }
            dst[0] = clampByte((c + 409 * e + 128) >> 8);
            dst[1] = clampByte((c - 100 * d - 208 * e + 128) >> 8);
            dst[2] = clampByte((c + 516 * d + 128) >> 8);
            dst[3] = 255;
        }
    }
    return true;
}
}

struct VideoDecoder::Impl {
    std::string path;
    std::atomic<bool> stop{false}, rewind{false};
    std::atomic<int64_t> lastPoll{0};
    std::mutex mutex;
    std::vector<uint8_t> frame;
    int width = 0, height = 0;
    bool fresh = false;
    std::thread thread;

    static int64_t now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

    void run() {
        Source source;
        if (!source.open(path)) return;
        AMediaCodec* codec = AMediaCodec_createDecoderByType(source.mime);
        if (!codec) return;
        if (AMediaCodec_configure(codec, source.format, nullptr, nullptr, 0) == AMEDIA_OK
            && AMediaCodec_start(codec) == AMEDIA_OK) {
            this->decode(source, codec);
            AMediaCodec_stop(codec);
        }
        AMediaCodec_delete(codec);
    }

    void decode(Source& source, AMediaCodec* codec) {
        Layout layout;
        std::vector<uint8_t> pixels;
        bool inputDone = false;
        auto start = now();
        auto seekStart = [&] {
            AMediaExtractor_seekTo(source.extractor, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
            AMediaCodec_flush(codec);
            inputDone = false;
            start = now();
        };

        while (!stop) {
            // Si el juego deja de pedir fotogramas (pausa), se congela el reloj.
            if (now() - lastPoll > 200) {
                auto before = now();
                nap(15);
                start += now() - before;
                continue;
            }
            if (rewind.exchange(false)) seekStart();

            if (!inputDone) {
                auto in = AMediaCodec_dequeueInputBuffer(codec, 2000);
                if (in >= 0) {
                    size_t capacity = 0;
                    auto buffer = AMediaCodec_getInputBuffer(codec, in, &capacity);
                    auto read = AMediaExtractor_readSampleData(source.extractor, buffer, capacity);
                    if (read < 0) {
                        AMediaCodec_queueInputBuffer(codec, in, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        inputDone = true;
                    }
                    else {
                        auto time = AMediaExtractor_getSampleTime(source.extractor);
                        AMediaCodec_queueInputBuffer(codec, in, 0, read, time, 0);
                        AMediaExtractor_advance(source.extractor);
                    }
                }
            }

            AMediaCodecBufferInfo info{};
            auto index = AMediaCodec_dequeueOutputBuffer(codec, &info, 5000);
            if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                auto f = AMediaCodec_getOutputFormat(codec);
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, &layout.color);
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_STRIDE, &layout.stride);
                AMediaFormat_getInt32(f, "slice-height", &layout.slice);
                AMediaFormat_getInt32(f, "crop-left", &layout.left);
                AMediaFormat_getInt32(f, "crop-top", &layout.top);
                AMediaFormat_delete(f);
                continue;
            }
            if (index < 0) continue;

            size_t capacity = 0;
            auto data = AMediaCodec_getOutputBuffer(codec, index, &capacity);
            bool ready = data && info.size > 0
                && toRgba(data + info.offset, info.size, layout, source, pixels);
            bool ended = info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
            AMediaCodec_releaseOutputBuffer(codec, index, false);

            if (ready) {
                int64_t due = start + info.presentationTimeUs / 1000;
                while (!stop && !rewind && now() < due && now() - lastPoll <= 200) nap(2);
                std::lock_guard lock(mutex);
                frame.swap(pixels);
                width = source.turned() ? source.height : source.width;
                height = source.turned() ? source.width : source.height;
                fresh = true;
            }
            if (ended) seekStart();
        }
    }
};

bool VideoDecoder::supported() { return true; }

bool VideoDecoder::probe(std::string const& path, int& width, int& height) {
    Source source;
    if (!source.open(path)) return false;
    width = source.turned() ? source.height : source.width;
    height = source.turned() ? source.width : source.height;
    return true;
}

VideoDecoder::VideoDecoder(std::string path) : m_impl(std::make_unique<Impl>()) {
    m_impl->path = std::move(path);
    m_impl->lastPoll = Impl::now();
    m_impl->thread = std::thread([p = m_impl.get()] { p->run(); });
}

VideoDecoder::~VideoDecoder() {
    m_impl->stop = true;
    if (m_impl->thread.joinable()) m_impl->thread.join();
}

bool VideoDecoder::poll(std::vector<uint8_t>& rgba, int& width, int& height) {
    m_impl->lastPoll = Impl::now();
    std::lock_guard lock(m_impl->mutex);
    if (!m_impl->fresh) return false;
    rgba.swap(m_impl->frame);
    width = m_impl->width;
    height = m_impl->height;
    m_impl->fresh = false;
    return true;
}

void VideoDecoder::restart() { m_impl->rewind = true; }
#endif

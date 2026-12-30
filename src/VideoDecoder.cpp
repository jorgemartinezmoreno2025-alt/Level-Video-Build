// Este archivo no incluye Geode a proposito: evita choques entre windows.h y cocos2d.
#include "VideoDecoder.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace {
template <class T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};

std::wstring widen(std::string const& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n : 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

struct MfScope {
    bool com, mf;
    MfScope() : com(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))),
                mf(SUCCEEDED(MFStartup(MF_VERSION))) {}
    ~MfScope() { if (mf) MFShutdown(); if (com) CoUninitialize(); }
};

bool openReader(std::string const& path, Com<IMFSourceReader>& reader, int& w, int& h, LONG& stride) {
    Com<IMFAttributes> attr;
    if (FAILED(MFCreateAttributes(&attr.p, 1))) return false;
    attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (FAILED(MFCreateSourceReaderFromURL(widen(path).c_str(), attr.p, &reader.p))) return false;

    DWORD const stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    Com<IMFMediaType> type;
    if (FAILED(MFCreateMediaType(&type.p))) return false;
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(stream, nullptr, type.p))) return false;

    Com<IMFMediaType> out;
    if (FAILED(reader->GetCurrentMediaType(stream, &out.p))) return false;
    UINT32 uw = 0, uh = 0;
    if (FAILED(MFGetAttributeSize(out.p, MF_MT_FRAME_SIZE, &uw, &uh)) || !uw || !uh) return false;
    w = static_cast<int>(uw);
    h = static_cast<int>(uh);
    UINT32 s = 0;
    stride = SUCCEEDED(out->GetUINT32(MF_MT_DEFAULT_STRIDE, &s)) ? static_cast<LONG>(s) : w * 4;
    return true;
}

void toRgba(BYTE const* scan0, LONG pitch, int w, int h, std::vector<uint8_t>& out) {
    out.resize(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        BYTE const* src = scan0 + static_cast<ptrdiff_t>(pitch) * y;
        uint8_t* dst = out.data() + static_cast<size_t>(y) * w * 4;
        for (int x = 0; x < w; ++x, src += 4, dst += 4) {
            dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255;
        }
    }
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

    void run() {
        MfScope scope;
        Com<IMFSourceReader> reader;
        int w = 0, h = 0;
        LONG stride = 0;
        if (!openReader(path, reader, w, h, stride)) return;

        DWORD const stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        std::vector<uint8_t> pixels;
        auto start = now();
        auto seekStart = [&] {
            PROPVARIANT pos{};
            pos.vt = VT_I8;
            reader->SetCurrentPosition(GUID{}, pos);
            start = now();
        };

        while (!stop) {
            // Si el juego deja de pedir fotogramas (pausa), se congela el reloj.
            if (now() - lastPoll > 200) {
                Sleep(15);
                start += 15;
                continue;
            }
            if (rewind.exchange(false)) seekStart();

            DWORD flags = 0;
            LONGLONG time = 0;
            Com<IMFSample> sample;
            if (FAILED(reader->ReadSample(stream, 0, nullptr, &flags, &time, &sample.p))) break;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) { seekStart(); Sleep(5); continue; }
            if (!sample.p) continue;

            Com<IMFMediaBuffer> buffer;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer.p))) continue;
            BYTE* data = nullptr;
            DWORD length = 0;
            if (FAILED(buffer->Lock(&data, nullptr, &length))) continue;
            LONG abs = stride < 0 ? -stride : stride;
            if (abs >= w * 4 && static_cast<size_t>(abs) * h <= length) {
                BYTE const* first = stride < 0 ? data + static_cast<size_t>(abs) * (h - 1) : data;
                toRgba(first, stride, w, h, pixels);
            }
            buffer->Unlock();

            int64_t due = start + time / 10000;
            while (!stop && !rewind && now() < due && now() - lastPoll <= 200) Sleep(2);

            std::lock_guard lock(mutex);
            frame.swap(pixels);
            width = w;
            height = h;
            fresh = !frame.empty();
        }
    }
};

bool VideoDecoder::supported() { return true; }

bool VideoDecoder::probe(std::string const& path, int& width, int& height) {
    MfScope scope;
    Com<IMFSourceReader> reader;
    LONG stride = 0;
    return openReader(path, reader, width, height, stride);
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

#elif !defined(__ANDROID__)
struct VideoDecoder::Impl {};
bool VideoDecoder::supported() { return false; }
bool VideoDecoder::probe(std::string const&, int&, int&) { return false; }
VideoDecoder::VideoDecoder(std::string) {}
VideoDecoder::~VideoDecoder() = default;
bool VideoDecoder::poll(std::vector<uint8_t>&, int&, int&) { return false; }
void VideoDecoder::restart() {}
#endif

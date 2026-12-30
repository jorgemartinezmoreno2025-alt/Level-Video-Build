// Este archivo no incluye Geode a proposito: evita choques entre windows.h y cocos2d.
#include "VideoDecoder.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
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

#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Decodificador de video sin audio. Solo implementado en Windows (Media Foundation).
class VideoDecoder {
public:
    static bool supported();
    static bool probe(std::string const& utf8Path, int& width, int& height);
    explicit VideoDecoder(std::string utf8Path);
    ~VideoDecoder();
    // Devuelve true si hay un fotograma nuevo (RGBA). Llamarlo mantiene viva la reproduccion.
    bool poll(std::vector<uint8_t>& rgba, int& width, int& height);
    void restart();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

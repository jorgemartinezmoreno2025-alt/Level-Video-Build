#include "Media.hpp"
#include "VideoDecoder.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_map>

using namespace geode::prelude;
namespace fs = std::filesystem;

namespace {
std::unordered_map<std::string, Ref<CCTexture2D>> s_textures;
std::unordered_map<std::string, CCSize> s_sizes;
std::unordered_map<std::string, Ref<CCTexture2D>> s_dots;

// FNV-1a: el mismo archivo da el mismo id en cualquier dispositivo
std::string hashId(std::vector<uint8_t> const& data) {
    uint64_t hash = 1469598103934665603ull;
    for (auto b : data) { hash ^= b; hash *= 1099511628211ull; }
    return fmt::format("{:016x}", hash);
}

fs::path toPath(std::string const& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string toUtf8(fs::path const& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path mediaDir() {
    auto dir = toPath(Mod::get()->getSaveDir().string()) / "media";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

std::vector<uint8_t> readAll(fs::path const& p) {
    std::ifstream in(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}
}

namespace media {
std::string Marker::str() const {
    return fmt::format("LMO1|{}|{}|{}|{}|{}|{}", id, opacity, tint ? 1 : 0, front ? 1 : 0, style, ext);
}

static std::vector<std::string> split(std::string const& text) {
    std::vector<std::string> parts;
    size_t from = 0;
    while (true) {
        auto to = text.find('|', from);
        parts.push_back(text.substr(from, to - from));
        if (to == std::string::npos) return parts;
        from = to + 1;
    }
}

std::optional<Marker> parse(std::string const& text) {
    if (!text.starts_with("LMO1|")) return std::nullopt;
    auto parts = split(text);
    if (parts.size() != 5 && parts.size() != 7) return std::nullopt;
    Marker m;
    m.id = parts[1];
    // El id viene del nivel: solo se admiten 16 caracteres hexadecimales
    if (m.id.size() != 16 || m.id.find_first_not_of("0123456789abcdef") != std::string::npos) return std::nullopt;
    m.opacity = std::clamp(geode::utils::numFromString<int>(parts[2]).unwrapOr(100), 0, 100);
    m.tint = parts[3] == "1";
    m.front = parts[4] == "1";
    if (parts.size() == 7) {
        m.style = parts[5] == "1" ? 1 : 0;
        auto const& e = parts[6];
        if (e == "png" || e == "jpg" || e == "jpeg" || e == "mp4") m.ext = e;
    }
    return m;
}

std::string Trigger::str() const {
    return fmt::format("LMOT|{}|{}", group, mode);
}

std::optional<Trigger> parseTrigger(std::string const& text) {
    if (!text.starts_with("LMOT|")) return std::nullopt;
    auto parts = split(text);
    if (parts.size() != 3) return std::nullopt;
    Trigger t;
    t.group = std::clamp(geode::utils::numFromString<int>(parts[1]).unwrapOr(1), 1, 9999);
    t.mode = std::clamp(geode::utils::numFromString<int>(parts[2]).unwrapOr(0), 0, 2);
    return t;
}

std::string extensionOf(Entry const& entry) {
    auto dot = entry.path.find_last_of('.');
    return dot == std::string::npos ? "" : lower(entry.path.substr(dot + 1));
}

Result<> saveDownload(std::string const& id, std::string const& ext, std::vector<uint8_t> const& data) {
    if (data.empty() || data.size() > 50u * 1024 * 1024) return Err("Archivo vacio o demasiado grande");
    if (hashId(data) != id) return Err("El archivo descargado no coincide");
    auto target = mediaDir() / toPath(id + "_descarga." + ext);
    std::ofstream out(target, std::ios::binary);
    out.write(reinterpret_cast<char const*>(data.data()), data.size());
    out.close();
    if (!out) return Err("No se pudo guardar");
    clearCache();
    return Ok();
}

Ref<CCTexture2D> makeTexture(void const* rgba, int width, int height) {
    Ref<CCTexture2D> result;
    auto tex = new CCTexture2D();
    if (tex->initWithData(rgba, kCCTexture2DPixelFormat_RGBA8888, width, height,
            CCSize(static_cast<float>(width), static_cast<float>(height)))) {
        result = tex;
    }
    tex->release();
    return result;
}

// Convierte una imagen en una rejilla de circulos de colores
void makeDots(uint8_t const* src, int w, int h, int channels,
        std::vector<uint8_t>& out, int& outW, int& outH) {
    int const longSide = 64, cell = 8;
    int cols = w >= h ? longSide : std::max(1, longSide * w / h);
    int rows = h >= w ? longSide : std::max(1, longSide * h / w);
    outW = cols * cell;
    outH = rows * cell;
    out.assign(static_cast<size_t>(outW) * outH * 4, 0);
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            int sx = (2 * col + 1) * w / (2 * cols);
            int sy = (2 * row + 1) * h / (2 * rows);
            uint8_t const* p = src + (static_cast<size_t>(sy) * w + sx) * channels;
            uint8_t alpha = channels == 4 ? p[3] : 255;
            for (int y = 0; y < cell; ++y) {
                for (int x = 0; x < cell; ++x) {
                    float dx = x - 3.5f, dy = y - 3.5f;
                    if (dx * dx + dy * dy > 13.f) continue;
                    auto d = out.data() + (static_cast<size_t>(row * cell + y) * outW + col * cell + x) * 4;
                    d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = alpha;
                }
            }
        }
    }
}

CCTexture2D* dotsTexture(Entry const& entry) {
    if (auto it = s_dots.find(entry.id); it != s_dots.end()) return it->second;
    auto data = readAll(toPath(entry.path));
    if (data.empty()) return nullptr;
    auto format = lower(entry.path).ends_with(".png") ? CCImage::kFmtPng : CCImage::kFmtJpg;
    auto image = new CCImage();
    Ref<CCTexture2D> texture;
    if (image->initWithImageData(data.data(), static_cast<int>(data.size()), format) && image->getData()) {
        std::vector<uint8_t> dots;
        int w = 0, h = 0;
        makeDots(image->getData(), image->getWidth(), image->getHeight(),
            image->hasAlpha() ? 4 : 3, dots, w, h);
        texture = makeTexture(dots.data(), w, h);
    }
    image->release();
    if (texture) s_dots[entry.id] = texture;
    return texture;
}

// Los archivos se llaman <hash>_<nombre>.<ext>
std::vector<Entry> list() {
    std::vector<Entry> out;
    std::error_code ec;
    for (auto const& it : fs::directory_iterator(mediaDir(), ec)) {
        auto file = toUtf8(it.path().filename());
        auto sep = file.find('_');
        if (sep != 16) continue;
        auto ext = lower(toUtf8(it.path().extension()));
        out.push_back({ file.substr(0, sep), file.substr(sep + 1), toUtf8(it.path()), ext == ".mp4" });
    }
    std::sort(out.begin(), out.end(), [](auto const& a, auto const& b) { return a.name < b.name; });
    return out;
}

std::optional<Entry> find(std::string const& id) {
    for (auto& e : list()) if (e.id == id) return e;
    return std::nullopt;
}

Result<> import(std::string const& source, bool video) {
    auto path = toPath(source);
    auto ext = lower(toUtf8(path.extension()));
    bool ok = video ? ext == ".mp4" : (ext == ".png" || ext == ".jpg" || ext == ".jpeg");
    if (!ok) return Err("Formato no admitido");

    std::error_code ec;
    auto size = fs::file_size(path, ec);
    if (ec || size == 0) return Err("No se pudo leer el archivo");
    if (size > 256ull * 1024 * 1024) return Err("El archivo supera 256 MB");

    auto data = readAll(path);
    if (data.size() != size) return Err("Lectura incompleta");

    std::string name;
    for (char c : toUtf8(path.stem())) {
        bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        name += safe ? c : '-';
        if (name.size() == 32) break;
    }
    auto id = hashId(data);
    if (find(id)) return Ok();

    auto target = mediaDir() / toPath(id + "_" + name + ext);
    std::ofstream out(target, std::ios::binary);
    out.write(reinterpret_cast<char const*>(data.data()), data.size());
    out.close();
    if (!out) {
        fs::remove(target, ec);
        return Err("No se pudo guardar la copia");
    }
    s_sizes.erase(id);
    return Ok();
}

bool remove(Entry const& entry) {
    std::error_code ec;
    bool done = fs::remove(toPath(entry.path), ec);
    if (done) clearCache();
    return done;
}

CCTexture2D* imageTexture(Entry const& entry) {
    if (auto it = s_textures.find(entry.id); it != s_textures.end()) return it->second;
    auto data = readAll(toPath(entry.path));
    if (data.empty()) return nullptr;

    auto format = lower(entry.path).ends_with(".png") ? CCImage::kFmtPng : CCImage::kFmtJpg;
    auto image = new CCImage();
    Ref<CCTexture2D> texture;
    int max = CCConfiguration::sharedConfiguration()->getMaxTextureSize();
    if (image->initWithImageData(data.data(), static_cast<int>(data.size()), format)
        && image->getWidth() <= max && image->getHeight() <= max) {
        auto tex = new CCTexture2D();
        if (tex->initWithImage(image)) texture = tex;
        tex->release();
    }
    image->release();
    if (texture) s_textures[entry.id] = texture;
    return texture;
}

CCSize baseSize(std::string const& id) {
    if (auto it = s_sizes.find(id); it != s_sizes.end()) return it->second;
    float w = 1.f, h = 1.f;
    if (auto entry = find(id)) {
        if (entry->video) {
            int vw = 0, vh = 0;
            if (VideoDecoder::probe(entry->path, vw, vh)) { w = vw; h = vh; }
        }
        else if (auto tex = imageTexture(*entry)) {
            w = tex->getPixelsWide();
            h = tex->getPixelsHigh();
        }
    }
    // El lado mayor mide 90 unidades (3 bloques) a escala 1
    float k = 90.f / std::max(w, h);
    return s_sizes[id] = CCSize{ w * k, h * k };
}

void clearCache() {
    s_textures.clear();
    s_dots.clear();
    s_sizes.clear();
}
}

$on_game(TexturesLoaded) {
    media::clearCache();
}

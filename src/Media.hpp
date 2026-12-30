#pragma once
#include <Geode/Geode.hpp>
#include <optional>
#include <string>
#include <vector>

namespace media {
struct Entry {
    std::string id, name, path;
    bool video = false;
};

// Configuracion que viaja dentro del nivel, en el texto del objeto:
// LMO1|id|opacidad|usarCanal|delante|estilo|extension
struct Marker {
    std::string id;
    int opacity = 100;
    bool tint = false;
    bool front = false;
    int style = 0; // 0 normal, 1 puntitos
    std::string ext;
    std::string str() const;
};

// Objeto trigger: LMOT|grupo|modo  (0 normal, 1 puntitos, 2 ocultar)
struct Trigger {
    int group = 1;
    int mode = 1;
    std::string str() const;
};
std::optional<Trigger> parseTrigger(std::string const& text);

std::optional<Marker> parse(std::string const& text);
std::vector<Entry> list();
std::optional<Entry> find(std::string const& id);
geode::Result<> import(std::string const& utf8Source, bool video);
bool remove(Entry const& entry);
cocos2d::CCTexture2D* imageTexture(Entry const& entry);
std::string extensionOf(Entry const& entry);
geode::Result<> saveDownload(std::string const& id, std::string const& ext, std::vector<uint8_t> const& data);
cocos2d::CCTexture2D* dotsTexture(Entry const& entry);
geode::Ref<cocos2d::CCTexture2D> makeTexture(void const* rgba, int width, int height);
void makeDots(uint8_t const* src, int width, int height, int channels,
    std::vector<uint8_t>& out, int& outWidth, int& outHeight);
cocos2d::CCSize baseSize(std::string const& id); // en unidades del nivel
void clearCache();
}

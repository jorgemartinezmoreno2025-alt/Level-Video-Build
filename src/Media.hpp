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
// LMO1|id|opacidad|usarCanal|delante
struct Marker {
    std::string id;
    int opacity = 100;
    bool tint = false;
    bool front = false;
    std::string str() const;
};

std::optional<Marker> parse(std::string const& text);
std::vector<Entry> list();
std::optional<Entry> find(std::string const& id);
geode::Result<> import(std::string const& utf8Source, bool video);
bool remove(Entry const& entry);
cocos2d::CCTexture2D* imageTexture(Entry const& entry);
cocos2d::CCSize baseSize(std::string const& id); // en unidades del nivel
void clearCache();
}

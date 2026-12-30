#include "Embed.hpp"
#include <Geode/utils/base64.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>

using namespace geode::prelude;

namespace {
constexpr size_t LIMIT = 2 * 1024 * 1024; // tamano maximo dentro del nivel
constexpr size_t PIECE = 16000;           // letras por objeto
constexpr int MAX_PIECES = 200;

// Un trozo es: LMOF|id|extension|numero|total|datos
struct Archive {
    std::string ext;
    std::vector<std::string> parts;
};
}

namespace media {
Result<> embed(LevelEditorLayer* layer, Entry const& entry, float x) {
    std::ifstream in(std::filesystem::path(std::u8string(entry.path.begin(), entry.path.end())), std::ios::binary);
    std::vector<uint8_t> data{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
    if (data.empty()) return Err("No se pudo leer el archivo");
    if (data.size() > LIMIT) return Err("Pesa mas de 2 MB: no cabe en el nivel");

    auto prefix = "LMOF|" + entry.id + "|";
    for (auto object : CCArrayExt<GameObject*>(layer->m_objects)) {
        if (object->m_objectID != 914) continue;
        std::string text = static_cast<TextGameObject*>(object)->m_text;
        if (text.starts_with(prefix)) return Ok(); // ya esta dentro
    }

    auto encoded = utils::base64::encode(data, utils::base64::Base64Variant::Url);
    size_t total = (encoded.size() + PIECE - 1) / PIECE;
    for (size_t i = 0; i < total; ++i) {
        // Se colocan arriba del todo, donde no estorban
        auto object = typeinfo_cast<TextGameObject*>(layer->createObject(914, { x, 2400.f }, true));
        if (!object) return Err("No se pudo guardar en el nivel");
        object->updateTextObject(fmt::format("{}{}|{}|{}|{}",
            prefix, extensionOf(entry), i, total, encoded.substr(i * PIECE, PIECE)), false);
    }
    return Ok();
}

void restore(std::vector<std::string> const& texts) {
    std::map<std::string, Archive> files;
    for (auto const& text : texts) {
        // LMOF|<16>|...
        if (!text.starts_with("LMOF|") || text.size() < 22 || text[21] != '|') continue;
        auto id = text.substr(5, 16);
        if (id.find_first_not_of("0123456789abcdef") != std::string::npos) continue;

        auto a = text.find('|', 22);
        if (a == std::string::npos) continue;
        auto b = text.find('|', a + 1);
        if (b == std::string::npos) continue;
        auto c = text.find('|', b + 1);
        if (c == std::string::npos) continue;

        auto ext = text.substr(22, a - 22);
        if (ext != "png" && ext != "jpg" && ext != "jpeg" && ext != "mp4") continue;
        int index = utils::numFromString<int>(text.substr(a + 1, b - a - 1)).unwrapOr(-1);
        int total = utils::numFromString<int>(text.substr(b + 1, c - b - 1)).unwrapOr(0);
        if (total < 1 || total > MAX_PIECES || index < 0 || index >= total) continue;

        auto& file = files[id];
        if (file.parts.empty()) {
            file.ext = ext;
            file.parts.resize(total);
        }
        if (index < static_cast<int>(file.parts.size())) file.parts[index] = text.substr(c + 1);
    }

    for (auto const& [id, file] : files) {
        if (find(id)) continue;
        if (std::any_of(file.parts.begin(), file.parts.end(), [](auto const& p) { return p.empty(); })) continue;
        std::string joined;
        for (auto const& part : file.parts) joined += part;
        auto data = utils::base64::decode(joined);
        if (data.isErr()) continue;
        // saveDownload comprueba que el archivo coincide con su id
        if (saveDownload(id, file.ext, data.unwrap()).isErr()) log::warn("Archivo del nivel danado: {}", id);
    }
}
}

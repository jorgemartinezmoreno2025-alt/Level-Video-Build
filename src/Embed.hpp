#pragma once
#include "Media.hpp"

namespace media {
// Guarda el archivo dentro del nivel, en objetos de texto ocultos
geode::Result<> embed(LevelEditorLayer* layer, Entry const& entry, float x);
// Reconstruye los archivos que vienen dentro del nivel
void restore(std::vector<std::string> const& texts);
}

#pragma once
#include "Media.hpp"

namespace media {
// Construye la foto o el video con objetos reales de Geometry Dash (puntos sin colision)
void placeDotObjects(EditorUI* editor, Entry const& entry, bool front);
}

#include "Dots.hpp"
#include "VideoDecoder.hpp"
#include <Geode/ui/Notification.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <unordered_set>

using namespace geode::prelude;

namespace {
constexpr int DOT_ID = 1764;     // punto decorativo del juego
constexpr float CELL = 7.5f;     // un cuarto de bloque
constexpr int IMAGE_SIDE = 40;   // puntos del lado mayor de una foto
constexpr int VIDEO_SIDE = 24;   // puntos del lado mayor de un video
constexpr size_t FRAMES = 10;    // fotogramas capturados de un video
constexpr float FRAME_TIME = .2f;

struct Frame {
    std::vector<uint8_t> pixels;
    int width = 0, height = 0, channels = 4;
};

void notify(std::string const& text, bool ok = false) {
    Notification::create(text, ok ? NotificationIcon::Success : NotificationIcon::Error)->show();
}

// Grupos que el nivel todavia no usa
std::vector<int> freeGroups(LevelEditorLayer* layer, size_t count) {
    std::unordered_set<int> used;
    for (auto object : CCArrayExt<GameObject*>(layer->m_objects)) {
        if (object->m_groups) {
            for (int i = 0; i < object->m_groupCount; ++i) used.insert(object->m_groups->at(i));
        }
        if (auto effect = typeinfo_cast<EffectGameObject*>(object)) {
            used.insert(effect->m_targetGroupID);
            used.insert(effect->m_centerGroupID);
        }
    }
    std::vector<int> out;
    for (int id = 1; id <= 9999 && out.size() < count; ++id) {
        if (!used.contains(id)) out.push_back(id);
    }
    return out;
}

// Color RGB expresado como cambio HSV sobre el canal blanco
std::string hsvFromWhite(int r, int g, int b) {
    float rf = r / 255.f, gf = g / 255.f, bf = b / 255.f;
    float high = std::max({ rf, gf, bf });
    float range = high - std::min({ rf, gf, bf });
    float hue = 0.f;
    if (range > 0.f) {
        if (high == rf) hue = 60.f * ((gf - bf) / range);
        else if (high == gf) hue = 60.f * ((bf - rf) / range + 2.f);
        else hue = 60.f * ((rf - gf) / range + 4.f);
    }
    if (hue > 180.f) hue -= 360.f;
    float saturation = high > 0.f ? range / high : 0.f;
    return fmt::format("{:.0f}a{:.2f}a{:.2f}a1a1", hue, saturation, high - 1.f);
}

void addDots(std::string& out, Frame const& frame, int longSide, CCPoint center,
        float scale, int layerZ, std::string const& groups, int& count) {
    int w = frame.width, h = frame.height;
    int cols = w >= h ? longSide : std::max(1, longSide * w / h);
    int rows = h >= w ? longSide : std::max(1, longSide * h / w);
    float left = center.x - cols * CELL / 2.f + CELL / 2.f;
    float top = center.y + rows * CELL / 2.f - CELL / 2.f;
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            int sx = (2 * col + 1) * w / (2 * cols);
            int sy = (2 * row + 1) * h / (2 * rows);
            uint8_t const* p = frame.pixels.data() + (static_cast<size_t>(sy) * w + sx) * frame.channels;
            if (frame.channels == 4 && p[3] < 128) continue;
            auto color = hsvFromWhite(p[0], p[1], p[2]);
            // 21/22 canal blanco, 41-44 HSV, 121 no se puede tocar
            out += fmt::format(
                "1,{},2,{:.2f},3,{:.2f},21,1011,22,1011,41,1,42,1,43,{},44,{},"
                "24,{},25,2,32,{:.3f},57,{},64,1,67,1,121,1;",
                DOT_ID, left + col * CELL, top - row * CELL - 90.f,
                color, color, layerZ, scale, groups);
            ++count;
        }
    }
}

std::string toggle(float y, int target, bool on, int ownGroup = 0) {
    auto text = fmt::format("1,1049,2,0,3,{:.0f},36,1,51,{},56,{}", y, target, on ? 1 : 0);
    if (ownGroup) text += fmt::format(",57,{},62,1,87,1", ownGroup);
    return text + ";";
}

std::string spawn(float y, int target, float delay, int ownGroup = 0) {
    auto text = fmt::format("1,1268,2,0,3,{:.0f},36,1,51,{},63,{:.2f}", y, target, delay);
    if (ownGroup) text += fmt::format(",57,{},62,1,87,1", ownGroup);
    return text + ";";
}

void build(EditorUI* editor, std::vector<Frame> const& frames, int longSide, bool front) {
    auto layer = editor->m_editorLayer;
    bool animated = frames.size() > 1;
    size_t n = frames.size();
    auto groups = freeGroups(layer, animated ? 1 + 2 * n : 1);
    if (groups.size() < (animated ? 1 + 2 * n : 1)) return notify("No quedan grupos libres");

    auto name = ObjectToolbox::sharedState()->intKeyToFrame(DOT_ID);
    auto sprite = CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName(name);
    if (!sprite) return notify("No se encontro el objeto punto");
    float scale = CELL * 1.15f / std::max(1.f, sprite->getOriginalSize().width);

    auto win = CCDirector::sharedDirector()->getWinSize();
    auto center = layer->m_objectLayer->convertToNodeSpace({ win.width / 2, win.height / 2 });
    int layerZ = front ? 7 : 1;

    std::string text;
    int count = 0;
    for (size_t i = 0; i < n; ++i) {
        auto own = animated
            ? fmt::format("{}.{}", groups[0], groups[1 + i])
            : fmt::format("{}", groups[0]);
        addDots(text, frames[i], longSide, center, scale, layerZ, own, count);
    }
    if (count == 0) return notify("La imagen es transparente");

    if (animated) {
        // Al empezar solo se ve el primer fotograma y arranca el bucle
        float y = 900.f;
        for (size_t i = 1; i < n; ++i, y += 30.f) text += toggle(y, groups[1 + i], false);
        text += spawn(y, groups[1 + n], 0.f);
        for (size_t i = 0; i < n; ++i) {
            int own = groups[1 + n + i];
            y += 30.f;
            text += toggle(y, groups[1 + i], true, own);
            y += 30.f;
            text += toggle(y, groups[1 + (i + n - 1) % n], false, own);
            y += 30.f;
            text += spawn(y, groups[1 + n + (i + 1) % n], FRAME_TIME, own);
        }
    }

    layer->createObjectsFromString(text, false, false);
    notify(fmt::format("{} puntos creados. Grupo {}", count, groups[0]), true);
}

// Va guardando fotogramas mientras el video avanza
class DotRecorder : public CCNode {
    std::unique_ptr<VideoDecoder> m_decoder;
    EditorUI* m_editor = nullptr;
    Frame m_latest;
    std::vector<Frame> m_frames;
    float m_waited = 0.f;
    float m_timer = FRAME_TIME;
    bool m_front = false;

    void finish() {
        this->unscheduleUpdate();
        Loader::get()->queueInMainThread([self = Ref(this)] {
            if (!self->getParent()) return;
            if (self->m_frames.empty()) notify("No se pudo leer el video");
            else build(self->m_editor, self->m_frames, VIDEO_SIDE, self->m_front);
            self->removeFromParent();
        });
    }

public:
    static void start(EditorUI* editor, std::string const& path, bool front) {
        auto node = new DotRecorder();
        node->init();
        node->autorelease();
        node->m_editor = editor;
        node->m_front = front;
        node->m_decoder = std::make_unique<VideoDecoder>(path);
        editor->addChild(node);
        node->scheduleUpdate();
        notify("Capturando el video, espera...", true);
    }

    void update(float dt) override {
        std::vector<uint8_t> pixels;
        int w = 0, h = 0;
        if (m_decoder->poll(pixels, w, h) && w > 0 && h > 0) m_latest = { std::move(pixels), w, h, 4 };
        if (m_latest.pixels.empty()) {
            m_waited += dt;
            if (m_waited > 10.f) this->finish();
            return;
        }
        m_timer += dt;
        if (m_timer < FRAME_TIME) return;
        m_timer = 0.f;
        m_frames.push_back(m_latest);
        if (m_frames.size() >= FRAMES) this->finish();
    }
};

Frame loadImage(std::string const& utf8Path) {
    Frame frame;
    std::ifstream in(std::filesystem::path(std::u8string(utf8Path.begin(), utf8Path.end())), std::ios::binary);
    std::vector<uint8_t> data{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
    if (data.empty()) return frame;

    bool png = utf8Path.ends_with(".png") || utf8Path.ends_with(".PNG");
    auto image = new CCImage();
    if (image->initWithImageData(data.data(), static_cast<int>(data.size()),
            png ? CCImage::kFmtPng : CCImage::kFmtJpg) && image->getData()) {
        frame.width = image->getWidth();
        frame.height = image->getHeight();
        frame.channels = image->hasAlpha() ? 4 : 3;
        auto from = image->getData();
        frame.pixels.assign(from, from + static_cast<size_t>(frame.width) * frame.height * frame.channels);
    }
    image->release();
    return frame;
}
}

namespace media {
void placeDotObjects(EditorUI* editor, Entry const& entry, bool front) {
    if (entry.video) return DotRecorder::start(editor, entry.path, front);
    auto frame = loadImage(entry.path);
    if (frame.pixels.empty()) return notify("No se pudo leer la imagen");
    build(editor, { frame }, IMAGE_SIDE, front);
}
}

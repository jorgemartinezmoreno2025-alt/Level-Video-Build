#include "Embed.hpp"
#include "Popup.hpp"
#include "VideoDecoder.hpp"
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/TextGameObject.hpp>
#include <Geode/utils/base64.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

using namespace geode::prelude;

namespace {
// Oculta las letras del objeto ancla
void hideGlyphs(CCNode* object) {
    if (auto children = object->getChildren()) {
        for (auto child : CCArrayExt<CCNode*>(children)) child->setVisible(false);
    }
}

// Menu con un boton que se pulsa o se arrastra
class DraggableMenu : public CCMenu {
    CCPoint m_touchStart;
    CCPoint m_menuStart;
    bool m_dragging = false;

public:
    static DraggableMenu* create() {
        auto menu = new DraggableMenu();
        menu->init();
        menu->autorelease();
        return menu;
    }

    // Mantiene el boton dentro de la pantalla
    static CCPoint clampToScreen(CCPoint pos) {
        auto win = CCDirector::sharedDirector()->getWinSize();
        return {
            std::clamp(pos.x, 20.f, win.width - 20.f),
            std::clamp(pos.y, 20.f, win.height - 20.f)
        };
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!CCMenu::ccTouchBegan(touch, event)) return false;
        m_touchStart = touch->getLocation();
        m_menuStart = this->getPosition();
        m_dragging = false;
        return true;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent* event) override {
        auto point = touch->getLocation();
        float dx = point.x - m_touchStart.x;
        float dy = point.y - m_touchStart.y;
        if (!m_dragging) {
            if (dx * dx + dy * dy < 64.f) return;
            m_dragging = true;
            CCMenu::ccTouchCancelled(touch, event);
        }
        this->setPosition(clampToScreen({ m_menuStart.x + dx, m_menuStart.y + dy }));
    }

    void ccTouchEnded(CCTouch* touch, CCEvent* event) override {
        if (!m_dragging) return CCMenu::ccTouchEnded(touch, event);
        m_dragging = false;
        Mod::get()->setSavedValue<double>("button-x", this->getPositionX());
        Mod::get()->setSavedValue<double>("button-y", this->getPositionY());
    }

    void ccTouchCancelled(CCTouch* touch, CCEvent* event) override {
        if (!m_dragging) return CCMenu::ccTouchCancelled(touch, event);
        m_dragging = false;
    }
};

class MediaOverlay : public CCNode {
    struct Video {
        std::unique_ptr<VideoDecoder> decoder;
        Ref<CCTexture2D> texture, dots;
        int width = 0, height = 0;
    };
    struct Item {
        Ref<TextGameObject> object;
        Ref<CCSprite> sprite;
        media::Marker marker;
        std::string text;
        Ref<CCTexture2D> normal, dots;
        int shown = 0;
    };
    struct Switch {
        Ref<TextGameObject> object;
        media::Trigger data;
    };

    GJBaseGameLayer* m_game = nullptr;
    std::unordered_map<TextGameObject*, Item> m_items;
    std::unordered_map<std::string, Video> m_videos;
    unsigned int m_count = 0;
    float m_timer = 0.f;
    std::vector<Switch> m_switches;
    std::unordered_set<TextGameObject*> m_pieces;
    bool m_editor = false;

    static constexpr int TAG = 0x4C4D4F;

public:
    static void attach(GJBaseGameLayer* game, bool editor) {
        if (!game->m_objectLayer || game->m_objectLayer->getChildByTag(TAG)) return;
        auto node = new MediaOverlay();
        node->init();
        node->autorelease();
        node->m_game = game;
        node->m_editor = editor;
        node->setTag(TAG);
        game->m_objectLayer->addChild(node);
        node->scheduleUpdate();
    }

    static MediaOverlay* get(GJBaseGameLayer* game) {
        return static_cast<MediaOverlay*>(game->m_objectLayer->getChildByTag(TAG));
    }

    void restartVideos() {
        for (auto& [id, video] : m_videos) if (video.decoder) video.decoder->restart();
    }

    void update(float dt) override {
        auto objects = m_game->m_objects;
        if (!objects) return;
        m_timer += dt;
        if (objects->count() != m_count || m_timer > .5f) {
            m_count = objects->count();
            m_timer = 0.f;
            this->scan(objects);
        }
        this->updateVideos();

        // Los triggers actuan durante la partida y en el modo de prueba del editor
        bool playing = !m_editor || m_game->m_playbackMode != PlaybackMode::Not;
        if (!m_editor) for (auto& s : m_switches) hideGlyphs(s.object);
        for (auto& [key, item] : m_items) {
            this->sync(item);
            this->applyMode(item, playing ? this->modeFor(item) : item.marker.style);
        }
    }

private:
    // Saca los archivos que vienen dentro del nivel
    void unpack(CCArray* objects) {
        std::vector<std::string> texts;
        for (auto object : CCArrayExt<GameObject*>(objects)) {
            if (object->m_objectID != 914) continue;
            auto text = static_cast<TextGameObject*>(object);
            if (m_pieces.contains(text)) continue;
            std::string value = text->m_text;
            if (!value.starts_with("LMOF|")) continue;
            m_pieces.insert(text);
            hideGlyphs(text);
            texts.push_back(std::move(value));
        }
        if (!texts.empty()) media::restore(texts);
    }

    void scan(CCArray* objects) {
        this->unpack(objects);
        std::unordered_set<TextGameObject*> alive;
        m_switches.clear();
        for (auto object : CCArrayExt<GameObject*>(objects)) {
            if (object->m_objectID != 914) continue;
            auto text = static_cast<TextGameObject*>(object);
            if (m_pieces.contains(text)) continue;
            if (auto trigger = media::parseTrigger(text->m_text)) {
                m_switches.push_back({ text, *trigger });
                continue;
            }
            auto marker = media::parse(text->m_text);
            if (!marker) continue;
            alive.insert(text);
            auto it = m_items.find(text);
            if (it != m_items.end() && it->second.text == text->m_text) continue;
            if (it != m_items.end()) this->drop(it->second);
            m_items[text] = this->makeItem(text, *marker);
        }
        for (auto it = m_items.begin(); it != m_items.end();) {
            if (alive.contains(it->first)) ++it;
            else {
                this->drop(it->second);
                it = m_items.erase(it);
            }
        }
    }

    void drop(Item& item) {
        if (item.sprite) item.sprite->removeFromParent();
    }

    Item makeItem(TextGameObject* object, media::Marker const& marker) {
        Item item{ object, nullptr, marker, object->m_text };
        auto entry = media::find(marker.id);
        if (entry && !entry->video) {
            item.normal = media::imageTexture(*entry);
            item.dots = media::dotsTexture(*entry);
        }
        if (entry && entry->video && VideoDecoder::supported()) {
            auto& video = m_videos[marker.id];
            if (!video.decoder) this->openVideo(video, entry->path);
            item.normal = video.texture;
            item.dots = video.dots;
        }
        CCSprite* sprite = nullptr;
        if (item.normal) sprite = CCSprite::createWithTexture(item.normal);
        // Archivo ausente o no compatible: marcador visible
        else sprite = CCSprite::createWithSpriteFrameName("GJ_deleteIcon_001.png");
        if (sprite) m_game->m_objectLayer->addChild(sprite, marker.front ? 1000 : -1000);
        item.sprite = sprite;
        return item;
    }

    void openVideo(Video& video, std::string const& path) {
        video.decoder = std::make_unique<VideoDecoder>(path);
        int w = 0, h = 0;
        if (!VideoDecoder::probe(path, w, h)) return;
        std::vector<uint8_t> black(static_cast<size_t>(w) * h * 4, 0);
        video.texture = media::makeTexture(black.data(), w, h);
        video.width = w;
        video.height = h;
        std::vector<uint8_t> dots;
        int dw = 0, dh = 0;
        media::makeDots(black.data(), w, h, 4, dots, dw, dh);
        video.dots = media::makeTexture(dots.data(), dw, dh);
    }

    static void upload(CCTexture2D* texture, std::vector<uint8_t> const& pixels, int w, int h) {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
        ccGLBindTexture2D(texture->getName());
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
#endif
    }

    void updateVideos() {
        std::vector<uint8_t> pixels, dots;
        for (auto& [id, video] : m_videos) {
            if (!video.decoder || !video.texture) continue;
            int w = 0, h = 0;
            if (!video.decoder->poll(pixels, w, h) || w != video.width || h != video.height) continue;
            upload(video.texture, pixels, w, h);
            bool needsDots = false;
            for (auto& [key, item] : m_items) {
                if (item.marker.id == id && item.shown == 1) needsDots = true;
            }
            if (!needsDots || !video.dots) continue;
            int dw = 0, dh = 0;
            media::makeDots(pixels.data(), w, h, 4, dots, dw, dh);
            upload(video.dots, dots, dw, dh);
        }
    }

    // El ultimo trigger que el jugador ya ha pasado manda
    int modeFor(Item const& item) {
        int mode = item.marker.style;
        TextGameObject* object = item.object;
        if (!m_game->m_player1 || !object->m_groups) return mode;
        float playerX = m_game->m_player1->getPositionX();
        float best = -1000000.f;
        for (auto& s : m_switches) {
            float x = s.object->getPositionX();
            if (x > playerX || x <= best) continue;
            for (int i = 0; i < object->m_groupCount; ++i) {
                if (object->m_groups->at(i) == s.data.group) {
                    mode = s.data.mode;
                    best = x;
                    break;
                }
            }
        }
        return mode;
    }

    void applyMode(Item& item, int mode) {
        CCSprite* sprite = item.sprite;
        if (!sprite) return;
        if (mode == 2) sprite->setVisible(false);
        if (mode == item.shown || mode == 2) return;
        CCTexture2D* texture = mode == 1 ? item.dots.data() : item.normal.data();
        if (!texture) return;
        auto size = texture->getContentSize();
        sprite->setTexture(texture);
        sprite->setTextureRect({ 0.f, 0.f, size.width, size.height });
        item.shown = mode;
    }

    void sync(Item& item) {
        TextGameObject* object = item.object;
        CCSprite* sprite = item.sprite;
        hideGlyphs(object);
        if (!sprite) return;
        auto base = media::baseSize(item.marker.id);
        auto size = sprite->getContentSize();
        if (size.width <= 0 || size.height <= 0) return;

        sprite->setPosition(object->getPosition());
        sprite->setRotationX(object->getRotationX());
        sprite->setRotationY(object->getRotationY());
        sprite->setScaleX(base.width / size.width * object->getScaleX());
        sprite->setScaleY(base.height / size.height * object->getScaleY());
        sprite->setFlipX(object->isFlipX());
        sprite->setFlipY(object->isFlipY());

        ccColor3B color = item.marker.tint ? object->getColor() : ccColor3B{ 255, 255, 255 };
        if (object->m_isSelected) color = { 130, 255, 130 };
        sprite->setColor(color);
        float alpha = item.marker.opacity / 100.f * object->groupOpacityMod();
        sprite->setOpacity(static_cast<GLubyte>(std::clamp(alpha, 0.f, 1.f) * 255));
        sprite->setVisible(!object->m_isGroupDisabled);
    }
};
}

class $modify(LMOTextObject, TextGameObject) {
    // Conserva la configuracion en m_text para que se guarde, sin mostrar letras
    void hideMarker(std::string const& text, media::Marker const& marker, bool defaultFont) {
        TextGameObject::updateTextObject(".", defaultFont);
        hideGlyphs(this);
        m_text = text;
        this->setContentSize(media::baseSize(marker.id));
    }

    // El trigger se ve en el editor con un nombre corto
    void showTrigger(std::string const& text, media::Trigger const& trigger, bool defaultFont) {
        char const* names[] = { "NORMAL", "PUNTOS", "OCULTAR" };
        TextGameObject::updateTextObject(
            fmt::format("MEDIA G{} {}", trigger.group, names[trigger.mode]), defaultFont);
        m_text = text;
    }

    void updateTextObject(std::string text, bool defaultFont) {
        if (text.starts_with("LMOF|")) {
            TextGameObject::updateTextObject(".", defaultFont);
            hideGlyphs(this);
            m_text = text;
            return;
        }
        if (auto marker = media::parse(text)) this->hideMarker(text, *marker, defaultFont);
        else if (auto trigger = media::parseTrigger(text)) this->showTrigger(text, *trigger, defaultFont);
        else TextGameObject::updateTextObject(std::move(text), defaultFont);
    }

    void customObjectSetup(std::vector<std::string>& values, std::vector<void*>& exists) {
        // Los trozos de archivo son muy largos: no se dibujan sus letras
        std::string piece;
        if (values.size() > 31) {
            auto decoded = utils::base64::decodeString(values[31]);
            if (decoded.isOk() && decoded.unwrap().starts_with("LMOF|")) {
                piece = decoded.unwrap();
                values[31] = utils::base64::encode(std::string_view("."));
            }
        }
        TextGameObject::customObjectSetup(values, exists);
        if (!piece.empty()) {
            m_text = piece;
            hideGlyphs(this);
            return;
        }
        std::string text = m_text;
        if (auto marker = media::parse(text)) this->hideMarker(text, *marker, false);
        else if (auto trigger = media::parseTrigger(text)) this->showTrigger(text, *trigger, false);
    }
};

class $modify(LMOPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        MediaOverlay::attach(this, false);
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (m_objectLayer) {
            if (auto overlay = MediaOverlay::get(this)) overlay->restartVideos();
        }
    }
};

class $modify(LMOEditorLayer, LevelEditorLayer) {
    bool init(GJGameLevel* level, bool noUI) {
        if (!LevelEditorLayer::init(level, noUI)) return false;
        MediaOverlay::attach(this, true);
        return true;
    }
};

class $modify(LMOEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;
        auto logo = geode::createModLogo(Mod::get());
        logo->setScale(36.f / logo->getContentSize().width);
        auto button = CCMenuItemExt::createSpriteExtra(logo, [this](auto) {
            MediaPopup::create(this)->show();
        });
        button->setID("open-media"_spr);

        auto menu = DraggableMenu::create();
        menu->setID("media-menu"_spr);
        float height = CCDirector::sharedDirector()->getWinSize().height;
        menu->setPosition(DraggableMenu::clampToScreen({
            static_cast<float>(Mod::get()->getSavedValue<double>("button-x", 35.0)),
            static_cast<float>(Mod::get()->getSavedValue<double>("button-y", height * .65))
        }));
        menu->addChild(button);
        this->addChild(menu, 100);
        return true;
    }
};

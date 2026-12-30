#include "Media.hpp"
#include "Popup.hpp"
#include "VideoDecoder.hpp"
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/TextGameObject.hpp>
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
        Ref<CCTexture2D> texture;
        int width = 0, height = 0;
    };
    struct Item {
        Ref<TextGameObject> object;
        Ref<CCSprite> sprite;
        media::Marker marker;
        std::string text;
    };

    GJBaseGameLayer* m_game = nullptr;
    std::unordered_map<TextGameObject*, Item> m_items;
    std::unordered_map<std::string, Video> m_videos;
    unsigned int m_count = 0;
    float m_timer = 0.f;

    static constexpr int TAG = 0x4C4D4F;

public:
    static void attach(GJBaseGameLayer* game) {
        if (!game->m_objectLayer || game->m_objectLayer->getChildByTag(TAG)) return;
        auto node = new MediaOverlay();
        node->init();
        node->autorelease();
        node->m_game = game;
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
        for (auto& [key, item] : m_items) this->sync(item);
    }

private:
    void scan(CCArray* objects) {
        std::unordered_set<TextGameObject*> alive;
        for (auto object : CCArrayExt<GameObject*>(objects)) {
            if (object->m_objectID != 914) continue;
            auto text = static_cast<TextGameObject*>(object);
            auto marker = media::parse(text->m_text);
            if (!marker) continue;
            alive.insert(text);
            auto it = m_items.find(text);
            if (it != m_items.end() && it->second.text == text->m_text) continue;
            if (it != m_items.end()) this->drop(it->second);
            m_items[text] = Item{ text, this->makeSprite(*marker), *marker, text->m_text };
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

    CCSprite* makeSprite(media::Marker const& marker) {
        auto entry = media::find(marker.id);
        CCTexture2D* texture = nullptr;
        if (entry && !entry->video) texture = media::imageTexture(*entry);
        if (entry && entry->video && VideoDecoder::supported()) {
            auto& video = m_videos[marker.id];
            if (!video.decoder) {
                video.decoder = std::make_unique<VideoDecoder>(entry->path);
                int w = 0, h = 0;
                if (VideoDecoder::probe(entry->path, w, h)) {
                    std::vector<uint8_t> black(static_cast<size_t>(w) * h * 4, 0);
                    auto tex = new CCTexture2D();
                    if (tex->initWithData(black.data(), kCCTexture2DPixelFormat_RGBA8888, w, h,
                            CCSize(static_cast<float>(w), static_cast<float>(h)))) {
                        video.texture = tex;
                        video.width = w;
                        video.height = h;
                    }
                    tex->release();
                }
            }
            texture = video.texture;
        }
        CCSprite* sprite = nullptr;
        if (texture) sprite = CCSprite::createWithTexture(texture);
        else {
            // Archivo ausente o no compatible: marcador visible
            sprite = CCSprite::createWithSpriteFrameName("GJ_deleteIcon_001.png");
        }
        if (sprite) m_game->m_objectLayer->addChild(sprite, marker.front ? 1000 : -1000);
        return sprite;
    }

    void updateVideos() {
        std::vector<uint8_t> pixels;
        for (auto& [id, video] : m_videos) {
            if (!video.decoder || !video.texture) continue;
            int w = 0, h = 0;
            if (!video.decoder->poll(pixels, w, h) || w != video.width || h != video.height) continue;
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
            ccGLBindTexture2D(video.texture->getName());
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
#endif
        }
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

    void updateTextObject(std::string text, bool defaultFont) {
        if (auto marker = media::parse(text)) this->hideMarker(text, *marker, defaultFont);
        else TextGameObject::updateTextObject(std::move(text), defaultFont);
    }

    void customObjectSetup(std::vector<std::string>& values, std::vector<void*>& exists) {
        TextGameObject::customObjectSetup(values, exists);
        std::string text = m_text;
        if (auto marker = media::parse(text)) this->hideMarker(text, *marker, false);
    }
};

class $modify(LMOPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        MediaOverlay::attach(this);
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
        MediaOverlay::attach(this);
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

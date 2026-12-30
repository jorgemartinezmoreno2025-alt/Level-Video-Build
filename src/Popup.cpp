#include "Popup.hpp"
#include "VideoDecoder.hpp"
#include <Geode/ui/Notification.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <algorithm>

using namespace geode::prelude;

static void notify(std::string const& text, bool ok = false) {
    Notification::create(text, ok ? NotificationIcon::Success : NotificationIcon::Error)->show();
}

MediaPopup* MediaPopup::create(EditorUI* editor) {
    auto ret = new MediaPopup();
    if (ret->init(editor)) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool MediaPopup::init(EditorUI* editor) {
    if (!Popup::init(420.f, 270.f)) return false;
    m_editor = editor;
    this->setTitle("Level Media Objects");
    // Un unico menu creado al abrir, para que reciba bien los toques del popup
    m_menu = CCMenu::create();
    m_menu->setPosition({ 0, 0 });
    m_mainLayer->addChild(m_menu, 1);
    this->rebuild();
    return true;
}

void MediaPopup::button(char const* text, CCPoint pos, geode::Function<void()> action, float scale) {
    auto sprite = ButtonSprite::create(text);
    sprite->setScale(scale);
    auto item = CCMenuItemExt::createSpriteExtra(sprite, [action = std::move(action)](auto) mutable {
        action();
    });
    item->setPosition(pos);
    m_menu->addChild(item);
}

void MediaPopup::rebuild() {
    // Siempre se llama fuera de la accion de un boton (ver "redraw")
    m_menu->removeAllChildren();
    if (m_content) m_content->removeFromParent();
    m_content = CCNode::create();
    m_mainLayer->addChild(m_content);

    auto label = [this](std::string const& text, CCPoint pos, float scale) {
        auto l = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
        l->setPosition(pos);
        l->limitLabelWidth(170.f, scale, .1f);
        m_content->addChild(l);
    };
    auto later = [this](auto fn) {
        Loader::get()->queueInMainThread([self = Ref(this), fn] { fn(self.data()); });
    };
    auto redraw = [later] { later([](MediaPopup* p) { p->rebuild(); }); };

    this->button("Importar imagen", { 110, 220 }, [this] { this->pick(false); });
    this->button("Importar video", { 310, 220 }, [this] { this->pick(true); });

    auto entries = media::list();
    int const perPage = 5;
    int pages = std::max(1, (static_cast<int>(entries.size()) + perPage - 1) / perPage);
    m_page = std::clamp(m_page, 0, pages - 1);
    for (int row = 0; row < perPage; ++row) {
        int i = m_page * perPage + row;
        if (i >= static_cast<int>(entries.size())) break;
        auto const& e = entries[i];
        auto text = fmt::format("{}{} {}", e.id == m_selected ? "> " : "",
            e.video ? "[VID]" : "[IMG]", e.name.substr(0, 18));
        this->button(text.c_str(), { 110.f, 185.f - row * 27.f }, [this, id = e.id, redraw] {
            m_selected = id;
            redraw();
        }, .45f);
    }
    if (entries.empty()) label("Sin archivos", { 110, 140 }, .4f);
    this->button("<", { 60, 40 }, [this, redraw] { --m_page; redraw(); });
    label(fmt::format("{}/{}", m_page + 1, pages), { 110, 40 }, .4f);
    this->button(">", { 160, 40 }, [this, redraw] { ++m_page; redraw(); });

    if (auto e = media::find(m_selected); e && !e->video) {
        if (auto tex = media::imageTexture(*e)) {
            auto preview = CCSprite::createWithTexture(tex);
            auto size = preview->getContentSize();
            preview->setScale(std::min(120.f / size.width, 55.f / size.height));
            preview->setPosition({ 310, 180 });
            preview->setOpacity(static_cast<GLubyte>(m_opacity * 255 / 100));
            m_content->addChild(preview);
        }
    }

    this->button("-", { 250, 138 }, [this, redraw] { m_opacity = std::max(0, m_opacity - 10); redraw(); });
    label(fmt::format("Opacidad {}%", m_opacity), { 310, 138 }, .35f);
    this->button("+", { 370, 138 }, [this, redraw] { m_opacity = std::min(100, m_opacity + 10); redraw(); });
    this->button(m_tint ? "Color: canal" : "Color: original", { 310, 108 }, [this, redraw] {
        m_tint = !m_tint;
        redraw();
    });
    this->button(m_front ? "Capa: delante" : "Capa: detras", { 310, 80 }, [this, redraw] {
        m_front = !m_front;
        redraw();
    });
    this->button("Insertar", { 265, 45 }, [this] { this->insert(); });
    this->button("Aplicar", { 355, 45 }, [this] { this->apply(); });
    this->button("Borrar archivo", { 310, 17 }, [this, redraw] {
        auto e = media::find(m_selected);
        if (!e) return notify("Selecciona un archivo");
        createQuickPopup("Borrar", "Los objetos que lo usen quedaran vacios.", "Cancelar", "Borrar",
            [e = *e, redraw](auto, bool yes) mutable {
                if (!yes) return;
                if (!media::remove(e)) notify("No se pudo borrar (cierra el nivel)");
                redraw();
            });
    }, .4f);
}

void MediaPopup::pick(bool video) {
    file::FilePickOptions options;
    if (video) options.filters.push_back({ "Videos", { "*.mp4" } });
    else options.filters.push_back({ "Imagenes", { "*.png", "*.jpg", "*.jpeg" } });

    async::spawn(
        file::pick(file::PickMode::OpenFile, options),
        [self = Ref(this), video](auto result) {
            if (result.isErr()) return notify("No se pudo abrir el selector");
            auto chosen = result.unwrap();
            if (!chosen) return;
            auto imported = media::import(chosen->string(), video);
            if (imported.isErr()) return notify(imported.unwrapErr());
            notify("Archivo importado", true);
            if (self->getParent()) self->rebuild();
        }
    );
}

void MediaPopup::insert() {
    auto entry = media::find(m_selected);
    if (!entry) return notify("Selecciona un archivo");
    if (entry->video && !VideoDecoder::supported()) return notify("El video solo funciona en Windows");

    auto layer = m_editor->m_editorLayer;
    auto win = CCDirector::sharedDirector()->getWinSize();
    auto pos = layer->m_objectLayer->convertToNodeSpace({ win.width / 2, win.height / 2 });
    // 914 es el objeto de texto: no tiene hitbox y GD ya lo guarda en el nivel
    auto object = typeinfo_cast<TextGameObject*>(layer->createObject(914, pos, false));
    if (!object) return notify("No se pudo crear el objeto");
    object->updateTextObject(media::Marker{ m_selected, m_opacity, m_tint, m_front }.str(), false);
    this->onClose(nullptr);
}

void MediaPopup::apply() {
    std::vector<GameObject*> selected;
    if (auto many = m_editor->getSelectedObjects()) {
        for (auto object : CCArrayExt<GameObject*>(many)) selected.push_back(object);
    }
    if (selected.empty() && m_editor->m_selectedObject) selected.push_back(m_editor->m_selectedObject);

    int changed = 0;
    for (auto object : selected) {
        auto text = typeinfo_cast<TextGameObject*>(object);
        if (!text) continue;
        auto marker = media::parse(text->m_text);
        if (!marker) continue;
        marker->opacity = m_opacity;
        marker->tint = m_tint;
        marker->front = m_front;
        text->updateTextObject(marker->str(), false);
        ++changed;
    }
    notify(changed ? fmt::format("{} objeto(s) actualizados", changed) : "No hay objetos multimedia seleccionados", changed > 0);
}

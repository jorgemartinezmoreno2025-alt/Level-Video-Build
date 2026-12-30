#include "Embed.hpp"
#include <Geode/modify/EditLevelLayer.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/ui/ProgressBar.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/base64.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>
#include <deque>
#include <unordered_map>
#include <unordered_set>

using namespace geode::prelude;

namespace {
struct Pending {
    std::string id;
    std::deque<std::string> exts;
};

bool s_busy = false;

// Lee el texto del nivel y devuelve las fotos y videos que faltan
std::deque<Pending> missingIn(GJGameLevel* level) {
    std::deque<Pending> out;
    if (!level) return out;
    std::string data = level->m_levelString;
    if (data.empty()) return out;
    if (data.find(';') == std::string::npos) data = ZipUtils::decompressString(data, false, 0);

    std::unordered_set<std::string> local, seen;
    for (auto const& e : media::list()) local.insert(e.id);

    std::vector<std::string> pieces;
    size_t from = 0;
    while (from < data.size()) {
        auto to = data.find(';', from);
        if (to == std::string::npos) to = data.size();
        auto object = data.substr(from, to - from);
        from = to + 1;
        if (!object.starts_with("1,914,")) continue;

        std::unordered_map<std::string, std::string> props;
        size_t at = 0;
        while (at < object.size()) {
            auto comma = object.find(',', at);
            if (comma == std::string::npos) break;
            auto end = object.find(',', comma + 1);
            if (end == std::string::npos) end = object.size();
            props[object.substr(at, comma - at)] = object.substr(comma + 1, end - comma - 1);
            at = end + 1;
        }
        auto text = utils::base64::decodeString(props["31"]);
        if (text.isErr()) continue;
        if (text.unwrap().starts_with("LMOF|")) {
            pieces.push_back(text.unwrap());
            continue;
        }
        auto marker = media::parse(text.unwrap());
        if (!marker || local.contains(marker->id) || !seen.insert(marker->id).second) continue;

        Pending pending{ marker->id, {} };
        if (!marker->ext.empty()) pending.exts = { marker->ext };
        else pending.exts = { "png", "jpg", "jpeg", "mp4" };
        out.push_back(std::move(pending));
    }
    // Los archivos que vienen dentro del nivel no hay que descargarlos
    media::restore(pieces);
    std::erase_if(out, [](auto const& p) { return media::find(p.id).has_value(); });
    return out;
}

constexpr float WAIT_LIMIT = 150.f;  // segundos que se espera un archivo que aun no esta
constexpr float RETRY_EVERY = 10.f;  // segundos entre intentos

std::string clockText(float seconds) {
    int s = std::max(0, static_cast<int>(seconds + .5f));
    return fmt::format("{}:{:02}", s / 60, s % 60);
}

// Ventana con la barra de la descarga
class DownloadPanel : public CCNode {
    std::deque<Pending> m_queue;
    Ref<CCNode> m_button;
    ProgressBar* m_bar = nullptr;
    CCLabelBMFont* m_title = nullptr;
    CCLabelBMFont* m_status = nullptr;
    size_t m_total = 0;
    size_t m_done = 0;
    size_t m_ext = 0;
    int m_failed = 0;
    int m_attempt = 0;
    float m_fileTime = 0.f;
    float m_requestTime = 0.f;
    float m_retryIn = 0.f;
    bool m_waiting = false;
    bool m_cancelled = false;

    CCLabelBMFont* label(float y, float scale) {
        auto l = CCLabelBMFont::create("", "bigFont.fnt");
        l->setPosition({ 0.f, y });
        l->setScale(scale);
        this->addChild(l, 1);
        return l;
    }

    bool setup(std::deque<Pending> queue, CCNode* button) {
        if (!CCNode::init()) return false;
        m_queue = std::move(queue);
        m_button = button;
        m_total = m_queue.size();

        auto background = CCScale9Sprite::create("square01_001.png");
        background->setContentSize({ 320.f, 130.f });
        this->addChild(background);

        m_title = this->label(44.f, .5f);
        m_status = this->label(-6.f, .35f);
        m_bar = ProgressBar::create(ProgressBar::Style::Level);
        m_bar->setScale(250.f / std::max(1.f, m_bar->getContentSize().width));
        m_bar->setPosition({ 0.f, 18.f });
        m_bar->showProgressLabel(true);
        this->addChild(m_bar, 1);

        auto sprite = ButtonSprite::create("Cancelar");
        sprite->setScale(.5f);
        auto item = CCMenuItemExt::createSpriteExtra(sprite, [this](auto) {
            Loader::get()->queueInMainThread([self = Ref(this)] { self->close(); });
        });
        auto menu = CCMenu::create();
        menu->setPosition({ 0.f, -40.f });
        menu->addChild(item);
        this->addChild(menu, 1);
        return true;
    }

    void showProgress(float current) {
        if (m_total == 0) return;
        float value = (m_done + std::clamp(current, 0.f, 1.f)) * 100.f / m_total;
        m_bar->updateProgress(std::min(100.f, value));
    }

    void request() {
        if (m_cancelled) return;
        if (m_queue.empty()) return this->finish();

        auto const& pending = m_queue.front();
        m_waiting = false;
        m_requestTime = 0.f;
        m_title->setString(fmt::format("Descargando {} de {}", m_done + 1, m_total).c_str());
        m_status->setString("Conectando...");
        this->showProgress(0.f);

        auto id = pending.id;
        auto ext = pending.exts[m_ext];
        auto base = Mod::get()->getSettingValue<std::string>("media-url");
        if (!base.empty() && base.back() != '/') base += '/';

        int attempt = ++m_attempt;
        auto req = web::WebRequest();
        req.timeout(asp::Duration::fromSecs(300));
        req.onProgress([self = Ref(this), attempt](web::WebProgress const& progress) {
            if (self->m_cancelled || attempt != self->m_attempt) return;
            self->received(progress.downloaded(), progress.downloadTotal());
        });
        async::spawn(
            req.get(base + id + "." + ext),
            [self = Ref(this), attempt, id, ext](web::WebResponse response) {
                if (self->m_cancelled || attempt != self->m_attempt) return;
                if (!response.ok()) return self->tryLater();
                bool saved = media::saveDownload(id, ext, response.data()).isOk();
                self->nextFile(!saved);
            }
        );
    }

    void received(size_t done, size_t total) {
        // Las respuestas de error son muy pequenas: no mueven la barra
        if (total < 1000 || done == 0) return;
        float part = static_cast<float>(done) / total;
        this->showProgress(part);
        float left = m_requestTime * (1.f - part) / part;
        m_status->setString(fmt::format("{:.1f} de {:.1f} MB - faltan {}",
            done / 1048576.f, total / 1048576.f, clockText(left)).c_str());
    }

    // Ese nombre no esta: prueba otra extension o espera y repite
    void tryLater() {
        if (++m_ext < m_queue.front().exts.size()) return this->request();
        m_ext = 0;
        if (m_fileTime >= WAIT_LIMIT) return this->nextFile(true);
        m_waiting = true;
        m_retryIn = RETRY_EVERY;
    }

    void nextFile(bool failed) {
        if (failed) ++m_failed;
        ++m_done;
        m_ext = 0;
        m_fileTime = 0.f;
        m_queue.pop_front();
        this->showProgress(0.f);
        this->request();
    }

    void finish() {
        if (m_failed == 0) {
            Notification::create("Descarga completada", NotificationIcon::Success)->show();
            if (m_button) m_button->setVisible(false);
        }
        else {
            Notification::create(fmt::format("No se pudieron descargar {}", m_failed), NotificationIcon::Error)->show();
        }
        Loader::get()->queueInMainThread([self = Ref(this)] { self->close(); });
    }

public:
    static DownloadPanel* create(std::deque<Pending> queue, CCNode* button) {
        auto panel = new DownloadPanel();
        if (panel->setup(std::move(queue), button)) {
            panel->autorelease();
            return panel;
        }
        delete panel;
        return nullptr;
    }

    void start() {
        this->scheduleUpdate();
        this->request();
    }

    void close() {
        if (m_cancelled) return;
        m_cancelled = true;
        s_busy = false;
        this->unscheduleUpdate();
        this->removeFromParent();
    }

    // Si se sale de la pantalla se cancela
    void onExit() override {
        CCNode::onExit();
        if (m_cancelled) return;
        m_cancelled = true;
        s_busy = false;
        Loader::get()->queueInMainThread([self = Ref(this)] { self->removeFromParent(); });
    }

    void update(float dt) override {
        m_fileTime += dt;
        m_requestTime += dt;
        if (!m_waiting) return;
        m_retryIn -= dt;
        m_status->setString(fmt::format("Esperando el archivo... quedan {}",
            clockText(WAIT_LIMIT - m_fileTime)).c_str());
        if (m_retryIn <= 0.f) this->request();
    }
};

void addButton(CCNode* layer, GJGameLevel* level) {
    if (layer->getChildByID("download-media"_spr)) return;
    auto missing = missingIn(level);
    if (missing.empty()) return;

    auto sprite = ButtonSprite::create(fmt::format("Descargar medias ({})", missing.size()).c_str());
    sprite->setScale(.6f);
    auto menu = CCMenu::create();
    menu->setID("download-media"_spr);
    menu->setPosition({ CCDirector::sharedDirector()->getWinSize().width / 2, 22.f });
    auto button = CCMenuItemExt::createSpriteExtra(sprite, [menu, level = Ref(level)](auto) {
        if (s_busy) return;
        s_busy = true;
        auto parent = menu->getParent();
        auto panel = DownloadPanel::create(missingIn(level), menu);
        if (!parent || !panel) {
            s_busy = false;
            return;
        }
        auto win = CCDirector::sharedDirector()->getWinSize();
        panel->setPosition({ win.width / 2, 75.f });
        parent->addChild(panel, 100);
        panel->start();
    });
    menu->addChild(button);
    layer->addChild(menu, 20);
}
}

class $modify(LMOLevelInfo, LevelInfoLayer) {
    bool init(GJGameLevel* level, bool challenge) {
        if (!LevelInfoLayer::init(level, challenge)) return false;
        addButton(this, level);
        return true;
    }

    void levelDownloadFinished(GJGameLevel* level) {
        LevelInfoLayer::levelDownloadFinished(level);
        addButton(this, level);
    }
};

class $modify(LMOEditLevel, EditLevelLayer) {
    bool init(GJGameLevel* level) {
        if (!EditLevelLayer::init(level)) return false;
        addButton(this, level);
        return true;
    }
};

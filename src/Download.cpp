#include "Media.hpp"
#include <Geode/modify/EditLevelLayer.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/base64.hpp>
#include <Geode/utils/web.hpp>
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
        auto marker = media::parse(text.unwrap());
        if (!marker || local.contains(marker->id) || !seen.insert(marker->id).second) continue;

        Pending pending{ marker->id, {} };
        if (!marker->ext.empty()) pending.exts = { marker->ext };
        else pending.exts = { "png", "jpg", "jpeg", "mp4" };
        out.push_back(std::move(pending));
    }
    return out;
}

void downloadNext(std::deque<Pending> queue, int failed, Ref<CCNode> button) {
    if (queue.empty()) {
        s_busy = false;
        if (failed == 0) {
            Notification::create("Descarga completada", NotificationIcon::Success)->show();
            button->setVisible(false);
        }
        else {
            Notification::create(fmt::format("No se pudieron descargar {}", failed), NotificationIcon::Error)->show();
        }
        return;
    }
    auto id = queue.front().id;
    auto ext = queue.front().exts.front();
    auto base = Mod::get()->getSettingValue<std::string>("media-url");
    if (!base.empty() && base.back() != '/') base += '/';

    async::spawn(
        web::WebRequest().get(base + id + "." + ext),
        [queue = std::move(queue), failed, button, id, ext](web::WebResponse response) mutable {
            bool saved = response.ok() && media::saveDownload(id, ext, response.data()).isOk();
            if (saved) queue.pop_front();
            else {
                queue.front().exts.pop_front();
                if (queue.front().exts.empty()) {
                    queue.pop_front();
                    ++failed;
                }
            }
            downloadNext(std::move(queue), failed, button);
        }
    );
}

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
        Notification::create("Descargando...", NotificationIcon::Loading)->show();
        downloadNext(missingIn(level), 0, Ref<CCNode>(menu));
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

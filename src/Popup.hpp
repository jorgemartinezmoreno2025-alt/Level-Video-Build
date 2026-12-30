#pragma once
#include "Media.hpp"
#include <Geode/ui/Popup.hpp>

class MediaPopup : public geode::Popup {
public:
    static MediaPopup* create(EditorUI* editor);
private:
    EditorUI* m_editor = nullptr;
    cocos2d::CCNode* m_content = nullptr;
    cocos2d::CCMenu* m_menu = nullptr;
    std::string m_selected;
    int m_page = 0;
    int m_opacity = 100;
    bool m_tint = false;
    bool m_front = false;
    int m_style = 0;

    bool init(EditorUI* editor);
    void rebuild();
    void pick(bool video);
    void button(char const* text, cocos2d::CCPoint pos, geode::Function<void()> action, float scale = .55f);
    void insert();
    void apply();
};

class TriggerPopup : public geode::Popup {
public:
    static TriggerPopup* create(EditorUI* editor);
private:
    EditorUI* m_editor = nullptr;
    cocos2d::CCLabelBMFont* m_groupLabel = nullptr;
    cocos2d::CCLabelBMFont* m_modeLabel = nullptr;
    int m_group = 1;
    int m_mode = 1;

    bool init(EditorUI* editor);
    void refresh();
    void place();
};

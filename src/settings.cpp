// The settings under "Don't Touch" are Nathan's own rules, worked out once and
// better left alone. Geode opens every section of a mod's settings, and has no
// way to say that one starts closed. So when these settings open, this presses
// the section's own arrow once.
#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/FLAlertLayer.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/Toggler.hpp>

using namespace geode::prelude;

class $modify(PIBSettingsPopup, FLAlertLayer) {
    void show() {
        FLAlertLayer::show();
        auto list = typeinfo_cast<ScrollLayer*>(this->getChildByIDRecursive("settings-list"));
        if (!list || !list->m_contentLayer) return;
        for (auto child : CCArrayExt<CCNode*>(list->m_contentLayer->getChildren())) {
            auto node = typeinfo_cast<SettingNodeV3*>(child);
            auto setting = node ? node->getSetting() : nullptr;
            if (!setting || setting->getModID() != Mod::get()->getID() || setting->getKey() != "dont-touch-title") continue;
            auto arrow = typeinfo_cast<Toggler*>(node->getButtonMenu()->getChildByID("collapse-toggler"));
            if (arrow && !arrow->isToggled()) arrow->toggle(true); // rebuilds the list, so stop here
            return;
        }
    }
};

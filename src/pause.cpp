// v2.1.58: a settings button in the pause menu (Nathan: "access the settings
// of this mod in just the normal menu when I press escape on any level, on the
// side, click into an icon"). It sits in a small menu on the left edge of the
// pause screen and opens this mod's settings popup.

#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>

using namespace geode::prelude;

class $modify(PIBPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto winSize = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("pib-settings-menu"_spr);
        menu->setPosition({0.f, 0.f});

        // The gear from GD's own options button, with a label so it is clear what it is.
        auto icon = CCSprite::createWithSpriteFrameName("GJ_optionsBtn02_001.png");
        if (!icon) icon = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
        if (!icon) return;
        icon->setScale(0.62f);

        auto holder = CCNode::create();
        holder->setContentSize({46.f, 56.f});
        icon->setPosition({23.f, 36.f});
        holder->addChild(icon);
        auto label = CCLabelBMFont::create("PIB", "bigFont.fnt");
        label->setScale(0.38f);
        label->setPosition({23.f, 9.f});
        holder->addChild(label);

        auto btn = CCMenuItemSpriteExtra::create(holder, this, menu_selector(PIBPauseLayer::onPibSettings));
        btn->setPosition({34.f, winSize.height * 0.5f});
        btn->setID("pib-settings-button"_spr);
        menu->addChild(btn);
        this->addChild(menu, 10);
    }

    void onPibSettings(CCObject*) {
        openSettingsPopup(Mod::get(), false);
    }
};

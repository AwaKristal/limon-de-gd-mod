#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr auto WEBSITE_URL = "https://awakristal.github.io/limon-de-gd/";
    constexpr auto LOGO_URL = "https://i.ibb.co/PSRC1PD/Espeakbrodal.jpg";
    constexpr auto LEVELS_URL =
        "https://firestore.googleapis.com/v1/projects/limon-de-geometry-dash/databases/(default)/documents/levels?pageSize=200";
    constexpr auto USERS_URL =
        "https://firestore.googleapis.com/v1/projects/limon-de-geometry-dash/databases/(default)/documents/users?pageSize=200";

    std::string toLower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return s;
    }

    std::string trim(std::string s) {
        auto start = s.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) return "";
        auto end = s.find_last_not_of(" \t\r\n");
        return s.substr(start, end - start + 1);
    }

    std::string urlEncode(std::string const& value) {
        std::ostringstream escaped;
        escaped.fill('0');
        escaped << std::hex;
        for (unsigned char c : value) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
                escaped << c;
            } else if (c == ' ') {
                escaped << "%20";
            } else {
                escaped << '%' << std::uppercase << std::setw(2) << int(c) << std::nouppercase;
            }
        }
        return escaped.str();
    }

    std::string getFieldString(matjson::Value const& fields, std::string const& key) {
        if (!fields.isObject() || !fields.contains(key)) return "";
        auto const& f = fields[key];
        if (f.contains("stringValue")) return f["stringValue"].asString().unwrapOr("");
        if (f.contains("integerValue")) return f["integerValue"].asString().unwrapOr("");
        if (f.contains("doubleValue")) return std::to_string(f["doubleValue"].asDouble().unwrapOr(0.0));
        return "";
    }

    int getFieldInt(matjson::Value const& fields, std::string const& key, int fallback = 0) {
        if (!fields.isObject() || !fields.contains(key)) return fallback;
        auto const& f = fields[key];
        if (f.contains("integerValue")) {
            auto s = f["integerValue"].asString().unwrapOr("");
            try { return std::stoi(s); } catch (...) { return fallback; }
        }
        if (f.contains("doubleValue")) return static_cast<int>(f["doubleValue"].asDouble().unwrapOr(fallback));
        if (f.contains("stringValue")) {
            auto s = f["stringValue"].asString().unwrapOr("");
            try { return std::stoi(s); } catch (...) { return fallback; }
        }
        return fallback;
    }

    std::string docIdFromName(std::string const& fullName) {
        auto pos = fullName.rfind('/');
        return pos == std::string::npos ? fullName : fullName.substr(pos + 1);
    }

    bool isGdNativeMode() {
        auto mode = Mod::get()->getSettingValue<std::string>("ui-mode");
        return toLower(trim(mode)) == "gd";
    }

    void setUiMode(bool gdNative) {
        Mod::get()->setSettingValue<std::string>("ui-mode", gdNative ? "gd" : "web");
    }

    struct LevelRecord {
        std::string levelId;
        std::string levelTitle;
        int percentage = 0;
    };

    struct LevelInfo {
        std::string docId;
        int rank = 9999;
        std::string title;
        std::string creator;
        std::string verifier;
        std::string victors;
        std::string levelId;
        std::string gddlTier;
        std::string showcaseUrl;
        int points = 0;
        bool hasExplicitPoints = false;
    };

    struct PlayerInfo {
        std::string uid;
        std::string username;
        std::string bio;
        std::vector<std::string> passedLevels;
        std::vector<LevelRecord> levelRecords;
        int beatenCount = 0;
        int recordCount = 0;
        int totalPoints = 0;
        std::vector<std::string> beatenTitles;
        std::vector<LevelRecord> progressRecords;
    };

    struct LimonStore {
        std::vector<LevelInfo> levels;
        std::vector<PlayerInfo> players;
        bool loadedLevels = false;
        bool loadedUsers = false;

        static LimonStore& get() {
            static LimonStore inst;
            return inst;
        }

        std::optional<PlayerInfo> findPlayerByUid(std::string const& uid) const {
            if (uid.empty()) return std::nullopt;
            for (auto const& p : players) {
                if (p.uid == uid) return p;
            }
            return std::nullopt;
        }

        void recomputeStats() {
            int total = std::max(1, static_cast<int>(levels.size()));
            std::map<std::string, int> pointsByTitle;

            for (auto& lvl : levels) {
                int pts = lvl.hasExplicitPoints
                    ? std::max(0, lvl.points)
                    : static_cast<int>(std::pow(std::max(1, total - lvl.rank + 1), 2) * 10);
                lvl.points = pts;
                pointsByTitle[toLower(trim(lvl.title))] = pts;
            }

            for (auto& p : players) {
                std::map<std::string, std::string> beatenMap;
                std::map<std::string, LevelRecord> progressMap;

                for (auto const& name : p.passedLevels) {
                    auto t = trim(name);
                    auto k = toLower(t);
                    if (!k.empty()) beatenMap[k] = t;
                }
                for (auto const& r : p.levelRecords) {
                    auto t = trim(r.levelTitle);
                    auto k = toLower(t);
                    if (k.empty()) continue;
                    int pct = std::clamp(r.percentage, 0, 100);
                    if (pct >= 100) {
                        if (!beatenMap.count(k)) beatenMap[k] = t;
                    } else if (pct > 0) {
                        if (!progressMap.count(k) || progressMap[k].percentage < pct) {
                            progressMap[k] = {r.levelId, t, pct};
                        }
                    }
                }
                for (auto const& [k, _] : beatenMap) {
                    progressMap.erase(k);
                }

                p.beatenTitles.clear();
                p.progressRecords.clear();
                int pts = 0;

                for (auto const& [k, title] : beatenMap) {
                    p.beatenTitles.push_back(title);
                    pts += pointsByTitle.count(k) ? pointsByTitle[k] : 25;
                }
                for (auto const& [k, rec] : progressMap) {
                    p.progressRecords.push_back(rec);
                    int base = pointsByTitle.count(k) ? pointsByTitle[k] : 25;
                    pts += (base * rec.percentage) / 100;
                }

                std::sort(p.progressRecords.begin(), p.progressRecords.end(),
                    [](LevelRecord const& a, LevelRecord const& b) {
                        return a.percentage > b.percentage;
                    });

                p.beatenCount = static_cast<int>(p.beatenTitles.size());
                p.recordCount = static_cast<int>(p.progressRecords.size());
                p.totalPoints = pts;
            }
        }
    };

    void parseLevelsJson(matjson::Value const& root) {
        auto& store = LimonStore::get();
        store.levels.clear();
        if (!root.contains("documents") || !root["documents"].isArray()) {
            store.loadedLevels = true;
            return;
        }
        for (auto const& doc : root["documents"].asArray().unwrap()) {
            if (!doc.contains("fields")) continue;
            auto const& f = doc["fields"];
            LevelInfo info;
            info.docId = docIdFromName(doc["name"].asString().unwrapOr(""));
            info.rank = getFieldInt(f, "rank", 9999);
            info.title = getFieldString(f, "title");
            info.creator = getFieldString(f, "creator");
            info.verifier = getFieldString(f, "verifier");
            info.victors = getFieldString(f, "victors");
            info.levelId = getFieldString(f, "levelId");
            info.gddlTier = getFieldString(f, "gddlTier");
            info.showcaseUrl = getFieldString(f, "showcaseUrl");
            if (info.showcaseUrl.empty()) info.showcaseUrl = getFieldString(f, "videoUrl");
            if (info.showcaseUrl.empty()) info.showcaseUrl = getFieldString(f, "showcase");
            if (f.contains("points")) {
                info.hasExplicitPoints = true;
                info.points = getFieldInt(f, "points", 0);
            }
            if (!info.title.empty()) store.levels.push_back(info);
        }
        std::sort(store.levels.begin(), store.levels.end(),
            [](LevelInfo const& a, LevelInfo const& b) { return a.rank < b.rank; });
        store.loadedLevels = true;
        store.recomputeStats();
    }

    void parseUsersJson(matjson::Value const& root) {
        auto& store = LimonStore::get();
        store.players.clear();
        if (!root.contains("documents") || !root["documents"].isArray()) {
            store.loadedUsers = true;
            return;
        }
        for (auto const& doc : root["documents"].asArray().unwrap()) {
            if (!doc.contains("fields")) continue;
            auto const& f = doc["fields"];
            PlayerInfo p;
            p.uid = docIdFromName(doc["name"].asString().unwrapOr(""));
            p.username = getFieldString(f, "username");
            if (p.username.empty()) p.username = "Player";
            p.bio = getFieldString(f, "bio");

            if (f.contains("passedLevels") && f["passedLevels"].contains("arrayValue")) {
                auto const& arrVal = f["passedLevels"]["arrayValue"];
                if (arrVal.contains("values") && arrVal["values"].isArray()) {
                    for (auto const& item : arrVal["values"].asArray().unwrap()) {
                        auto s = item["stringValue"].asString().unwrapOr("");
                        if (!s.empty()) p.passedLevels.push_back(s);
                    }
                }
            }

            if (f.contains("levelRecords") && f["levelRecords"].contains("arrayValue")) {
                auto const& arrVal = f["levelRecords"]["arrayValue"];
                if (arrVal.contains("values") && arrVal["values"].isArray()) {
                    for (auto const& item : arrVal["values"].asArray().unwrap()) {
                        if (!item.contains("mapValue") || !item["mapValue"].contains("fields")) continue;
                        auto const& rf = item["mapValue"]["fields"];
                        LevelRecord r;
                        r.levelId = getFieldString(rf, "levelId");
                        r.levelTitle = getFieldString(rf, "levelTitle");
                        r.percentage = getFieldInt(rf, "percentage", 0);
                        if (!r.levelTitle.empty()) p.levelRecords.push_back(r);
                    }
                }
            }
            store.players.push_back(p);
        }
        std::sort(store.players.begin(), store.players.end(),
            [](PlayerInfo const& a, PlayerInfo const& b) {
                return toLower(a.username) < toLower(b.username);
            });
        store.loadedUsers = true;
        store.recomputeStats();
    }
}

class LevelDetailPopup : public Popup {
    LevelInfo m_level;
    bool m_gdNative = false;

    std::string getShowcaseLink() const {
        if (!m_level.showcaseUrl.empty()) return m_level.showcaseUrl;
        std::string query = m_level.title + " geometry dash showcase";
        return "https://www.youtube.com/results?search_query=" + urlEncode(query);
    }

    CCNode* createGddlButtonSprite() {
        char const* bg = m_gdNative ? "GJ_button_01.png" : "GJ_button_05.png";
        auto spr = ButtonSprite::create("GDDL", "goldFont.fnt", bg, 0.65f);
        if (!spr) return CCSprite::create();

        auto icon = CCSprite::createWithSpriteFrameName("GJ_starsIcon_001.png");
        if (!icon) icon = CCSprite::create("GJ_starsIcon_001.png");
        if (icon) {
            icon->setScale(0.55f);
            icon->setPosition({14.f, spr->getContentSize().height * 0.5f});
            spr->addChild(icon, 5);
        }
        return spr;
    }

    void buildContent() {
        this->setTitle(fmt::format("#{} {}", m_level.rank, m_level.title));

        auto winSize = m_mainLayer->getContentSize();
        std::string tierText = m_level.gddlTier.empty() ? "N/A" : m_level.gddlTier;
        std::string info = fmt::format(
            "Points: {} pts  |  Tier: {}  |  Creator: {}  |  Verifier: {}",
            m_level.points,
            tierText,
            m_level.creator.empty() ? "Unknown" : m_level.creator,
            m_level.verifier.empty() ? "Unknown" : m_level.verifier
        );
        if (!m_level.levelId.empty()) info += fmt::format("  |  ID: {}", m_level.levelId);

        auto text = CCLabelBMFont::create(info.c_str(), "chatFont.fnt");
        text->setAlignment(CCTextAlignment::kCCTextAlignmentCenter);
        text->setScale(0.66f);
        text->setPosition({winSize.width * 0.5f, winSize.height * 0.77f});
        m_mainLayer->addChild(text);

        auto playerBg = CCScale9Sprite::create("square02_small.png");
        if (playerBg) {
            playerBg->setContentSize({winSize.width - 48.f, 76.f});
            playerBg->setOpacity(m_gdNative ? 160 : 95);
            if (!m_gdNative) playerBg->setColor({18, 24, 34});
            playerBg->setPosition({winSize.width * 0.5f, winSize.height * 0.54f});
            m_mainLayer->addChild(playerBg);
        }

        auto playerTitle = CCLabelBMFont::create("Showcase Mini-Player", "goldFont.fnt");
        playerTitle->setScale(0.55f);
        playerTitle->setPosition({winSize.width * 0.5f, winSize.height * 0.65f});
        m_mainLayer->addChild(playerTitle);

        auto playerMsg = CCLabelBMFont::create(
            "This video cannot be played inside Geometry Dash.\nOpen Showcase or View in GDDL in your browser.",
            "chatFont.fnt"
        );
        playerMsg->setAlignment(CCTextAlignment::kCCTextAlignmentCenter);
        playerMsg->setScale(0.60f);
        playerMsg->setPosition({winSize.width * 0.5f, winSize.height * 0.52f});
        m_mainLayer->addChild(playerMsg);

        std::string victorsStr = "Victors: " + (m_level.victors.empty() ? std::string("None") : m_level.victors);
        auto vicLabel = CCLabelBMFont::create(victorsStr.c_str(), "chatFont.fnt");
        vicLabel->setScale(0.66f);
        vicLabel->setPosition({winSize.width * 0.5f, winSize.height * 0.30f});
        m_mainLayer->addChild(vicLabel);

        auto showcaseSpr = ButtonSprite::create("Showcase", "goldFont.fnt", "GJ_button_03.png", 0.62f);
        auto showcaseBtn = CCMenuItemSpriteExtra::create(
            showcaseSpr, this, menu_selector(LevelDetailPopup::onOpenShowcase)
        );
        showcaseBtn->setPosition({winSize.width * 0.18f, 34.f});
        m_buttonMenu->addChild(showcaseBtn);

        if (!m_level.levelId.empty()) {
            auto copySpr = ButtonSprite::create("Copy ID", "goldFont.fnt", "GJ_button_01.png", 0.62f);
            auto copyBtn = CCMenuItemSpriteExtra::create(
                copySpr, this, menu_selector(LevelDetailPopup::onCopyId)
            );
            copyBtn->setPosition({winSize.width * 0.43f, 34.f});
            m_buttonMenu->addChild(copyBtn);

            auto gddlSpr = this->createGddlButtonSprite();
            auto gddlBtn = CCMenuItemSpriteExtra::create(
                gddlSpr, this, menu_selector(LevelDetailPopup::onOpenGddl)
            );
            gddlBtn->setPosition({winSize.width * 0.66f, 34.f});
            m_buttonMenu->addChild(gddlBtn);

            auto viewSpr = ButtonSprite::create("View GDDL", "goldFont.fnt", "GJ_button_04.png", 0.58f);
            auto viewBtn = CCMenuItemSpriteExtra::create(
                viewSpr, this, menu_selector(LevelDetailPopup::onOpenGddl)
            );
            viewBtn->setPosition({winSize.width * 0.87f, 34.f});
            m_buttonMenu->addChild(viewBtn);
        }
    }

    void onOpenShowcase(CCObject*) {
        web::openLinkInBrowser(this->getShowcaseLink());
    }

    void onCopyId(CCObject*) {
        clipboard::write(m_level.levelId);
        Notification::create("Level ID copied!", NotificationIcon::Success)->show();
    }

    void onOpenGddl(CCObject*) {
        web::openLinkInBrowser("https://gdladder.com/level/" + m_level.levelId);
    }

public:
    static LevelDetailPopup* create(LevelInfo const& level, bool gdNative) {
        auto ret = new LevelDetailPopup();
        ret->m_level = level;
        ret->m_gdNative = gdNative;
        if (ret && ret->init(460.f, 270.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

class PlayerProfilePopup : public Popup {
    PlayerInfo m_player;

    void buildContent() {
        this->setTitle(m_player.username);
        auto winSize = m_mainLayer->getContentSize();

        std::string bioText = m_player.bio.empty() ? "No bio yet." : m_player.bio;
        std::ostringstream oss;
        oss << "Levels Beaten: " << m_player.beatenCount
            << "   |   Records: " << m_player.recordCount
            << "   |   Total: " << m_player.totalPoints << " pts\n"
            << "Bio: " << bioText << "\n\n";

        if (!m_player.beatenTitles.empty()) {
            oss << "Beaten: ";
            size_t limit = std::min<size_t>(m_player.beatenTitles.size(), 6);
            for (size_t i = 0; i < limit; ++i) {
                if (i > 0) oss << ", ";
                oss << m_player.beatenTitles[i];
            }
            if (m_player.beatenTitles.size() > limit) oss << "...";
            oss << "\n";
        }

        if (!m_player.progressRecords.empty()) {
            oss << "Top Records: ";
            size_t limit = std::min<size_t>(m_player.progressRecords.size(), 4);
            for (size_t i = 0; i < limit; ++i) {
                if (i > 0) oss << ", ";
                oss << m_player.progressRecords[i].levelTitle << " (" << m_player.progressRecords[i].percentage << "%)";
            }
        }

        auto lbl = CCLabelBMFont::create(oss.str().c_str(), "chatFont.fnt");
        lbl->setAlignment(CCTextAlignment::kCCTextAlignmentCenter);
        lbl->setScale(0.72f);
        lbl->setPosition({winSize.width * 0.5f, winSize.height * 0.52f});
        m_mainLayer->addChild(lbl);
    }

public:
    static PlayerProfilePopup* create(PlayerInfo const& player) {
        auto ret = new PlayerProfilePopup();
        ret->m_player = player;
        if (ret && ret->init(410.f, 250.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

class LimonPopup : public Popup {
    async::TaskHolder<web::WebResponse> m_levelsTask;
    async::TaskHolder<web::WebResponse> m_usersTask;
    CCLayer* m_contentLayer = nullptr;
    CCScale9Sprite* m_webPanelBg = nullptr;
    ButtonSprite* m_modeBtnSpr = nullptr;
    std::map<int, std::string> m_uidByTag;
    int m_nextUidTag = 1000;
    int m_currentTab = 1;
    bool m_gdNative = false;

    void applyModeStyle() {
        if (m_webPanelBg) {
            m_webPanelBg->setVisible(!m_gdNative);
        }
        if (m_modeBtnSpr) {
            m_modeBtnSpr->setString(m_gdNative ? "Mode: GD" : "Mode: Web");
        }
    }

    void buildContent() {
        m_gdNative = isGdNativeMode();
        this->setTitle("Limon de Geometry Dash");
        auto winSize = m_mainLayer->getContentSize();

        m_webPanelBg = CCScale9Sprite::create("square02_small.png");
        if (m_webPanelBg) {
            m_webPanelBg->setContentSize({winSize.width - 30.f, 168.f});
            m_webPanelBg->setColor({15, 23, 38});
            m_webPanelBg->setOpacity(175);
            m_webPanelBg->setPosition({winSize.width * 0.5f, 134.f});
            m_mainLayer->addChild(m_webPanelBg, -1);
        }

        auto makeTab = [&](char const* text, float x, int tag) {
            auto spr = ButtonSprite::create(text, "goldFont.fnt", "GJ_button_04.png", 0.65f);
            auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(LimonPopup::onTabClick));
            btn->setTag(tag);
            btn->setPosition({x, winSize.height - 62.f});
            m_buttonMenu->addChild(btn);
        };

        makeTab("Levels", winSize.width * 0.22f, 1);
        makeTab("Leaderboards", winSize.width * 0.48f, 2);
        makeTab("Players", winSize.width * 0.72f, 3);

        m_modeBtnSpr = ButtonSprite::create("Mode: Web", "goldFont.fnt", "GJ_button_05.png", 0.55f);
        m_modeBtnSpr->setScale(0.72f);
        auto modeBtn = CCMenuItemSpriteExtra::create(
            m_modeBtnSpr, this, menu_selector(LimonPopup::onToggleMode)
        );
        modeBtn->setPosition({winSize.width - 152.f, 26.f});
        m_buttonMenu->addChild(modeBtn);

        auto webSpr = ButtonSprite::create("Website", "goldFont.fnt", "GJ_button_01.png", 0.55f);
        webSpr->setScale(0.72f);
        auto webBtn = CCMenuItemSpriteExtra::create(
            webSpr, this, menu_selector(LimonPopup::onOpenWebsite)
        );
        webBtn->setPosition({winSize.width - 64.f, 26.f});
        m_buttonMenu->addChild(webBtn);

        m_contentLayer = CCLayer::create();
        m_mainLayer->addChild(m_contentLayer);

        this->applyModeStyle();
        this->renderCurrentTab();
        this->fetchData();
    }

    void fetchData() {
        Ref<LimonPopup> self = this;

        if (!LimonStore::get().loadedLevels) {
            auto req = web::WebRequest();
            m_levelsTask.spawn(req.get(LEVELS_URL), [self](web::WebResponse res) {
                if (!self || !self->m_contentLayer) return;
                if (res.ok()) {
                    if (auto json = res.json()) parseLevelsJson(*json);
                }
                self->renderCurrentTab();
            });
        }

        if (!LimonStore::get().loadedUsers) {
            auto req = web::WebRequest();
            m_usersTask.spawn(req.get(USERS_URL), [self](web::WebResponse res) {
                if (!self || !self->m_contentLayer) return;
                if (res.ok()) {
                    if (auto json = res.json()) parseUsersJson(*json);
                }
                self->renderCurrentTab();
            });
        }
    }

    void onToggleMode(CCObject*) {
        m_gdNative = !m_gdNative;
        setUiMode(m_gdNative);
        this->applyModeStyle();
        this->renderCurrentTab();
        Notification::create(
            m_gdNative ? "Switched to GD UI mode" : "Switched to Web UI mode",
            NotificationIcon::Info
        )->show();
    }

    void onTabClick(CCObject* sender) {
        m_currentTab = sender ? sender->getTag() : 1;
        this->renderCurrentTab();
    }

    void onOpenWebsite(CCObject*) {
        web::openLinkInBrowser(WEBSITE_URL);
    }

    CCMenuItemSpriteExtra* makePlayerButton(PlayerInfo const& p, std::string const& label, float scale, float y, float width) {
        auto spr = CCLabelBMFont::create(label.c_str(), "chatFont.fnt");
        spr->setScale(scale);
        auto btn = CCMenuItemSpriteExtra::create(
            spr, this, menu_selector(LimonPopup::onOpenPlayer)
        );
        int tag = m_nextUidTag++;
        btn->setTag(tag);
        if (!p.uid.empty()) {
            m_uidByTag[tag] = p.uid;
        }
        btn->setPosition({width * 0.5f, y});
        return btn;
    }

    void renderCurrentTab() {
        if (!m_contentLayer) return;
        m_contentLayer->removeAllChildren();
        m_uidByTag.clear();
        m_nextUidTag = 1000;

        auto winSize = m_mainLayer->getContentSize();
        auto& store = LimonStore::get();

        float rowHeight = 32.f;
        float width = winSize.width - 40.f;
        float listBottom = 56.f;
        float viewHeight = 152.f;

        if (m_currentTab == 1) {
            if (!store.loadedLevels) {
                auto l = CCLabelBMFont::create("Loading levels...", "chatFont.fnt");
                l->setPosition({winSize.width * 0.5f, winSize.height * 0.44f});
                m_contentLayer->addChild(l);
                return;
            }
            float contentH = std::max(viewHeight, static_cast<float>(store.levels.size()) * rowHeight);
            auto scroll = ScrollLayer::create({width, viewHeight});
            scroll->setPosition({20.f, listBottom});
            scroll->m_contentLayer->setContentSize({width, contentH});

            auto menu = CCMenu::create();
            menu->setPosition({0.f, 0.f});
            for (size_t i = 0; i < store.levels.size(); ++i) {
                auto const& lvl = store.levels[i];
                std::string tierPart = lvl.gddlTier.empty() ? "" : fmt::format(" [Tier {}]", lvl.gddlTier);
                std::string label = fmt::format("#{} {}{} - {} pts", lvl.rank, lvl.title, tierPart, lvl.points);
                auto spr = CCLabelBMFont::create(label.c_str(), "chatFont.fnt");
                spr->setScale(0.82f);
                auto btn = CCMenuItemSpriteExtra::create(
                    spr, this, menu_selector(LimonPopup::onOpenLevel)
                );
                btn->setTag(static_cast<int>(i));
                btn->setPosition({width * 0.5f, contentH - (i + 0.5f) * rowHeight});
                menu->addChild(btn);
            }
            scroll->m_contentLayer->addChild(menu);
            scroll->scrollToTop();
            m_contentLayer->addChild(scroll);
        } else if (m_currentTab == 2) {
            if (!store.loadedUsers) {
                auto l = CCLabelBMFont::create("Loading leaderboards...", "chatFont.fnt");
                l->setPosition({winSize.width * 0.5f, winSize.height * 0.44f});
                m_contentLayer->addChild(l);
                return;
            }
            auto sorted = store.players;
            std::sort(sorted.begin(), sorted.end(), [](PlayerInfo const& a, PlayerInfo const& b) {
                if (a.totalPoints != b.totalPoints) return a.totalPoints > b.totalPoints;
                return a.beatenCount > b.beatenCount;
            });

            float contentH = std::max(viewHeight, static_cast<float>(sorted.size()) * rowHeight);
            auto scroll = ScrollLayer::create({width, viewHeight});
            scroll->setPosition({20.f, listBottom});
            scroll->m_contentLayer->setContentSize({width, contentH});

            auto menu = CCMenu::create();
            menu->setPosition({0.f, 0.f});
            for (size_t i = 0; i < sorted.size(); ++i) {
                auto const& p = sorted[i];
                std::string label = fmt::format("#{} {} - {} pts ({} lvl)", i + 1, p.username, p.totalPoints, p.beatenCount);
                auto btn = makePlayerButton(p, label, 0.82f, contentH - (i + 0.5f) * rowHeight, width);
                menu->addChild(btn);
            }
            scroll->m_contentLayer->addChild(menu);
            scroll->scrollToTop();
            m_contentLayer->addChild(scroll);
        } else {
            if (!store.loadedUsers) {
                auto l = CCLabelBMFont::create("Loading players...", "chatFont.fnt");
                l->setPosition({winSize.width * 0.5f, winSize.height * 0.44f});
                m_contentLayer->addChild(l);
                return;
            }
            float contentH = std::max(viewHeight, static_cast<float>(store.players.size()) * rowHeight);
            auto scroll = ScrollLayer::create({width, viewHeight});
            scroll->setPosition({20.f, listBottom});
            scroll->m_contentLayer->setContentSize({width, contentH});

            auto menu = CCMenu::create();
            menu->setPosition({0.f, 0.f});
            for (size_t i = 0; i < store.players.size(); ++i) {
                auto const& p = store.players[i];
                std::string label = fmt::format("{} ({} beaten / {} rec)", p.username, p.beatenCount, p.recordCount);
                auto btn = makePlayerButton(p, label, 0.82f, contentH - (i + 0.5f) * rowHeight, width);
                menu->addChild(btn);
            }
            scroll->m_contentLayer->addChild(menu);
            scroll->scrollToTop();
            m_contentLayer->addChild(scroll);
        }
    }

    void onOpenLevel(CCObject* sender) {
        int idx = sender ? sender->getTag() : -1;
        auto& levels = LimonStore::get().levels;
        if (idx < 0 || idx >= static_cast<int>(levels.size())) return;
        if (auto p = LevelDetailPopup::create(levels[idx], m_gdNative)) p->show();
    }

    void onOpenPlayer(CCObject* sender) {
        auto node = static_cast<CCNode*>(sender);
        if (!node) return;
        auto it = m_uidByTag.find(node->getTag());
        if (it == m_uidByTag.end()) return;
        if (auto player = LimonStore::get().findPlayerByUid(it->second)) {
            if (auto pop = PlayerProfilePopup::create(*player)) pop->show();
        }
    }

public:
    static LimonPopup* create() {
        auto ret = new LimonPopup();
        if (ret && ret->init(460.f, 300.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

class $modify(LimonMenuLayer, MenuLayer) {
    struct Fields {
        async::TaskHolder<web::WebResponse> m_logoTask;
        CCMenuItemSpriteExtra* m_limonBtn = nullptr;
    };

    bool init() {
        if (!MenuLayer::init()) return false;

        auto winSize = CCDirector::get()->getWinSize();

        auto fallbackSpr = CCSprite::create("GJ_button_01.png");
        if (!fallbackSpr) fallbackSpr = CCSprite::create();
        fallbackSpr->setScale(0.75f);

        auto btn = CCMenuItemSpriteExtra::create(
            fallbackSpr, this, menu_selector(LimonMenuLayer::onOpenLimon)
        );

        CCNode* searchNode = this->getChildByID("search-button-menu");
        if (!searchNode) searchNode = this->getChildByID("bottom-menu");

        if (auto searchMenu = geode::cast::typeinfo_cast<CCMenu*>(searchNode)) {
            btn->setScale(0.72f);
            searchMenu->addChild(btn);
            searchMenu->updateLayout();
            m_fields->m_limonBtn = btn;
        } else {
            auto menu = CCMenu::create();
            menu->setPosition({0.f, 0.f});
            menu->setID("limon-top-right-menu"_spr);
            btn->setPosition({winSize.width - 34.f, winSize.height - 34.f});
            menu->addChild(btn);
            this->addChild(menu, 100);
            m_fields->m_limonBtn = btn;
        }

        this->fetchLogo();
        return true;
    }

    void fetchLogo() {
        auto req = web::WebRequest();
        Ref<LimonMenuLayer> self = this;

        m_fields->m_logoTask.spawn(
            req.get(LOGO_URL),
            [self](web::WebResponse res) {
                if (!self || !res.ok()) return;
                auto fields = self->m_fields.self();
                if (!fields || !fields->m_limonBtn) return;

                auto data = res.data();
                if (data.empty()) return;

                auto img = new CCImage();
                if (!img->initWithImageData(
                    const_cast<uint8_t*>(data.data()),
                    static_cast<int>(data.size())
                )) {
                    img->release();
                    return;
                }

                auto tex = new CCTexture2D();
                if (!tex->initWithImage(img)) {
                    img->release();
                    tex->release();
                    return;
                }

                auto spr = CCSprite::createWithTexture(tex);
                img->release();
                tex->release();
                if (!spr) return;

                auto s = spr->getContentSize();
                if (s.width > 0.f && s.height > 0.f) {
                    spr->setScale(38.f / std::max(s.width, s.height));
                }
                fields->m_limonBtn->setNormalImage(spr);
            }
        );
    }

    void onOpenLimon(CCObject*) {
        if (auto popup = LimonPopup::create()) {
            popup->show();
        }
    }
};

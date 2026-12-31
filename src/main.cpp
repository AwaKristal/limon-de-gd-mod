#include <Geode/Geode.hpp>
#include <Geode/modify/LevelSearchLayer.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr auto WEBSITE_URL = "https://awakristal.github.io/limon-de-gd/";
    constexpr auto LOGO_URL = "https://i.ibb.co/PSRC1PD/Espeakbrodal.jpg";
    constexpr auto LEVELS_URL =
        "https://firestore.googleapis.com/v1/projects/limon-de-geometry-dash/databases/(default)/documents/levels?pageSize=300"
        "&mask.fieldPaths=rank&mask.fieldPaths=points&mask.fieldPaths=title&mask.fieldPaths=creator&mask.fieldPaths=verifier&mask.fieldPaths=victors&mask.fieldPaths=levelId&mask.fieldPaths=gddlTier&mask.fieldPaths=showcaseUrl";
    constexpr auto USERS_URL =
        "https://firestore.googleapis.com/v1/projects/limon-de-geometry-dash/databases/(default)/documents/users?pageSize=300"
        "&mask.fieldPaths=username&mask.fieldPaths=bio&mask.fieldPaths=passedLevels&mask.fieldPaths=levelRecords";

    std::string trim(std::string const& s) {
        auto start = s.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) return "";
        auto end = s.find_last_not_of(" \t\r\n");
        return s.substr(start, end - start + 1);
    }

    std::string keyOf(std::string const& s) {
        auto k = trim(s);
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return k;
    }

    bool isNumber(std::string const& s) {
        return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
    }

    std::string getString(matjson::Value const& fields, std::string const& key) {
        if (!fields.contains(key)) return "";
        auto const& f = fields[key];
        if (f.contains("stringValue")) return f["stringValue"].asString().unwrapOr("");
        if (f.contains("integerValue")) return f["integerValue"].asString().unwrapOr("");
        if (f.contains("doubleValue")) return fmt::format("{}", f["doubleValue"].asDouble().unwrapOr(0.0));
        return "";
    }

    int getInt(matjson::Value const& fields, std::string const& key, int fallback) {
        if (fields.contains(key) && fields[key].contains("doubleValue")) {
            return static_cast<int>(fields[key]["doubleValue"].asDouble().unwrapOr(fallback));
        }
        auto s = getString(fields, key);
        if (s.empty()) return fallback;
        return utils::numFromString<int>(s).unwrapOr(fallback);
    }

    std::vector<matjson::Value> getArray(matjson::Value const& fields, std::string const& key) {
        std::vector<matjson::Value> out;
        if (!fields.contains(key) || !fields[key].contains("arrayValue")) return out;
        auto const& arr = fields[key]["arrayValue"];
        if (!arr.contains("values") || !arr["values"].isArray()) return out;
        for (auto const& item : arr["values"].asArray().unwrap()) out.push_back(item);
        return out;
    }

    std::string docId(matjson::Value const& doc) {
        auto name = doc["name"].asString().unwrapOr("");
        auto pos = name.rfind('/');
        return pos == std::string::npos ? name : name.substr(pos + 1);
    }

    struct Record {
        std::string title;
        int percentage = 0;
    };

    struct Level {
        int rank = 9999;
        int points = -1;
        std::string title, creator, verifier, victors, levelId, tier, showcase;
    };

    struct Player {
        std::string username, bio;
        std::vector<std::string> passed;
        std::vector<Record> records;
        std::vector<std::string> beaten;
        std::vector<Record> progress;
        int totalPoints = 0;
    };

    struct Store {
        std::vector<Level> levels;
        std::vector<Player> players;
        bool hasLevels = false;
        bool hasUsers = false;

        static Store& get() {
            static Store inst;
            return inst;
        }

        // Misma regla de puntos que la pagina web
        void recompute() {
            int total = std::max(1, static_cast<int>(levels.size()));
            std::map<std::string, int> points;
            for (auto& l : levels) {
                if (l.points < 0) {
                    int weight = std::max(1, total - l.rank + 1);
                    l.points = weight * weight * 10;
                }
                points[keyOf(l.title)] = l.points;
            }
            auto worth = [&](std::string const& k) {
                return points.count(k) ? points[k] : 25;
            };

            for (auto& p : players) {
                std::map<std::string, std::string> beaten;
                std::map<std::string, Record> progress;
                for (auto const& name : p.passed) {
                    if (!keyOf(name).empty()) beaten[keyOf(name)] = trim(name);
                }
                for (auto const& r : p.records) {
                    auto k = keyOf(r.title);
                    int pct = std::clamp(r.percentage, 0, 100);
                    if (k.empty() || pct == 0) continue;
                    if (pct == 100) beaten.emplace(k, trim(r.title));
                    else if (progress[k].percentage < pct) progress[k] = {trim(r.title), pct};
                }

                p.beaten.clear();
                p.progress.clear();
                p.totalPoints = 0;
                for (auto const& [k, title] : beaten) {
                    progress.erase(k);
                    p.beaten.push_back(title);
                    p.totalPoints += worth(k);
                }
                for (auto const& [k, r] : progress) {
                    p.progress.push_back(r);
                    p.totalPoints += worth(k) * r.percentage / 100;
                }
                std::sort(p.progress.begin(), p.progress.end(), [](Record const& a, Record const& b) {
                    return a.percentage > b.percentage;
                });
            }
        }
    };

    void parseLevels(matjson::Value const& root) {
        auto& store = Store::get();
        store.levels.clear();
        store.hasLevels = true;
        if (!root.contains("documents") || !root["documents"].isArray()) return;
        for (auto const& doc : root["documents"].asArray().unwrap()) {
            if (!doc.contains("fields")) continue;
            auto const& f = doc["fields"];
            Level l;
            l.rank = getInt(f, "rank", 9999);
            l.points = getInt(f, "points", -1);
            l.title = getString(f, "title");
            l.creator = getString(f, "creator");
            l.verifier = getString(f, "verifier");
            l.victors = getString(f, "victors");
            l.levelId = trim(getString(f, "levelId"));
            l.tier = getString(f, "gddlTier");
            l.showcase = trim(getString(f, "showcaseUrl"));
            if (!l.title.empty()) store.levels.push_back(l);
        }
        std::sort(store.levels.begin(), store.levels.end(), [](Level const& a, Level const& b) {
            return a.rank < b.rank;
        });
        store.recompute();
    }

    void parseUsers(matjson::Value const& root) {
        auto& store = Store::get();
        store.players.clear();
        store.hasUsers = true;
        if (!root.contains("documents") || !root["documents"].isArray()) return;
        for (auto const& doc : root["documents"].asArray().unwrap()) {
            if (!doc.contains("fields")) continue;
            auto const& f = doc["fields"];
            Player p;
            p.username = getString(f, "username");
            if (p.username.empty()) p.username = "Player " + docId(doc).substr(0, 5);
            p.bio = getString(f, "bio");
            for (auto const& item : getArray(f, "passedLevels")) {
                p.passed.push_back(item["stringValue"].asString().unwrapOr(""));
            }
            for (auto const& item : getArray(f, "levelRecords")) {
                if (!item.contains("mapValue") || !item["mapValue"].contains("fields")) continue;
                auto const& r = item["mapValue"]["fields"];
                p.records.push_back({getString(r, "levelTitle"), getInt(r, "percentage", 0)});
            }
            store.players.push_back(p);
        }
        std::sort(store.players.begin(), store.players.end(), [](Player const& a, Player const& b) {
            return keyOf(a.username) < keyOf(b.username);
        });
        store.recompute();
    }

    void addLabel(CCNode* parent, std::string const& text, char const* font,
                  float scale, float maxWidth, CCPoint pos, CCPoint anchor = {0.5f, 0.5f}) {
        auto label = CCLabelBMFont::create(text.c_str(), font);
        label->setAnchorPoint(anchor);
        label->limitLabelWidth(maxWidth, scale, 0.2f);
        label->setPosition(pos);
        parent->addChild(label, 1);
    }

    CCMenuItemSpriteExtra* makeButton(CCMenu* menu, char const* text, float scale, CCPoint pos,
                                      CCObject* target, SEL_MenuHandler selector,
                                      char const* bg = "GJ_button_01.png", int tag = 0) {
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create(text, "bigFont.fnt", bg, scale), target, selector);
        btn->setPosition(pos);
        btn->setTag(tag);
        menu->addChild(btn);
        return btn;
    }

    struct Row {
        std::string title, subtitle, value;
    };

    // Lista estilo GD. pos = esquina de abajo a la izquierda
    void addList(CCNode* parent, std::vector<Row> const& rows, CCPoint pos, float width,
                 float viewHeight, CCObject* target = nullptr, SEL_MenuHandler onView = nullptr) {
        float rowH = 36;
        float contentHeight = std::max(viewHeight, rows.size() * rowH);

        auto frame = CCLayerColor::create({114, 63, 31, 255}, width + 6, viewHeight + 6);
        frame->setPosition(pos - ccp(3, 3));
        parent->addChild(frame);

        auto scroll = ScrollLayer::create({width, viewHeight});
        // ScrollLayer viene anclado al centro; asi se posiciona desde la esquina
        scroll->ignoreAnchorPointForPosition(true);
        scroll->setPosition(pos);
        scroll->m_contentLayer->setContentSize({width, contentHeight});

        for (size_t i = 0; i < rows.size(); ++i) {
            ccColor4B color = i % 2 == 0 ? ccColor4B{161, 88, 44, 255} : ccColor4B{194, 114, 62, 255};
            auto row = CCLayerColor::create(color, width, rowH);
            row->setPosition({0, contentHeight - (i + 1) * rowH});

            float right = onView ? width - 62 : width - 10;
            float titleWidth = rows[i].value.empty() ? right - 10 : width * 0.52f;
            bool twoLines = !rows[i].subtitle.empty();
            addLabel(row, rows[i].title, "bigFont.fnt", 0.45f, titleWidth,
                {10, twoLines ? 23.f : 18.f}, {0.f, 0.5f});
            if (twoLines) {
                addLabel(row, rows[i].subtitle, "goldFont.fnt", 0.36f, titleWidth, {10, 9}, {0.f, 0.5f});
            }
            if (!rows[i].value.empty()) {
                addLabel(row, rows[i].value, "goldFont.fnt", 0.5f, width * 0.25f, {right, 18}, {1.f, 0.5f});
            }
            if (onView) {
                auto menu = CCMenu::create();
                menu->setPosition({0, 0});
                makeButton(menu, "View", 0.42f, {width - 30, 18}, target, onView,
                    "GJ_button_01.png", static_cast<int>(i));
                row->addChild(menu);
            }
            scroll->m_contentLayer->addChild(row);
        }
        parent->addChild(scroll);
        scroll->scrollToTop();
    }
}

// Lista completa (victors, niveles pasados, records)
class FullListPopup : public Popup {
public:
    static FullListPopup* create(std::string const& title, std::vector<std::string> const& lines) {
        auto ret = new FullListPopup();
        if (ret->init(360.f, 260.f, "GJ_square01.png")) {
            ret->setTitle(title);
            std::vector<Row> rows;
            for (size_t i = 0; i < lines.size(); ++i) {
                rows.push_back({fmt::format("{}. {}", i + 1, lines[i]), "", ""});
            }
            addList(ret->m_mainLayer, rows, {25, 22}, 310, 190);
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class ShowcasePopup : public Popup {
    std::string m_url;

    void buildContent() {
        this->setTitle("Level Showcase");
        if (m_url.empty()) {
            addLabel(m_mainLayer, "This level does not have a showcase yet.",
                "bigFont.fnt", 0.45f, 330, {190, 95});
            return;
        }
        addLabel(m_mainLayer, "In-game video is not supported.", "bigFont.fnt", 0.45f, 330, {190, 135});
        addLabel(m_mainLayer, "Use the YouTube Link to watch it:", "goldFont.fnt", 0.6f, 330, {190, 110});
        addLabel(m_mainLayer, m_url, "bigFont.fnt", 0.35f, 330, {190, 82});
        makeButton(m_buttonMenu, "Open YouTube", 0.6f, {135, 35},
            this, menu_selector(ShowcasePopup::onOpen), "GJ_button_06.png");
        makeButton(m_buttonMenu, "Copy Link", 0.6f, {275, 35},
            this, menu_selector(ShowcasePopup::onCopy));
    }

    void onOpen(CCObject*) { web::openLinkInBrowser(m_url); }
    void onCopy(CCObject*) {
        utils::clipboard::write(m_url);
        Notification::create("Link copied!", NotificationIcon::Success)->show();
    }

public:
    static ShowcasePopup* create(std::string const& url) {
        auto ret = new ShowcasePopup();
        ret->m_url = url;
        if (ret->init(380.f, 200.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class LevelDetailPopup : public Popup {
    Level m_level;
    std::vector<std::string> m_victors;

    void buildContent() {
        this->setTitle(fmt::format("#{} {}", m_level.rank, m_level.title));
        auto size = m_mainLayer->getContentSize();
        float cx = size.width / 2;

        addLabel(m_mainLayer, fmt::format("{} pts   |   Tier: {}", m_level.points,
            m_level.tier.empty() ? "N/A" : m_level.tier),
            "goldFont.fnt", 0.6f, size.width - 40, {cx, 202});
        addLabel(m_mainLayer, fmt::format("By {}  -  Verified by {}", m_level.creator, m_level.verifier),
            "bigFont.fnt", 0.42f, size.width - 40, {cx, 182});
        if (!m_level.levelId.empty()) {
            addLabel(m_mainLayer, "ID: " + m_level.levelId,
                "bigFont.fnt", 0.35f, size.width - 40, {cx, 164});
        }
        addLabel(m_mainLayer, "Victors", "goldFont.fnt", 0.65f, 200, {cx, 142});

        for (auto const& entry : utils::string::split(m_level.victors, ",")) {
            auto name = trim(entry.substr(entry.find(':') + 1));
            auto k = keyOf(name);
            if (!k.empty() && k != "none" && k != "ninguno") m_victors.push_back(name);
        }
        if (m_victors.empty()) {
            addLabel(m_mainLayer, "None yet", "bigFont.fnt", 0.4f, 200, {cx, 118});
        }
        size_t shown = std::min<size_t>(m_victors.size(), 8);
        for (size_t i = 0; i < shown; ++i) {
            float x = size.width * (i % 2 == 0 ? 0.28f : 0.72f);
            float y = 122.f - (i / 2) * 17.f;
            addLabel(m_mainLayer, fmt::format("{}. {}", i + 1, m_victors[i]),
                "bigFont.fnt", 0.38f, size.width * 0.4f, {x, y});
        }
        if (m_victors.size() > shown) {
            makeButton(m_buttonMenu, fmt::format("+{} more", m_victors.size() - shown).c_str(), 0.4f,
                {cx, 52}, this, menu_selector(LevelDetailPopup::onVictors), "GJ_button_04.png");
        }

        bool hasId = isNumber(m_level.levelId);
        makeButton(m_buttonMenu, "Showcase", 0.55f, {size.width * (hasId ? 0.2f : 0.35f), 24},
            this, menu_selector(LevelDetailPopup::onShowcase), "GJ_button_03.png");
        makeButton(m_buttonMenu, "GDDL", 0.55f, {size.width * (hasId ? 0.5f : 0.65f), 24},
            this, menu_selector(LevelDetailPopup::onGddl), "GJ_button_02.png");
        if (hasId) {
            makeButton(m_buttonMenu, "Copy ID", 0.55f, {size.width * 0.8f, 24},
                this, menu_selector(LevelDetailPopup::onCopy));
        }
    }

    void onShowcase(CCObject*) { ShowcasePopup::create(m_level.showcase)->show(); }
    void onVictors(CCObject*) { FullListPopup::create("Victors", m_victors)->show(); }

    void onCopy(CCObject*) {
        utils::clipboard::write(m_level.levelId);
        Notification::create("Level ID copied!", NotificationIcon::Success)->show();
    }

    void onGddl(CCObject*) {
        web::openLinkInBrowser(isNumber(m_level.levelId)
            ? "https://gdladder.com/level/" + m_level.levelId
            : std::string("https://gdladder.com"));
    }

public:
    static LevelDetailPopup* create(Level const& level) {
        auto ret = new LevelDetailPopup();
        ret->m_level = level;
        if (ret->init(400.f, 260.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class PlayerProfilePopup : public Popup {
    Player m_player;

    std::vector<std::string> m_records;

    void addColumn(std::string const& title, std::vector<std::string> const& lines, float x, int tag) {
        addLabel(m_mainLayer, title, "goldFont.fnt", 0.65f, 180, {x, 168});
        if (lines.empty()) addLabel(m_mainLayer, "None yet", "bigFont.fnt", 0.4f, 180, {x, 144});
        size_t shown = std::min<size_t>(lines.size(), 6);
        for (size_t i = 0; i < shown; ++i) {
            addLabel(m_mainLayer, lines[i], "bigFont.fnt", 0.38f, 180, {x, 146.f - i * 17.f});
        }
        if (lines.size() > shown) {
            makeButton(m_buttonMenu, fmt::format("+{} more", lines.size() - shown).c_str(), 0.45f,
                {x, 28}, this, menu_selector(PlayerProfilePopup::onMore), "GJ_button_01.png", tag);
        }
    }

    void onMore(CCObject* sender) {
        bool beaten = sender->getTag() == 0;
        FullListPopup::create(beaten ? "Beaten Levels" : "Records",
            beaten ? m_player.beaten : m_records)->show();
    }

    void buildContent() {
        this->setTitle(m_player.username);
        auto size = m_mainLayer->getContentSize();
        float cx = size.width / 2;

        addLabel(m_mainLayer, fmt::format("Beaten: {}  |  Records: {}  |  {} pts",
            m_player.beaten.size(), m_player.progress.size(), m_player.totalPoints),
            "goldFont.fnt", 0.65f, size.width - 40, {cx, 214});
        addLabel(m_mainLayer, m_player.bio.empty() ? "No bio yet." : m_player.bio,
            "bigFont.fnt", 0.38f, size.width - 40, {cx, 192});

        for (auto const& r : m_player.progress) {
            m_records.push_back(fmt::format("{} ({}%)", r.title, r.percentage));
        }
        this->addColumn("Beaten Levels", m_player.beaten, size.width * 0.27f, 0);
        this->addColumn("Records", m_records, size.width * 0.73f, 1);
    }

public:
    static PlayerProfilePopup* create(Player const& player) {
        auto ret = new PlayerProfilePopup();
        ret->m_player = player;
        if (ret->init(420.f, 270.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class LimonPopup : public Popup {
    async::TaskHolder<web::WebResponse> m_levelsTask;
    async::TaskHolder<web::WebResponse> m_usersTask;
    static constexpr char const* TABS[3] = {"Levels", "Leaderboards", "Players"};
    CCMenuItemSpriteExtra* m_tabs[3] = {};
    CCNode* m_content = nullptr;
    CCMenu* m_boardMenu = nullptr;
    std::vector<Player> m_shownPlayers;
    int m_tab = 0;
    bool m_byBeaten = false;
    bool m_levelsFailed = false;
    bool m_usersFailed = false;

    CCMenuItemSpriteExtra* addButton(CCMenu* menu, char const* text, float scale,
                                     CCPoint pos, SEL_MenuHandler selector, int tag = 0) {
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create(text, "bigFont.fnt", "GJ_button_01.png", scale), this, selector);
        btn->setPosition(pos);
        btn->setTag(tag);
        menu->addChild(btn);
        return btn;
    }

    void buildContent() {
        this->setTitle("Limon de Geometry Dash");
        auto size = m_mainLayer->getContentSize();

        float x[3] = {0.2f, 0.5f, 0.8f};
        for (int i = 0; i < 3; ++i) {
            m_tabs[i] = this->addButton(m_buttonMenu, TABS[i], 0.62f, {size.width * x[i], size.height - 58},
                menu_selector(LimonPopup::onTab), i);
        }
        this->addButton(m_buttonMenu, "Website", 0.5f, {size.width - 60, 28},
            menu_selector(LimonPopup::onWebsite));

        this->addButton(m_buttonMenu, "GDDL", 0.5f, {size.width - 145, 28},
            menu_selector(LimonPopup::onGddlSite));

        m_boardMenu = CCMenu::create();
        m_boardMenu->setPosition({0, 0});
        this->addButton(m_boardMenu, "Points", 0.5f, {60, 28}, menu_selector(LimonPopup::onBoard), 0);
        this->addButton(m_boardMenu, "Most Beaten", 0.5f, {170, 28}, menu_selector(LimonPopup::onBoard), 1);
        m_mainLayer->addChild(m_boardMenu, 10);

        m_content = CCNode::create();
        m_mainLayer->addChild(m_content);

        this->render();
        this->fetchData();
    }

    void fetchData() {
        auto levelsReq = web::WebRequest();
        m_levelsTask.spawn(levelsReq.get(LEVELS_URL), [this](web::WebResponse res) {
            auto json = res.json();
            m_levelsFailed = !res.ok() || json.isErr();
            if (!m_levelsFailed) parseLevels(json.unwrap());
            this->render();
        });
        auto usersReq = web::WebRequest();
        m_usersTask.spawn(usersReq.get(USERS_URL), [this](web::WebResponse res) {
            auto json = res.json();
            m_usersFailed = !res.ok() || json.isErr();
            if (!m_usersFailed) parseUsers(json.unwrap());
            this->render();
        });
    }

    void onTab(CCObject* sender) {
        m_tab = sender->getTag();
        this->render();
    }

    void onBoard(CCObject* sender) {
        m_byBeaten = sender->getTag() == 1;
        this->render();
    }

    void onWebsite(CCObject*) {
        web::openLinkInBrowser(WEBSITE_URL);
    }

    void onGddlSite(CCObject*) {
        web::openLinkInBrowser("https://gdladder.com");
    }

    void render() {
        m_content->removeAllChildren();
        for (int i = 0; i < 3; ++i) {
            m_tabs[i]->setNormalImage(ButtonSprite::create(TABS[i], "bigFont.fnt",
                i == m_tab ? "GJ_button_02.png" : "GJ_button_01.png", 0.62f));
        }
        m_boardMenu->setVisible(m_tab == 1);
        m_boardMenu->setEnabled(m_tab == 1);

        auto size = m_mainLayer->getContentSize();
        auto& store = Store::get();
        bool ready = m_tab == 0 ? store.hasLevels : store.hasLevels && store.hasUsers;
        bool failed = m_tab == 0 ? m_levelsFailed : m_levelsFailed || m_usersFailed;

        auto message = [&](std::string const& text) {
            addLabel(m_content, text, "bigFont.fnt", 0.5f, 300, {size.width / 2, 135});
        };
        if (!ready) return message(failed ? "Could not load. Try again." : "Loading...");

        std::vector<Row> rows;
        if (m_tab == 0) {
            for (auto const& l : store.levels) {
                auto sub = fmt::format("By {}", l.creator);
                if (!l.tier.empty()) sub += fmt::format("  -  Tier {}", l.tier);
                rows.push_back({fmt::format("#{} {}", l.rank, l.title), sub,
                    fmt::format("{} pts", l.points)});
            }
        } else {
            m_shownPlayers = store.players;
            if (m_tab == 1) {
                bool byBeaten = m_byBeaten;
                std::erase_if(m_shownPlayers, [byBeaten](Player const& p) {
                    return byBeaten ? p.beaten.empty() : p.totalPoints == 0;
                });
                std::stable_sort(m_shownPlayers.begin(), m_shownPlayers.end(),
                    [byBeaten](Player const& a, Player const& b) {
                        auto an = static_cast<int>(a.beaten.size());
                        auto bn = static_cast<int>(b.beaten.size());
                        if (byBeaten) return an != bn ? an > bn : a.totalPoints > b.totalPoints;
                        return a.totalPoints != b.totalPoints ? a.totalPoints > b.totalPoints : an > bn;
                    });
                if (m_shownPlayers.size() > 10) m_shownPlayers.resize(10);
            }
            for (size_t i = 0; i < m_shownPlayers.size(); ++i) {
                auto const& p = m_shownPlayers[i];
                if (m_tab == 1) {
                    rows.push_back({fmt::format("#{} {}", i + 1, p.username),
                        fmt::format("{} beaten", p.beaten.size()),
                        m_byBeaten ? "" : fmt::format("{} pts", p.totalPoints)});
                } else {
                    rows.push_back({p.username,
                        fmt::format("{} beaten  -  {} records", p.beaten.size(), p.progress.size()), ""});
                }
            }
        }
        if (rows.empty()) return message("Nothing here yet.");

        addList(m_content, rows, {25, 56}, size.width - 50, 156,
            this, menu_selector(LimonPopup::onRow));
    }

    void onRow(CCObject* sender) {
        auto i = static_cast<size_t>(sender->getTag());
        if (m_tab == 0) {
            auto& levels = Store::get().levels;
            if (i < levels.size()) LevelDetailPopup::create(levels[i])->show();
        } else if (i < m_shownPlayers.size()) {
            PlayerProfilePopup::create(m_shownPlayers[i])->show();
        }
    }

public:
    static LimonPopup* create() {
        auto ret = new LimonPopup();
        if (ret->init(450.f, 290.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

// La pantalla de Search es LevelSearchLayer (MoreSearchLayer es la ventana de filtros)
class $modify(LimonSearchLayer, LevelSearchLayer) {
    struct Fields {
        async::TaskHolder<web::WebResponse> m_logoTask;
        Ref<CCNode> m_icon;
    };

    bool init(int type) {
        if (!LevelSearchLayer::init(type)) return false;

        auto icon = CCNode::create();
        icon->setContentSize({36, 36});
        auto fallback = ButtonSprite::create("L", "bigFont.fnt", "GJ_button_01.png", 0.8f);
        fallback->setPosition({18, 18});
        icon->addChild(fallback);
        m_fields->m_icon = icon;

        auto btn = CCMenuItemSpriteExtra::create(
            icon, this, menu_selector(LimonSearchLayer::onOpenLimon));
        btn->setID("limon-search-btn"_spr);

        // A la derecha de la flecha de regresar (esquina de arriba a la izquierda)
        auto winSize = CCDirector::get()->getWinSize();
        CCPoint pos = {70.f, winSize.height - 23.f};
        btn->setPosition(pos);

        auto menu = CCMenu::create();
        menu->setPosition({0, 0});
        menu->setID("limon-menu"_spr);
        menu->addChild(btn);
        this->addChild(menu, 10);

        auto req = web::WebRequest();
        m_fields->m_logoTask.spawn(req.get(LOGO_URL), [this](web::WebResponse res) {
            if (!res.ok()) return;
            auto data = res.data();
            if (data.empty()) return;

            auto img = new CCImage();
            auto tex = new CCTexture2D();
            if (img->initWithImageData(const_cast<uint8_t*>(data.data()), static_cast<int>(data.size()))
                && tex->initWithImage(img)) {
                auto spr = CCSprite::createWithTexture(tex);
                auto s = spr->getContentSize();
                spr->setScale(36.f / std::max({s.width, s.height, 1.f}));
                spr->setPosition({18, 18});
                m_fields->m_icon->removeAllChildren();
                m_fields->m_icon->addChild(spr);
            }
            img->release();
            tex->release();
        });
        return true;
    }

    void onOpenLimon(CCObject*) {
        LimonPopup::create()->show();
    }
};

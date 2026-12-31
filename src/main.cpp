#include <Geode/Geode.hpp>
#include <Geode/modify/LevelSearchLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/base64.hpp>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <map>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr auto WEBSITE_URL = "https://awakristal.github.io/limon-de-gd/";
    constexpr auto GDDL_BUTTON_URL = "https://i.ibb.co/SDrMFNFv/GDDL.png";
    constexpr auto LEVELS_URL =
        "https://firestore.googleapis.com/v1/projects/limon-de-geometry-dash/databases/(default)/documents/levels?pageSize=300"
        "&mask.fieldPaths=rank&mask.fieldPaths=points&mask.fieldPaths=title&mask.fieldPaths=creator&mask.fieldPaths=verifier&mask.fieldPaths=victors&mask.fieldPaths=levelId&mask.fieldPaths=gddlTier&mask.fieldPaths=showcaseUrl";
    constexpr auto USERS_URL =
        "https://firestore.googleapis.com/v1/projects/limon-de-geometry-dash/databases/(default)/documents/users?pageSize=300"
        "&mask.fieldPaths=username&mask.fieldPaths=bio&mask.fieldPaths=passedLevels&mask.fieldPaths=levelRecords";

    constexpr auto IMAGE_URL =
        "https://firestore.googleapis.com/v1/projects/limon-de-geometry-dash/databases/(default)/documents/levels/{}?mask.fieldPaths=img";

    constexpr auto LOGO_URL = "https://i.ibb.co/7JgfGqR3/boton-LDGD.png";
    CCTexture2D* g_logo = nullptr;

    auto logoPath() {
        return Mod::get()->getSaveDir() / fmt::format("logo-{}.png", std::hash<std::string>{}(LOGO_URL));
    }

    bool setLogo(std::vector<uint8_t> data) {
        if (data.empty()) return false;
        auto img = new CCImage();
        auto tex = new CCTexture2D();
        bool ok = img->initWithImageData(data.data(), static_cast<int>(data.size())) && tex->initWithImage(img);
        img->release();
        if (ok) g_logo = tex;
        else tex->release();
        return ok;
    }

    bool loadSavedLogo() {
        if (g_logo) return true;
        auto data = utils::file::readBinary(logoPath());
        return data.isOk() && setLogo(data.unwrap());
    }

    void saveLogo(web::WebResponse& res) {
        if (!res.ok()) return;
        auto data = res.data();
        if (setLogo(data)) {
            (void)utils::file::writeBinary(logoPath(), data);
        }
    }

    void placeLogo(CCNode* icon) {
        if (!g_logo) return;
        auto spr = CCSprite::createWithTexture(g_logo);
        auto s = spr->getContentSize();
        spr->setScale(36.f / std::max({s.width, s.height, 1.f}));
        spr->setPosition(icon->getContentSize() / 2);
        icon->addChild(spr);
    }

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
        std::string title, creator, verifier, victors, levelId, tier, showcase, doc;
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
            l.doc = docId(doc);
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

    void shrink(CCMenuItemSpriteExtra* btn, float maxWidth, float maxHeight) {
        auto size = btn->getContentSize();
        float s = std::min({1.f, maxWidth / size.width, maxHeight / size.height});
        btn->setScale(s);
        btn->m_baseScale = s;
    }


    void addPager(CCNode* parent, CCMenu* menu, int page, int pages, CCPoint pos,
                  CCObject* target, SEL_MenuHandler selector, int prevTag, int nextTag) {
        if (pages <= 1) return;
        addLabel(parent, fmt::format("Page {}/{}", page + 1, pages), "goldFont.fnt", 0.45f, 80, pos);
        for (int side : {-1, 1}) {
            if ((side < 0 && page == 0) || (side > 0 && page == pages - 1)) continue;
            auto arrow = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
            arrow->setScale(0.4f);
            arrow->setFlipX(side > 0);
            auto btn = CCMenuItemSpriteExtra::create(arrow, target, selector);
            btn->setPosition(pos + ccp(side * 55.f, 0));
            btn->setTag(side < 0 ? prevTag : nextTag);
            menu->addChild(btn);
        }
    }

    int officialId(std::string const& title) {
        auto k = keyOf(title);
        if (k == "clubstep") return 14;
        if (k == "theory of everything 2") return 18;
        if (k == "deadlocked") return 20;
        return 0;
    }

    std::string ordinal(int n) {
        char const* end = "th";
        if (n % 100 < 11 || n % 100 > 13) {
            if (n % 10 == 1) end = "st";
            else if (n % 10 == 2) end = "nd";
            else if (n % 10 == 3) end = "rd";
        }
        return fmt::format("{}{}", n, end);
    }

    int pageCount(size_t items) {
        return std::max(1, static_cast<int>((items + 4) / 5));
    }

    struct Row {
        std::string title, subtitle, value;
        int place = 0;
        int tag = -1;
    };

    ccColor3B medalColor(int place) {
        if (place == 1) return {255, 215, 70};
        if (place == 2) return {205, 220, 240};
        if (place == 3) return {240, 160, 90};
        return {255, 255, 255};
    }

    void addList(CCNode* parent, std::vector<Row> const& rows, CCPoint pos, float width,
                 float viewHeight, CCObject* target = nullptr, SEL_MenuHandler onView = nullptr) {
        float rowH = 35;
        float contentHeight = std::max(viewHeight, rows.size() * rowH);

        auto frame = CCLayerColor::create({114, 63, 31, 255}, width + 6, viewHeight + 6);
        frame->setPosition(pos - ccp(3, 3));
        parent->addChild(frame);

        auto scroll = ScrollLayer::create({width, viewHeight});
        scroll->ignoreAnchorPointForPosition(true);
        scroll->setPosition(pos);
        scroll->m_contentLayer->setContentSize({width, contentHeight});

        for (size_t i = 0; i < rows.size(); ++i) {
            auto const& data = rows[i];
            ccColor4B color = i % 2 == 0 ? ccColor4B{161, 88, 44, 255} : ccColor4B{194, 114, 62, 255};
            if (data.place == 1) color = {160, 118, 20, 255};
            if (data.place == 2) color = {108, 118, 138, 255};
            if (data.place == 3) color = {130, 72, 32, 255};
            auto row = CCLayerColor::create(color, width, rowH);
            row->setPosition({0, contentHeight - (i + 1) * rowH});

            bool hasButton = onView && data.tag >= 0;
            float right = hasButton ? width - 62 : width - 10;
            float titleWidth = data.value.empty() ? right - 10 : width * 0.52f;
            bool twoLines = !data.subtitle.empty();

            auto title = CCLabelBMFont::create(data.title.c_str(), "bigFont.fnt");
            title->setAnchorPoint({0.f, 0.5f});
            title->limitLabelWidth(titleWidth, 0.45f, 0.2f);
            title->setPosition({10, twoLines ? 23.f : 17.5f});
            title->setColor(medalColor(data.place));
            row->addChild(title);

            if (twoLines) {
                addLabel(row, data.subtitle, "goldFont.fnt", 0.36f, titleWidth, {10, 9}, {0.f, 0.5f});
            }
            if (!data.value.empty()) {
                addLabel(row, data.value, "goldFont.fnt", 0.5f, width * 0.25f, {right, 17.5f}, {1.f, 0.5f});
            }
            if (hasButton) {
                auto menu = CCMenu::create();
                menu->setPosition({0, 0});
                auto view = CCMenuItemSpriteExtra::create(
                    ButtonSprite::create("View", 56, true, "bigFont.fnt", "GJ_button_01.png", 30.f, 0.65f),
                    target, onView);
                view->setPosition({width - 31, 17.5f});
                view->setTag(data.tag);
                menu->addChild(view);
                shrink(view, 52.f, 19.f);
                row->addChild(menu);
            }
            scroll->m_contentLayer->addChild(row);
        }
        parent->addChild(scroll);
        scroll->scrollToTop();
    }
}

void openProfile(std::string const& name);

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

class GddlPopup : public Popup {
    std::string m_url;

    void buildContent() {
        this->setTitle("About GDDL");
        addLabel(m_mainLayer, "Demon classification reference", "goldFont.fnt", 0.55f, 340, {190, 175});
        addLabel(m_mainLayer, "Limon de Geometry Dash (LDGD) uses GDDL as a",
            "bigFont.fnt", 0.38f, 340, {190, 145});
        addLabel(m_mainLayer, "reference for the classification of Demon levels.",
            "bigFont.fnt", 0.38f, 340, {190, 129});
        addLabel(m_mainLayer, "Visit the Site here:", "goldFont.fnt", 0.55f, 340, {190, 98});
        addLabel(m_mainLayer, m_url, "bigFont.fnt", 0.35f, 340, {190, 78});
        makeButton(m_buttonMenu, "Open GDDL", 0.65f, {190, 35},
            this, menu_selector(GddlPopup::onOpen), "GJ_button_01.png");
    }

    void onOpen(CCObject*) { web::openLinkInBrowser(m_url); }

public:
    static GddlPopup* create(std::string const& url = "https://gdladder.com") {
        auto ret = new GddlPopup();
        ret->m_url = url;
        if (ret->init(380.f, 230.f, "GJ_square01.png")) {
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
    CCNode* m_pageNode = nullptr;
    CCMenu* m_pageMenu = nullptr;
    int m_page = 0;
    CCNode* m_imageBox = nullptr;
    async::TaskHolder<web::WebResponse> m_imageTask;
    async::TaskHolder<web::WebResponse> m_downloadTask;

    void showImageText(char const* text) {
        m_imageBox->removeAllChildren();
        addLabel(m_imageBox, text, "bigFont.fnt", 0.45f, 200, {112, 63});
    }

    void loadImage() {
        auto frame = CCLayerColor::create({0, 0, 0, 120}, 224, 126);
        frame->setPosition({m_mainLayer->getContentSize().width / 2 - 112, 132});
        m_mainLayer->addChild(frame);
        m_imageBox = CCNode::create();
        frame->addChild(m_imageBox);
        this->showImageText("Loading...");

        auto req = web::WebRequest();
        m_imageTask.spawn(req.get(fmt::format(IMAGE_URL, m_level.doc)), [this](web::WebResponse res) {
            auto json = res.json();
            if (!res.ok() || json.isErr()) return this->showImageText("No image");
            auto root = json.unwrap();
            if (!root.contains("fields")) return this->showImageText("No image");
            auto source = trim(getString(root["fields"], "img"));

            if (source.starts_with("data:")) {
                auto comma = source.find(',');
                if (comma == std::string::npos) return this->showImageText("No image");
                auto data = utils::base64::decode(source.substr(comma + 1), utils::base64::Base64Variant::Normal);
                if (data.isErr()) return this->showImageText("No image");
                return this->showImage(data.unwrap());
            }
            if (!source.starts_with("http")) return this->showImageText("No image");

            auto download = web::WebRequest();
            m_downloadTask.spawn(download.get(source), [this](web::WebResponse file) {
                if (!file.ok()) return this->showImageText("No image");
                this->showImage(file.data());
            });
        });
    }

    void showImage(std::vector<uint8_t> data) {
        if (data.empty()) return this->showImageText("No image");
        auto img = new CCImage();
        auto tex = new CCTexture2D();
        if (img->initWithImageData(data.data(), static_cast<int>(data.size())) && tex->initWithImage(img)) {
            auto spr = CCSprite::createWithTexture(tex);
            auto s = spr->getContentSize();
            spr->setScale(std::min(224.f / s.width, 126.f / s.height));
            spr->setPosition({112, 63});
            m_imageBox->removeAllChildren();
            m_imageBox->addChild(spr);
        } else {
            this->showImageText("No image");
        }
        img->release();
        tex->release();
    }

    CCNode* paperIcon() {
        auto icon = CCNode::create();
        icon->setContentSize({16, 18});
        auto sheet = [&](CCPoint pos, ccColor4B color) {
            auto border = CCLayerColor::create({0, 0, 0, 255}, 11, 14);
            border->setPosition(pos);
            auto paper = CCLayerColor::create(color, 9, 12);
            paper->setPosition({1, 1});
            border->addChild(paper);
            icon->addChild(border);
        };
        sheet({4, 3}, {190, 190, 190, 255});
        sheet({1, 0}, {255, 255, 255, 255});
        return icon;
    }

    void addName(std::string const& text, float scale, float maxWidth, CCPoint pos,
                 ccColor3B color, SEL_MenuHandler selector, int tag = 0, CCMenu* menu = nullptr) {
        auto label = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
        label->limitLabelWidth(maxWidth, scale, 0.2f);
        label->setColor(color);
        auto node = CCNode::create();
        node->setContentSize(label->getScaledContentSize() + CCSize{6, 4});
        label->setPosition(node->getContentSize() / 2);
        node->addChild(label);
        auto btn = CCMenuItemSpriteExtra::create(node, this, selector);
        btn->setPosition(pos);
        btn->setTag(tag);
        (menu ? menu : m_buttonMenu)->addChild(btn);
    }

    void buildContent() {
        this->setTitle(fmt::format("#{} {}", m_level.rank, m_level.title));
        auto size = m_mainLayer->getContentSize();
        // Keep the level-detail close button fully inside the popup.
        if (m_closeBtn) m_closeBtn->setPosition({14.f, size.height - 14.f});
        float cx = size.width / 2;

        addLabel(m_mainLayer, "By: " + m_level.creator,
            "bigFont.fnt", 0.42f, size.width - 40, {cx, 268});

        this->loadImage();

        addLabel(m_mainLayer, fmt::format("{} pts", m_level.points),
            "goldFont.fnt", 0.6f, 105, {65, 210});
        addLabel(m_mainLayer, "Tier: " + (m_level.tier.empty() ? std::string("N/A") : m_level.tier),
            "goldFont.fnt", 0.55f, 105, {65, 188});
        if (!m_level.levelId.empty()) {
            addLabel(m_mainLayer, "Level ID", "goldFont.fnt", 0.55f, 80, {size.width - 62, 210});
            auto id = CCLabelBMFont::create(m_level.levelId.c_str(), "bigFont.fnt");
            id->limitLabelWidth(72, 0.35f, 0.2f);
            id->setPosition({size.width - 70, 188});
            m_mainLayer->addChild(id, 1);
            auto copy = CCMenuItemSpriteExtra::create(
                this->paperIcon(), this, menu_selector(LevelDetailPopup::onCopy));
            copy->setPosition({size.width - 70 + id->getScaledContentSize().width / 2 + 12, 188});
            m_buttonMenu->addChild(copy);
        }

        this->addName("Verified by: " + m_level.verifier, 0.4f, size.width - 40, {cx, 121},
            {130, 230, 255}, menu_selector(LevelDetailPopup::onVerifier));
        addLabel(m_mainLayer, "Victors", "goldFont.fnt", 0.6f, 200, {cx, 105});

        for (auto const& entry : utils::string::split(m_level.victors, ",")) {
            auto name = trim(entry.substr(entry.find(':') + 1));
            auto k = keyOf(name);
            if (!k.empty() && k != "none" && k != "ninguno") m_victors.push_back(name);
        }
        m_pageNode = CCNode::create();
        m_mainLayer->addChild(m_pageNode);
        m_pageMenu = CCMenu::create();
        m_pageMenu->setPosition({0, 0});
        m_mainLayer->addChild(m_pageMenu, 10);
        this->showVictors();

        struct Action {
            char const* text;
            char const* bg;
            SEL_MenuHandler selector;
        };
        bool hasId = isNumber(m_level.levelId);
        std::vector<Action> actions;
        if (hasId || officialId(m_level.title)) {
            actions.push_back({"Play", "GJ_button_01.png", menu_selector(LevelDetailPopup::onPlay)});
        }
        actions.push_back({"Showcase", "GJ_button_03.png", menu_selector(LevelDetailPopup::onShowcase)});
        actions.push_back({"GDDL", "GJ_button_01.png", menu_selector(LevelDetailPopup::onGddl)});
        float slot = size.width / actions.size();
        for (size_t i = 0; i < actions.size(); ++i) {
            auto btn = CCMenuItemSpriteExtra::create(
                ButtonSprite::create(actions[i].text, 110, true, "bigFont.fnt", actions[i].bg, 32.f, 0.8f),
                this, actions[i].selector);
            btn->setPosition({slot * (i + 0.5f), 23});
            m_buttonMenu->addChild(btn);
            shrink(btn, slot - 16, 34.f);
        }
    }

    void showVictors() {
        m_pageNode->removeAllChildren();
        m_pageMenu->removeAllChildren();
        float cx = m_mainLayer->getContentSize().width / 2;

        if (m_victors.empty()) {
            addLabel(m_pageNode, "None yet", "bigFont.fnt", 0.4f, 200, {cx, 78});
        }
        size_t first = m_page * 8;
        size_t last = std::min(m_victors.size(), first + 8);
        for (size_t i = first; i < last; ++i) {
            int n = static_cast<int>(i);
            int spot = static_cast<int>(i - first);
            this->addName(fmt::format("{}. {}", ordinal(n + 1), m_victors[i]), 0.38f, 180,
                {cx + (spot < 4 ? -100.f : 100.f), 89.f - (spot % 4) * 14.f}, medalColor(n + 1),
                menu_selector(LevelDetailPopup::onVictor), n, m_pageMenu);
        }
        if (m_page > 0) {
            makeButton(m_pageMenu, "Back", 0.35f, {55, 105}, this,
                menu_selector(LevelDetailPopup::onPage), "GJ_button_04.png", 0);
        }
        if (last < m_victors.size()) {
            makeButton(m_pageMenu, "More", 0.35f, {m_mainLayer->getContentSize().width - 55, 105}, this,
                menu_selector(LevelDetailPopup::onPage), "GJ_button_01.png", 1);
        }
    }

    void onPage(CCObject* sender) {
        m_page += sender->getTag() == 0 ? -1 : 1;
        this->showVictors();
    }

    void onVerifier(CCObject*) { openProfile(m_level.verifier); }
    void onVictor(CCObject* sender) {
        auto i = static_cast<size_t>(sender->getTag());
        if (i < m_victors.size()) openProfile(m_victors[i]);
    }
    void onShowcase(CCObject*) { ShowcasePopup::create(m_level.showcase)->show(); }
    void onGddl(CCObject*) {
        if (isNumber(m_level.levelId)) {
            GddlPopup::create("https://gdladder.com/level/" + m_level.levelId)->show();
        } else {
            GddlPopup::create()->show();
        }
    }
    void onPlay(CCObject*) {
        int official = officialId(m_level.title);
        auto scene = official
            ? LevelSelectLayer::scene(official - 1)
            : LevelBrowserLayer::scene(GJSearchObject::create(SearchType::Search, m_level.levelId));
        CCDirector::get()->pushScene(CCTransitionFade::create(0.5f, scene));
    }
    void onCopy(CCObject*) {
        utils::clipboard::write(m_level.levelId);
        Notification::create("Level ID copied!", NotificationIcon::Success)->show();
    }

public:
    static LevelDetailPopup* create(Level const& level) {
        auto ret = new LevelDetailPopup();
        ret->m_level = level;
        if (ret->init(460.f, 310.f, "GJ_square01.png")) {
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

    CCNode* m_pageNode = nullptr;
    CCMenu* m_pageMenu = nullptr;
    int m_pages[2] = {0, 0};

    void addColumn(std::string const& title, std::vector<std::string> const& lines, float x, int column) {
        addLabel(m_pageNode, title, "goldFont.fnt", 0.65f, 180, {x, 168});
        if (lines.empty()) addLabel(m_pageNode, "None yet", "bigFont.fnt", 0.4f, 180, {x, 146});
        size_t first = m_pages[column] * 5;
        size_t last = std::min(lines.size(), first + 5);
        for (size_t i = first; i < last; ++i) {
            addLabel(m_pageNode, fmt::format("{}. {}", i + 1, lines[i]), "bigFont.fnt", 0.38f, 180,
                {x, 146.f - (i - first) * 18.f});
        }
        addPager(m_pageNode, m_pageMenu, m_pages[column], pageCount(lines.size()), {x, 45},
            this, menu_selector(PlayerProfilePopup::onPage), column * 2, column * 2 + 1);
    }

    void showColumns() {
        m_pageNode->removeAllChildren();
        m_pageMenu->removeAllChildren();
        float width = m_mainLayer->getContentSize().width;
        this->addColumn("Beaten Levels", m_player.beaten, width * 0.27f, 0);
        this->addColumn("Records", m_records, width * 0.73f, 1);
    }

    void onPage(CCObject* sender) {
        int tag = sender->getTag();
        m_pages[tag / 2] += tag % 2 == 0 ? -1 : 1;
        this->showColumns();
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
        m_pageNode = CCNode::create();
        m_mainLayer->addChild(m_pageNode);
        m_pageMenu = CCMenu::create();
        m_pageMenu->setPosition({0, 0});
        m_mainLayer->addChild(m_pageMenu, 10);
        this->showColumns();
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

void openProfile(std::string const& name) {
    auto& store = Store::get();
    if (!store.hasUsers) {
        Notification::create("Players are still loading", NotificationIcon::Info)->show();
        return;
    }
    for (auto const& p : store.players) {
        if (keyOf(p.username) == keyOf(name)) {
            PlayerProfilePopup::create(p)->show();
            return;
        }
    }
    Notification::create(fmt::format("No profile found for {}", name), NotificationIcon::Info)->show();
}

class LimonPopup : public Popup {
    static constexpr char const* TABS[3] = {"Levels", "Leaderboards", "Players"};
    static constexpr int FILTERS[4] = {0, 3, 5, 10};

    async::TaskHolder<web::WebResponse> m_levelsTask;
    async::TaskHolder<web::WebResponse> m_usersTask;
    async::TaskHolder<web::WebResponse> m_gddlImageTask;
    CCMenuItemSpriteExtra* m_gddlPlaceholder = nullptr;
    CCMenuItemSpriteExtra* m_tabs[3] = {};
    CCMenu* m_optionMenu = nullptr;
    CCNode* m_content = nullptr;
    TextInput* m_search = nullptr;
    std::vector<Player> m_shownPlayers;
    std::string m_query;
    int m_tab = 0;
    int m_filter = 0;
    bool m_byBeaten = false;
    bool m_levelsFailed = false;
    bool m_usersFailed = false;

    void buildContent() {
        this->setTitle("Limon de Geometry Dash", "goldFont.fnt", 0.75f, 17.f);
        auto size = m_mainLayer->getContentSize();
        float cx = size.width / 2;

        // Keep the close button fully inside the popup's top-left corner.
        if (m_closeBtn) m_closeBtn->setPosition({14.f, size.height - 14.f});

        addLabel(m_mainLayer, "\"Who needs demons when you got limones?\"",
            "bigFont.fnt", 0.34f, size.width - 40, {cx, 275});
        addLabel(m_mainLayer, "Made by AwaKristal", "goldFont.fnt", 0.42f, 200, {cx, 262});

        float x[3] = {0.2f, 0.5f, 0.8f};
        for (int i = 0; i < 3; ++i) {
            m_tabs[i] = makeButton(m_buttonMenu, TABS[i], 0.63f, {size.width * x[i], 241},
                this, menu_selector(LimonPopup::onTab), "GJ_button_01.png", i);
            shrink(m_tabs[i], 128.f, 24.f);
        }
        m_gddlPlaceholder = makeButton(m_buttonMenu, "GDDL", 0.40f, {size.width - 145, 26},
            this, menu_selector(LimonPopup::onGddl), "GJ_button_01.png");
        shrink(m_gddlPlaceholder, 56.f, 22.f);
        m_gddlPlaceholder->setPosition({size.width - 124, 26});

        auto website = makeButton(m_buttonMenu, "Website", 0.42f, {size.width - 60, 26},
            this, menu_selector(LimonPopup::onWebsite));
        shrink(website, 94.f, 24.f);

        auto request = web::WebRequest();
        m_gddlImageTask.spawn(request.get(GDDL_BUTTON_URL), [this, size](web::WebResponse res) {
            if (!res.ok()) return;
            auto data = res.data();
            if (data.empty()) return;

            auto image = new CCImage();
            if (!image->initWithImageData(data.data(), static_cast<int>(data.size()))) {
                image->release();
                return;
            }

            auto texture = new CCTexture2D();
            if (!texture->initWithImage(image)) {
                image->release();
                texture->release();
                return;
            }
            image->release();
            texture->autorelease();

            auto sprite = CCSprite::createWithTexture(texture);
            if (!sprite) return;

            auto spriteSize = sprite->getContentSize();
            float scale = std::min(48.f / std::max(spriteSize.width, 1.f),
                                   22.f / std::max(spriteSize.height, 1.f));
            sprite->setScale(scale);

            auto imageButton = CCMenuItemSpriteExtra::create(
                sprite, this, menu_selector(LimonPopup::onGddl));
            imageButton->setPosition({size.width - 124, 26});
            if (m_gddlPlaceholder) {
                m_gddlPlaceholder->removeFromParent();
                m_gddlPlaceholder = nullptr;
            }
            m_buttonMenu->addChild(imageButton);
        });

        m_search = TextInput::create(300.f, "Search...");
        m_search->setScale(0.68f);
        m_search->setCommonFilter(CommonFilter::Any);
        m_search->setPosition({125, 212});
        m_search->setCallback([this](std::string const& text) {
            m_query = keyOf(text);
            this->render();
        });
        m_mainLayer->addChild(m_search, 5);

        m_optionMenu = CCMenu::create();
        m_optionMenu->setPosition({0, 0});
        m_mainLayer->addChild(m_optionMenu, 10);

        m_content = CCNode::create();
        m_mainLayer->addChild(m_content);

        this->buildOptions();
        this->render();
        this->fetchData();
    }

    void buildOptions() {
        m_optionMenu->removeAllChildren();
        if (m_tab == 0) {
            char const* names[4] = {"All", "Top 3", "Top 5", "Top 10"};
            float x[4] = {247, 295, 343, 391};
            for (int i = 0; i < 4; ++i) {
                auto btn = makeButton(m_optionMenu, names[i], 0.37f, {x[i], 212}, this,
                    menu_selector(LimonPopup::onFilter),
                    m_filter == FILTERS[i] ? "GJ_button_02.png" : "GJ_button_04.png", FILTERS[i]);
                shrink(btn, 44.f, 22.f);
            }
        } else if (m_tab == 1) {
            auto points = makeButton(m_optionMenu, "Points", 0.41f, {267, 212}, this,
                menu_selector(LimonPopup::onBoard),
                m_byBeaten ? "GJ_button_04.png" : "GJ_button_02.png", 0);
            shrink(points, 78.f, 22.f);
            auto beaten = makeButton(m_optionMenu, "Levels Beaten", 0.41f, {365, 212}, this,
                menu_selector(LimonPopup::onBoard),
                m_byBeaten ? "GJ_button_02.png" : "GJ_button_04.png", 1);
            shrink(beaten, 92.f, 22.f);
        }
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
        m_query.clear();
        m_search->setString("");
        this->buildOptions();
        this->render();
    }

    void onFilter(CCObject* sender) {
        m_filter = sender->getTag();
        this->buildOptions();
        this->render();
    }

    void onBoard(CCObject* sender) {
        m_byBeaten = sender->getTag() == 1;
        this->buildOptions();
        this->render();
    }

    void onGddl(CCObject*) { GddlPopup::create()->show(); }
    void onWebsite(CCObject*) { web::openLinkInBrowser(WEBSITE_URL); }

    bool matches(int place, std::vector<std::string> const& texts) const {
        if (m_query.empty()) return true;
        auto number = m_query;
        if (number.starts_with("top")) number = trim(number.substr(3));
        else if (number.starts_with("#")) number = number.substr(1);
        if (isNumber(number)) return utils::numFromString<int>(number).unwrapOr(-1) == place;
        for (auto const& t : texts) {
            if (keyOf(t).find(m_query) != std::string::npos) return true;
        }
        return false;
    }

    void render() {
        m_content->removeAllChildren();
        for (int i = 0; i < 3; ++i) {
            m_tabs[i]->setNormalImage(ButtonSprite::create(TABS[i], "bigFont.fnt",
                i == m_tab ? "GJ_button_02.png" : "GJ_button_01.png", 0.58f));
        }

        auto size = m_mainLayer->getContentSize();
        auto& store = Store::get();

        addLabel(m_content, fmt::format("{} ranked levels  |  {} users",
            store.hasLevels ? fmt::format("{}", store.levels.size()) : "...",
            store.hasUsers ? fmt::format("{}", store.players.size()) : "..."),
            "goldFont.fnt", 0.48f, 250, {20, 26}, {0.f, 0.5f});

        auto message = [&](std::string const& text) {
            addLabel(m_content, text, "bigFont.fnt", 0.5f, 300, {size.width / 2, 122});
        };
        bool ready = m_tab == 0 ? store.hasLevels : store.hasLevels && store.hasUsers;
        bool failed = m_tab == 0 ? m_levelsFailed : m_levelsFailed || m_usersFailed;
        if (!ready) return message(failed ? "Could not load. Try again." : "Loading...");

        std::vector<Row> rows;
        if (m_tab == 0) {
            for (size_t i = 0; i < store.levels.size(); ++i) {
                auto const& l = store.levels[i];
                if (m_filter > 0 && l.rank > m_filter) continue;
                if (!this->matches(l.rank, {l.title, l.creator, l.verifier})) continue;
                auto sub = fmt::format("By: {}", l.creator);
                if (!l.tier.empty()) sub += fmt::format("  -  Tier {}", l.tier);
                rows.push_back({fmt::format("#{} {}", l.rank, l.title), sub,
                    fmt::format("{} pts", l.points),
                    l.rank <= 3 ? l.rank : 0, static_cast<int>(i)});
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
            }
            for (size_t i = 0; i < m_shownPlayers.size(); ++i) {
                auto const& p = m_shownPlayers[i];
                int place = static_cast<int>(i) + 1;
                int tag = static_cast<int>(i);
                if (m_tab == 1) {
                    if (!this->matches(place, {p.username})) continue;
                    rows.push_back({fmt::format("#{} {}", place, p.username), "",
                        m_byBeaten ? fmt::format("{} beaten", p.beaten.size())
                                   : fmt::format("{} pts", p.totalPoints),
                        place <= 3 ? place : 0, tag});
                } else {
                    if (!m_query.empty() && keyOf(p.username).find(m_query) == std::string::npos) continue;
                    rows.push_back({p.username,
                        fmt::format("{} beaten  -  {} records", p.beaten.size(), p.progress.size()),
                        "", 0, tag});
                }
            }
        }
        if (rows.empty()) return message("No results.");

        addList(m_content, rows, {25, 52}, size.width - 50, 140,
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
        if (ret->init(450.f, 310.f, "GJ_square01.png")) {
            ret->buildContent();
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(LimonSearchLayer, LevelSearchLayer) {
    struct Fields {
        async::TaskHolder<web::WebResponse> m_logoTask;
        Ref<CCNode> m_icon;
    };

    bool init(int type) {
        if (!LevelSearchLayer::init(type)) return false;

        auto icon = CCNode::create();
        icon->setContentSize({36, 36});
        m_fields->m_icon = icon;

        auto btn = CCMenuItemSpriteExtra::create(
            icon, this, menu_selector(LimonSearchLayer::onOpenLimon));
        btn->setID("limon-search-btn"_spr);

        auto winSize = CCDirector::get()->getWinSize();
        CCPoint pos = {70.f, winSize.height - 23.f};
        btn->setPosition(pos);

        auto menu = CCMenu::create();
        menu->setPosition({0, 0});
        menu->setID("limon-menu"_spr);
        menu->addChild(btn);
        this->addChild(menu, 10);

        if (loadSavedLogo()) {
            placeLogo(icon);
        } else {
            auto req = web::WebRequest();
            m_fields->m_logoTask.spawn(req.get(LOGO_URL), [this](web::WebResponse res) {
                saveLogo(res);
                placeLogo(m_fields->m_icon);
            });
        }
        return true;
    }

    void onOpenLimon(CCObject*) {
        LimonPopup::create()->show();
    }
};

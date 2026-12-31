#include <Geode/Geode.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/CCLabelBMFont.hpp>
#include <Geode/modify/CCLabelAtlas.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace larp {

enum Mode { Off = 0, Vanilla = 1, MegaHack = 2 };

struct Config {
    int mode = Off;
    int fps = 3500;
    int min = 3450;
    int max = 3550;
} cfg;

int current = 3500;

void saveConfig() {
    auto mod = Mod::get();
    mod->setSavedValue<int>("mode", cfg.mode);
    mod->setSavedValue<int>("fps", cfg.fps);
    mod->setSavedValue<int>("min", cfg.min);
    mod->setSavedValue<int>("max", cfg.max);
}

// Camina al azar alrededor del valor elegido, sin salirse del rango.
bool stepValue() {
    static std::mt19937 rng{std::random_device{}()};
    static auto last = std::chrono::steady_clock::now();

    auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::milliseconds(200)) return false;
    last = now;

    int step = std::max(1, (cfg.max - cfg.min) / 8);
    std::uniform_int_distribution<int> dist(-step, step);
    // el segundo término lo jala de vuelta hacia el valor base
    current = std::clamp(current + dist(rng) + (cfg.fps - current) / 4, cfg.min, cfg.max);
    return true;
}

bool isDigit(char c) {
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

std::string formatLike(double value, std::string const& sample) {
    auto dot = sample.find_first_of(".,");
    int decimals = dot == std::string::npos ? 0 : static_cast<int>(sample.size() - dot - 1);
    return fmt::format("{:.{}f}", value, decimals);
}

// Reconoce "240 FPS", "240.0FPS" o "FPS: 240" y cambia solo el número.
bool fakeMegaHackText(char const* str, std::string& out) {
    if (!str || !std::strstr(str, "FPS")) return false;
    std::string s = str;
    size_t i = 0;
    auto skip = [&] {
        while (i < s.size() && (s[i] == ' ' || s[i] == ':')) i++;
    };
    auto word = [&] {
        if (s.compare(i, 3, "FPS") != 0) return false;
        i += 3;
        return true;
    };

    skip(); word(); skip();
    size_t start = i;
    while (i < s.size() && (isDigit(s[i]) || s[i] == '.' || s[i] == ',')) i++;
    size_t end = i;
    if (end == start || !isDigit(s[start])) return false;
    skip(); word(); skip();
    if (i != s.size()) return false;

    out = s.substr(0, start) + formatLike(current, s.substr(start, end - start)) + s.substr(end);
    return true;
}

// El contador del juego: cambia el primer número y, si hay un segundo
// (tiempo por frame), lo calcula a partir del FPS falso.
std::string fakeVanillaText(char const* str) {
    std::string s = str ? str : "";
    std::string out;
    size_t i = 0;
    int found = 0;
    while (i < s.size()) {
        if (isDigit(s[i]) && found < 2) {
            size_t start = i;
            while (i < s.size() && (isDigit(s[i]) || s[i] == '.')) i++;
            auto sample = s.substr(start, i - start);
            double value = found == 0 ? current : 1.0 / std::max(1, current);
            out += formatLike(value, sample);
            found++;
        }
        else {
            out += s[i++];
        }
    }
    return out;
}

bool isVanillaLabel(void* label) {
    auto fpsLabel = CCDirector::get()->m_pFPSLabel;
    return fpsLabel && static_cast<void*>(fpsLabel) == label;
}

// Labels de Mega Hack ya detectados, para refrescarlos aunque MH no los reescriba.
// (sin destructor a propósito, para no fallar al cerrar el juego)
auto& tracked = *new std::vector<WeakRef<CCLabelBMFont>>();

void track(CCLabelBMFont* label) {
    for (auto& ref : tracked) {
        auto locked = ref.lock();
        if (static_cast<CCLabelBMFont*>(locked) == label) return;
    }
    // Solo labels que ya tienen dueño (evita guardar objetos a medio crear).
    if (label->retainCount() > 0 && label->getParent() && tracked.size() < 16) {
        tracked.emplace_back(label);
    }
}

// Devuelve true si hay que usar `out` en lugar del texto original.
bool replaceText(CCLabelBMFont* label, char const* str, std::string& out) {
    if (cfg.mode == Vanilla && isVanillaLabel(label)) {
        out = fakeVanillaText(str);
        return true;
    }
    if (cfg.mode == MegaHack && fakeMegaHackText(str, out)) {
        track(label);
        return true;
    }
    return false;
}

void refreshTracked() {
    // copia: setString vuelve a pasar por el hook y puede tocar la lista
    auto copy = tracked;
    for (auto& ref : copy) {
        auto locked = ref.lock();
        CCLabelBMFont* label = locked;
        if (!label || !label->getParent()) continue;
        std::string text = label->getString();
        label->setString(text.c_str());
    }
    std::erase_if(tracked, [](auto& ref) {
        auto locked = ref.lock();
        CCLabelBMFont* label = locked;
        return !label || !label->getParent();
    });
}

class LarpPopup : public geode::Popup {
    TextInput* m_fps = nullptr;
    TextInput* m_min = nullptr;
    TextInput* m_max = nullptr;
    CCMenuItemSpriteExtra* m_modes[3] = {};

    static ButtonSprite* modeSprite(int mode, bool selected) {
        static char const* names[] = {"Apagado", "Vanilla", "Mega Hack"};
        auto spr = ButtonSprite::create(
            names[mode], "bigFont.fnt",
            selected ? "GJ_button_01.png" : "GJ_button_04.png", .8f
        );
        spr->setScale(.6f);
        return spr;
    }

    void selectMode(int mode) {
        cfg.mode = mode;
        for (int i = 0; i < 3; i++) {
            m_modes[i]->setNormalImage(modeSprite(i, i == mode));
        }
        saveConfig();
    }

    TextInput* addRow(char const* title, int value, float y) {
        auto label = CCLabelBMFont::create(title, "goldFont.fnt");
        label->setScale(.6f);
        label->setPosition({80.f, y});
        m_mainLayer->addChild(label);

        auto input = TextInput::create(110.f, "0");
        input->setCommonFilter(CommonFilter::Uint);
        input->setMaxCharCount(6);
        input->setString(fmt::format("{}", value));
        input->setPosition({210.f, y});
        m_mainLayer->addChild(input);
        return input;
    }

    bool init() {
        if (!Popup::init(320.f, 250.f)) return false;
        this->setTitle("FPS Larp");

        m_fps = addRow("FPS", cfg.fps, 195.f);
        m_min = addRow("Minimo", cfg.min, 158.f);
        m_max = addRow("Maximo", cfg.max, 121.f);

        float xs[] = {60.f, 155.f, 255.f};
        for (int i = 0; i < 3; i++) {
            m_modes[i] = CCMenuItemExt::createSpriteExtra(
                modeSprite(i, i == cfg.mode),
                [this, i](auto) { this->selectMode(i); }
            );
            m_modes[i]->setPosition({xs[i], 75.f});
            m_buttonMenu->addChild(m_modes[i]);
        }

        auto save = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("Guardar"),
            [this](auto) { this->apply(); }
        );
        save->setPosition({160.f, 30.f});
        m_buttonMenu->addChild(save);
        return true;
    }

    void apply() {
        auto read = [](TextInput* input, int fallback) {
            std::string text = input->getString();
            return numFromString<int>(text).unwrapOr(fallback);
        };
        cfg.fps = read(m_fps, cfg.fps);
        cfg.min = read(m_min, cfg.min);
        cfg.max = read(m_max, cfg.max);
        if (cfg.min > cfg.max) std::swap(cfg.min, cfg.max);
        cfg.fps = std::clamp(cfg.fps, cfg.min, cfg.max);
        current = cfg.fps;
        saveConfig();
        this->onClose(nullptr);
    }

public:
    static LarpPopup* create() {
        auto ret = new LarpPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

} // namespace larp

$on_mod(Loaded) {
    auto mod = Mod::get();
    larp::cfg.mode = mod->getSavedValue<int>("mode", larp::Off);
    larp::cfg.fps = mod->getSavedValue<int>("fps", 3500);
    larp::cfg.min = mod->getSavedValue<int>("min", 3450);
    larp::cfg.max = mod->getSavedValue<int>("max", 3550);
    larp::current = larp::cfg.fps;
}

// Un solo setString por clase: con dos en la misma, Geode no puede
// resolver las variantes y la compilación falla.
class $modify(LarpBMFont, CCLabelBMFont) {
    void setString(char const* str) {
        std::string fake;
        if (larp::replaceText(this, str, fake)) CCLabelBMFont::setString(fake.c_str());
        else CCLabelBMFont::setString(str);
    }
};

class $modify(LarpBMFontUpdate, CCLabelBMFont) {
    void setString(char const* str, bool update) {
        std::string fake;
        if (larp::replaceText(this, str, fake)) CCLabelBMFont::setString(fake.c_str(), update);
        else CCLabelBMFont::setString(str, update);
    }
};

class $modify(CCLabelAtlas) {
    void setString(char const* str) {
        if (larp::cfg.mode == larp::Vanilla && larp::isVanillaLabel(this)) {
            auto fake = larp::fakeVanillaText(str);
            CCLabelAtlas::setString(fake.c_str());
        }
        else {
            CCLabelAtlas::setString(str);
        }
    }
};

class $modify(CCScheduler) {
    void update(float dt) {
        CCScheduler::update(dt);
        if (larp::cfg.mode != larp::Off && larp::stepValue() && larp::cfg.mode == larp::MegaHack) {
            larp::refreshTracked();
        }
    }
};

class $modify(LarpPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto menu = this->getChildByID("right-button-menu");
        if (!menu) {
            auto win = CCDirector::get()->getWinSize();
            auto own = CCMenu::create();
            own->setPosition({win.width - 30.f, win.height / 2});
            this->addChild(own, 10);
            menu = own;
        }

        // mismo tamaño que los demás botones de la columna
        float size = 36.f;
        if (auto first = menu->getChildByType<CCMenuItemSpriteExtra>(0)) {
            size = first->getScaledContentSize().width;
        }

        auto sprite = CCSprite::create("kiwi.png"_spr);
        if (!sprite) return;
        sprite->setScale(size / sprite->getContentSize().width);
        auto button = CCMenuItemExt::createSpriteExtra(sprite, [](auto) {
            larp::LarpPopup::create()->show();
        });
        button->setID("larp-button"_spr);
        menu->addChild(button);
        menu->updateLayout();
    }
};

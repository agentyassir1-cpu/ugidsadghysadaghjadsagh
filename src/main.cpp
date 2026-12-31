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
    int size = 100; // tamaño del contador vanilla, en %
} cfg;

int current = 3500;

void saveConfig() {
    auto mod = Mod::get();
    mod->setSavedValue<int>("mode", cfg.mode);
    mod->setSavedValue<int>("fps", cfg.fps);
    mod->setSavedValue<int>("min", cfg.min);
    mod->setSavedValue<int>("max", cfg.max);
    mod->setSavedValue<int>("size", cfg.size);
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

// Cambia el número pegado a "FPS" ("240 FPS", "FPS: 240") aunque el label
// tenga más líneas o más texto. El resto se queda igual.
bool fakeMegaHackText(char const* str, std::string& out) {
    if (!str || !std::strstr(str, "FPS")) return false;
    std::string s = str;
    auto isNum = [&](size_t i) { return isDigit(s[i]) || s[i] == '.' || s[i] == ','; };
    bool changed = false;

    size_t pos = s.find("FPS");
    while (pos != std::string::npos) {
        size_t next = pos + 3;
        // número antes de "FPS"
        size_t end = pos;
        while (end > 0 && s[end - 1] == ' ') end--;
        size_t start = end;
        while (start > 0 && isNum(start - 1)) start--;

        // si no, número después de "FPS:"
        if (start == end) {
            start = pos + 3;
            while (start < s.size() && (s[start] == ' ' || s[start] == ':')) start++;
            end = start;
            while (end < s.size() && isNum(end)) end++;
        }
        if (start != end && isDigit(s[start])) {
            auto value = formatLike(current, s.substr(start, end - start));
            if (start < pos) next = next + value.size() - (end - start);
            s.replace(start, end - start, value);
            changed = true;
        }
        pos = s.find("FPS", next);
    }
    if (changed) out = s;
    return changed;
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

// Busca labels con "FPS" que ya estaban en pantalla (Mega Hack puede reescribir
// el texto solo cuando cambia, así que no basta con esperar a setString).
void scan(CCNode* node, int depth, std::vector<std::string>* report) {
    if (!node || depth > 10 || !node->isVisible()) return;

    if (auto label = typeinfo_cast<CCLabelBMFont*>(node)) {
        std::string text = label->getString();
        std::string fake;
        if (text.find("FPS") != std::string::npos) {
            if (report) {
                if (report->size() < 8) report->push_back("BMFont: " + text);
            }
            else if (fakeMegaHackText(text.c_str(), fake)) {
                track(label);
                label->setString(fake.c_str());
            }
        }
        return;
    }
    if (auto label = typeinfo_cast<CCLabelTTF*>(node)) {
        std::string text = label->getString();
        std::string fake;
        if (text.find("FPS") != std::string::npos) {
            if (report) {
                if (report->size() < 8) report->push_back("TTF: " + text);
            }
            else if (fakeMegaHackText(text.c_str(), fake)) {
                label->setString(fake.c_str());
            }
        }
        return;
    }

    auto children = node->getChildren();
    // las capas con cientos de objetos del nivel no tienen labels de FPS
    if (!children || children->count() > 300) return;
    for (unsigned int i = 0; i < children->count(); i++) {
        scan(static_cast<CCNode*>(children->objectAtIndex(i)), depth + 1, report);
    }
}

void scanAll(std::vector<std::string>* report = nullptr) {
    auto director = CCDirector::get();
    scan(director->getRunningScene(), 0, report);
    scan(director->getNotificationNode(), 0, report);
}

void applyVanillaSize() {
    static CCNode* last = nullptr;
    static float base = 1.f;
    static bool scaled = false;

    CCNode* label = CCDirector::get()->m_pFPSLabel;
    if (!label) return;
    if (label != last) {
        last = label;
        base = label->getScale();
        scaled = false;
    }
    if (cfg.mode == Vanilla) {
        label->setScale(base * cfg.size / 100.f);
        scaled = true;
    }
    else if (scaled) {
        label->setScale(base);
        scaled = false;
    }
}

class LarpPopup : public geode::Popup {
    TextInput* m_fps = nullptr;
    TextInput* m_min = nullptr;
    TextInput* m_max = nullptr;
    TextInput* m_size = nullptr;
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
        label->setScale(.5f);
        label->setPosition({85.f, y});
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
        if (!Popup::init(320.f, 280.f)) return false;
        this->setTitle("FPS Larp");

        m_fps = addRow("FPS", cfg.fps, 222.f);
        m_min = addRow("Minimo", cfg.min, 190.f);
        m_max = addRow("Maximo", cfg.max, 158.f);
        m_size = addRow("Tam. vanilla %", cfg.size, 126.f);

        float xs[] = {60.f, 155.f, 255.f};
        for (int i = 0; i < 3; i++) {
            m_modes[i] = CCMenuItemExt::createSpriteExtra(
                modeSprite(i, i == cfg.mode),
                [this, i](auto) { this->selectMode(i); }
            );
            m_modes[i]->setPosition({xs[i], 84.f});
            m_buttonMenu->addChild(m_modes[i]);
        }

        auto save = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("Guardar"),
            [this](auto) { this->apply(); }
        );
        save->setPosition({90.f, 34.f});
        m_buttonMenu->addChild(save);

        auto checkSprite = ButtonSprite::create("Diagnostico");
        checkSprite->setScale(.7f);
        auto check = CCMenuItemExt::createSpriteExtra(checkSprite, [](auto) {
            std::vector<std::string> found;
            scanAll(&found);
            std::string text = found.empty() ? "No hay labels con FPS en pantalla." : "";
            for (auto& line : found) text += line + "\n";
            FLAlertLayer::create("Labels", text, "OK")->show();
        });
        check->setPosition({225.f, 34.f});
        m_buttonMenu->addChild(check);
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
        cfg.size = std::clamp(read(m_size, cfg.size), 20, 500);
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
    larp::cfg.size = mod->getSavedValue<int>("size", 100);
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
        bool changed = larp::cfg.mode != larp::Off && larp::stepValue();
        larp::applyVanillaSize();
        if (larp::cfg.mode == larp::MegaHack) {
            if (changed) larp::scanAll();
            // cada frame, por si Mega Hack vuelve a poner el valor real
            larp::refreshTracked();
        }
    }
};

class $modify(LarpPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        // menú propio debajo de la columna derecha, para no chocar con otros mods
        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setPosition({win.width - 36.f, win.height * 0.43f});
        this->addChild(menu, 10);
        float size = 26.f;

        auto sprite = CCSprite::create("kiwi.png"_spr);
        if (!sprite) return;
        sprite->setScale(size / sprite->getContentSize().width);

        auto button = CCMenuItemExt::createSpriteExtra(sprite, [](auto) {
            larp::LarpPopup::create()->show();
        });
        button->setID("larp-button"_spr);
        menu->addChild(button);
    }
};

#include "core/Localization.h"

#include "utils/Logger.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>

namespace fs = std::filesystem;

namespace Phyxel::Core {

Localization& Localization::instance() {
    static Localization inst;
    return inst;
}

bool Localization::isKeyRef(const std::string& s, std::string* key) {
    if (s.size() < 2 || s[0] != '@' || s[1] == '@') return false;
    for (size_t i = 1; i < s.size(); ++i) {
        const char c = s[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    if (key) *key = s.substr(1);
    return true;
}

std::string Localization::pseudoExpand(const std::string& text) {
    std::string out;
    size_t start = 0;
    while (true) {
        const size_t nl = text.find('\n', start);
        const std::string line = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        const size_t target = static_cast<size_t>(std::ceil(static_cast<double>(line.size()) * 1.35));
        out += "[" + line + std::string(target > line.size() ? target - line.size() : 0, '~') + "]";
        if (nl == std::string::npos) break;
        out += "\n";
        start = nl + 1;
    }
    return out;
}

std::vector<std::string> Localization::readCatalogs(const std::string& dir, Catalogs& into) {
    std::vector<std::string> warnings;
    if (dir.empty()) return warnings;
    std::error_code ec;
    const fs::path root = fs::path(dir) / "locale";
    if (!fs::is_directory(root, ec)) return warnings;
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(root, ec))
        if (e.is_regular_file(ec) && e.path().extension() == ".json") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        const std::string id = f.stem().string();
        nlohmann::json j;
        try {
            std::ifstream in(f);
            j = nlohmann::json::parse(in);
        } catch (const std::exception& e) {
            warnings.push_back("locale catalog " + f.string() + " is not valid JSON: " + e.what());
            continue;
        }
        if (!j.is_object()) {
            warnings.push_back("locale catalog " + f.string() + " must be a JSON object");
            continue;
        }
        Catalog& c = into[id];
        if (j.contains("name") && j["name"].is_string()) c.name = j["name"].get<std::string>();
        if (j.contains("fallback") && j["fallback"].is_string()) c.fallback = j["fallback"].get<std::string>();
        const nlohmann::json& strings = (j.contains("strings") && j["strings"].is_object()) ? j["strings"] : j;
        int bad = 0;
        for (auto it = strings.begin(); it != strings.end(); ++it) {
            if (&strings == &j && (it.key() == "name" || it.key() == "fallback")) continue;
            if (!it.value().is_string()) { ++bad; continue; }
            c.strings[it.key()] = it.value().get<std::string>();
        }
        if (bad) warnings.push_back("locale catalog " + f.string() + ": " + std::to_string(bad) +
                                    " value(s) are not strings and were skipped");
    }
    return warnings;
}

const std::string* Localization::lookup(const Catalogs& cats, const std::string& locale, const std::string& fallback,
                                        const std::string& defaultLocale, const std::string& key) {
    std::vector<std::string> chain;
    auto push = [&](const std::string& id) {
        if (!id.empty() && std::find(chain.begin(), chain.end(), id) == chain.end()) chain.push_back(id);
    };
    push(locale);
    // A catalog may name its own fallback ("pt-BR" -> "pt"); follow those links (bounded by the chain check).
    for (size_t i = 0; i < chain.size() && i < 8; ++i) {
        auto it = cats.find(chain[i]);
        if (it != cats.end()) push(it->second.fallback);
    }
    push(fallback);
    push(defaultLocale);
    for (const auto& id : chain) {
        auto it = cats.find(id);
        if (it == cats.end()) continue;
        auto s = it->second.strings.find(key);
        if (s != it->second.strings.end()) return &s->second;
    }
    return nullptr;
}

std::vector<std::string> Localization::configure(const nlohmann::json& block, const std::string& engineResDir,
                                                 const std::string& projectResDir) {
    Catalogs cats;
    std::vector<std::string> warnings = readCatalogs(engineResDir, cats);
    // Project catalogs override engine ones key by key (same locale id).
    Catalogs proj;
    for (auto& w : readCatalogs(projectResDir, proj)) warnings.push_back(std::move(w));
    for (auto& [id, c] : proj) {
        Catalog& into = cats[id];
        if (!c.name.empty()) into.name = c.name;
        if (!c.fallback.empty()) into.fallback = c.fallback;
        for (auto& [k, v] : c.strings) into.strings[k] = v;
    }

    std::string def = "en", fb, chosen;
    if (block.is_object()) {
        def = block.value("default", def);
        fb = block.value("fallback", std::string());
        chosen = block.value("locale", std::string());
    }
    if (fb.empty()) fb = def;
    auto exists = [&](const std::string& id) { return id == kPseudoLocale || cats.count(id) > 0; };
    if (!cats.empty() && !exists(def)) warnings.push_back("localization.default '" + def + "' has no catalog");
    if (!cats.empty() && !exists(fb)) warnings.push_back("localization.fallback '" + fb + "' has no catalog");
    if (!chosen.empty() && !exists(chosen))
        warnings.push_back("localization.locale '" + chosen + "' has no catalog; using '" + def + "'");

    std::lock_guard<std::mutex> lock(mutex_);
    // Decide the locale BEFORE the catalogs move into the member (exists() reads `cats`).
    const bool keepRuntime = runtimeChosen_ && exists(locale_);
    const bool chosenOk = !chosen.empty() && exists(chosen);
    catalogs_ = std::move(cats);
    default_ = def;
    fallback_ = fb;
    if (!keepRuntime) {
        locale_ = chosenOk ? chosen : def;
        runtimeChosen_ = false;
    }
    configured_ = true;
    projectResDir_ = projectResDir;
    missing_.clear();
    ++generation_;
    LOG_INFO("Localization", "{} locale catalog(s); locale '{}' (default '{}', fallback '{}')", catalogs_.size(),
             locale_, default_, fallback_);
    for (const auto& w : warnings) LOG_WARN("Localization", "{}", w);
    return warnings;
}

std::string Localization::projectResourcesDir() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return projectResDir_;
}

bool Localization::configured() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return configured_;
}

bool Localization::setLocale(const std::string& id, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (id != kPseudoLocale && !catalogs_.count(id)) {
        if (error) {
            std::string ids;
            for (const auto& [k, c] : catalogs_) ids += (ids.empty() ? "" : ", ") + k;
            *error = "no catalog for locale '" + id + "' (have: " + (ids.empty() ? "none" : ids) + ", pseudo)";
        }
        return false;
    }
    if (locale_ != id) {
        locale_ = id;
        missing_.clear();
        ++generation_;
    }
    runtimeChosen_ = true;
    LOG_INFO("Localization", "locale set to '{}'", id);
    return true;
}

std::string Localization::locale() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return locale_;
}

static bool isKeyChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
           c == '-';
}

std::string Localization::resolve(const std::string& s) const {
    const size_t first = s.find('@');
    if (first == std::string::npos) return s;
    std::lock_guard<std::mutex> lock(mutex_);
    const bool pseudo = locale_ == kPseudoLocale;
    const std::string& loc = pseudo ? fallback_ : locale_;
    // The whole string is one key: always resolved; a key no catalog has stays visible and is reported.
    std::string key;
    if (first == 0 && isKeyRef(s, &key)) {
        const std::string* t = lookup(catalogs_, loc, fallback_, default_, key);
        if (!t) {
            missing_.insert(key);
            return s;
        }
        return pseudo ? pseudoExpand(*t) : *t;
    }
    // Inline: "@@" is a literal '@'; "@a.b" inside other text (a name a provider concatenated: "Talk to @npc.bob")
    // is replaced only when a catalog has it, so an ordinary '@' in prose is left alone.
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] != '@') { out += s[i++]; continue; }
        if (i + 1 < s.size() && s[i + 1] == '@') { out += '@'; i += 2; continue; }
        size_t j = i + 1;
        while (j < s.size() && isKeyChar(s[j])) ++j;
        while (j > i + 1 && (s[j - 1] == '.' || s[j - 1] == '-')) --j;  // sentence punctuation after a key
        const std::string k = s.substr(i + 1, j - i - 1);
        const std::string* t = (k.find('.') != std::string::npos) ? lookup(catalogs_, loc, fallback_, default_, k)
                                                                 : nullptr;
        if (t) {
            out += pseudo ? pseudoExpand(*t) : *t;
            i = j;
        } else {
            out += '@';
            ++i;
        }
    }
    return out;
}

bool Localization::has(const std::string& key, const std::string& locale) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string& l = locale.empty() ? locale_ : locale;
    return lookup(catalogs_, l == kPseudoLocale ? fallback_ : l, fallback_, default_, key) != nullptr;
}

uint64_t Localization::generation() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return generation_;
}

nlohmann::json Localization::describe() const {
    std::lock_guard<std::mutex> lock(mutex_);
    nlohmann::json locales = nlohmann::json::array();
    const auto defIt = catalogs_.find(default_);
    for (const auto& [id, c] : catalogs_) {
        nlohmann::json missingVsDefault = nlohmann::json::array();
        if (defIt != catalogs_.end() && id != default_)
            for (const auto& [k, v] : defIt->second.strings)
                if (!c.strings.count(k)) missingVsDefault.push_back(k);
        locales.push_back({{"id", id}, {"name", c.name}, {"fallback", c.fallback}, {"keys", c.strings.size()},
                           {"missing_vs_default", missingVsDefault}});
    }
    locales.push_back({{"id", kPseudoLocale}, {"name", "Pseudo (135% expansion)"}, {"builtin", true}});
    return {{"success", true},
            {"locale", locale_},
            {"default", default_},
            {"fallback", fallback_},
            {"configured", configured_},
            {"locales", locales},
            {"missing_at_runtime", std::vector<std::string>(missing_.begin(), missing_.end())},
            {"note", "player-visible strings written \"@key\" resolve through the current locale -> its fallback -> "
                     "the game's fallback -> default; \"@@x\" is a literal @x. Catalogs: <project>/resources/locale/<id>"
                     ".json. POST {\"locale\": id} switches; \"pseudo\" pads every catalog string to 135%."}};
}

nlohmann::json Localization::handleCommand(const nlohmann::json& params) {
    if (params.is_object() && params.contains("locale")) {
        std::string err;
        const std::string id = params.value("locale", std::string());
        if (!setLocale(id, &err)) return {{"success", false}, {"error", err}};
    }
    return describe();
}

std::vector<std::string> Localization::auditDefinition(const nlohmann::json& definition,
                                                       const std::string& engineResDir,
                                                       const std::string& projectResDir) {
    std::vector<std::string> out;
    std::set<std::string> keys;
    std::function<void(const nlohmann::json&)> walk = [&](const nlohmann::json& n) {
        if (n.is_string()) {
            std::string k;
            if (isKeyRef(n.get<std::string>(), &k)) keys.insert(k);
        } else if (n.is_object()) {
            for (auto it = n.begin(); it != n.end(); ++it) walk(it.value());
        } else if (n.is_array()) {
            for (const auto& v : n) walk(v);
        }
    };
    walk(definition);
    const bool hasBlock = definition.contains("localization");
    if (keys.empty() && !hasBlock) return out;

    Catalogs cats;
    for (auto& w : readCatalogs(engineResDir, cats)) out.push_back("localization: " + w);
    Catalogs proj;
    for (auto& w : readCatalogs(projectResDir, proj)) out.push_back("localization: " + w);
    for (auto& [id, c] : proj) {
        Catalog& into = cats[id];
        if (!c.fallback.empty()) into.fallback = c.fallback;
        for (auto& [k, v] : c.strings) into.strings[k] = v;
    }
    const nlohmann::json block = hasBlock ? definition["localization"] : nlohmann::json::object();
    const std::string def = block.is_object() ? block.value("default", std::string("en")) : "en";
    std::string fb = block.is_object() ? block.value("fallback", std::string()) : "";
    if (fb.empty()) fb = def;
    if (cats.empty()) {
        out.push_back("localization: the definition uses " + std::to_string(keys.size()) +
                      " \"@key\" string(s) but no catalog exists (expected <project>/resources/locale/" + def +
                      ".json)");
        return out;
    }
    if (!cats.count(def)) out.push_back("localization: default locale '" + def + "' has no catalog");
    std::vector<std::string> unknown;
    for (const auto& k : keys)
        if (!lookup(cats, def, fb, def, k)) unknown.push_back(k);
    if (!unknown.empty()) {
        std::string list;
        for (size_t i = 0; i < unknown.size() && i < 12; ++i) list += (i ? ", " : "") + unknown[i];
        out.push_back("localization: " + std::to_string(unknown.size()) + " \"@key\" string(s) resolve in no catalog " +
                      "(they would show as the raw key): " + list + (unknown.size() > 12 ? ", ..." : ""));
    }
    for (const auto& [id, c] : cats) {
        if (id == def) continue;
        int missing = 0;
        for (const auto& k : keys)
            if (!c.strings.count(k)) ++missing;
        if (missing)
            out.push_back("localization: locale '" + id + "' lacks " + std::to_string(missing) + " of the " +
                          std::to_string(keys.size()) + " key(s) the definition uses (they fall back)");
    }
    return out;
}

void Localization::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    catalogs_.clear();
    default_ = fallback_ = locale_ = "en";
    runtimeChosen_ = configured_ = false;
    missing_.clear();
    ++generation_;
}

}  // namespace Phyxel::Core

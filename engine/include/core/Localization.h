#pragma once
// Project localization (docs/Localization.md). One catalog contract shared by the editor and packaged games:
//
//   <engine>/resources/locale/<id>.json and <project>/resources/locale/<id>.json
//       {"name": "Deutsch", "fallback": "en", "strings": {"menu.new_game": "Neues Spiel", ...}}
//       (a flat {"key": "text"} object is accepted too; project keys override engine keys per locale)
//   game.json  "localization": {"default": "en", "fallback": "en", "locale": "de"}   (all optional)
//
// Any player-visible string written as "@<key>" (key = letters, digits, '.', '_', '-') is looked up when it reaches
// a widget: the current locale, then that catalog's "fallback", then the game's fallback, then its default. A key
// no catalog has renders as the raw "@key" (so it is visible) and is reported by GET /api/localization. "@@text"
// is a literal "@text". The built-in locale "pseudo" shows every catalog string bracketed and padded to 135 % of
// its length, so a layout can be checked against long translations through the real UI.
#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace Phyxel::Core {

class Localization {
public:
    static Localization& instance();

    static constexpr const char* kPseudoLocale = "pseudo";

    /// "@key" -> true (and the key). "@@x" and ordinary text -> false.
    static bool isKeyRef(const std::string& s, std::string* key = nullptr);
    /// The pseudo-locale transform: "[" + text + "~" padding to 135 % of the text's length + "]", per line.
    static std::string pseudoExpand(const std::string& text);

    /// Read every catalog under <engineResDir>/locale then <projectResDir>/locale and apply a game.json
    /// "localization" block (may be null/empty). Keeps a locale chosen at runtime when it still exists. Returns
    /// warnings (unreadable catalog, unknown default/fallback/locale).
    std::vector<std::string> configure(const nlohmann::json& block, const std::string& engineResDir,
                                       const std::string& projectResDir);
    bool configured() const;
    /// The project resources dir the last configure() read (a project switch reconfigures).
    std::string projectResourcesDir() const;

    /// Switch the locale ("pseudo" always exists). False + reason when no catalog has that id.
    bool setLocale(const std::string& id, std::string* error = nullptr);
    std::string locale() const;

    /// "@key" -> the text for the current locale (see the header comment); "@@x" -> "@x"; anything else unchanged.
    std::string resolve(const std::string& s) const;
    /// True when `key` resolves in `locale` through its fallback chain (not counting the raw-key last resort).
    bool has(const std::string& key, const std::string& locale = "") const;

    /// Bumped on every configure / setLocale: widgets that resolved static text re-resolve when it changes.
    uint64_t generation() const;

    /// GET /api/localization: locale, default, fallback, every locale with its key count and the keys the default
    /// has that it lacks, and the "@key" references seen at runtime that resolved nowhere.
    nlohmann::json describe() const;
    /// The shared handler for both hosts' "localization" command: {} -> describe(); {"locale": id} -> set + describe.
    nlohmann::json handleCommand(const nlohmann::json& params);

    /// validate_game_definition: every "@key" string in the definition that the default locale (with fallbacks)
    /// does not have, and each non-default locale's coverage of those keys. Uses catalogs read fresh from disk,
    /// so it does not disturb the running game's locale.
    static std::vector<std::string> auditDefinition(const nlohmann::json& definition, const std::string& engineResDir,
                                                    const std::string& projectResDir);

    /// Test hook: drop everything (locale back to "en", no catalogs).
    void reset();

private:
    struct Catalog {
        std::string name;
        std::string fallback;
        std::map<std::string, std::string> strings;
    };
    using Catalogs = std::map<std::string, Catalog>;

    static std::vector<std::string> readCatalogs(const std::string& dir, Catalogs& into);
    static const std::string* lookup(const Catalogs& cats, const std::string& locale, const std::string& fallback,
                                     const std::string& defaultLocale, const std::string& key);

    mutable std::mutex mutex_;
    Catalogs catalogs_;
    std::string default_ = "en";
    std::string fallback_ = "en";
    std::string locale_ = "en";
    bool runtimeChosen_ = false;
    bool configured_ = false;
    std::string projectResDir_;
    uint64_t generation_ = 1;
    mutable std::set<std::string> missing_;
};

/// Shorthand used at every point where player-visible text enters a widget.
inline std::string loc(const std::string& s) { return Localization::instance().resolve(s); }

}  // namespace Phyxel::Core

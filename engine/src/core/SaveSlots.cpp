#include "core/SaveSlots.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace Phyxel {
namespace Core {
namespace SaveSlots {

bool validName(const std::string& slot) {
    if (slot.empty() || slot.size() > 64) return false;
    for (char c : slot)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return false;
    return true;
}

std::string directory(const std::string& projectDir) {
    return (fs::path(projectDir.empty() ? std::string(".") : projectDir) / "saves").string();
}

static fs::path fileFor(const std::string& projectDir, const std::string& slot) {
    return fs::path(directory(projectDir)) / (slot + ".json");
}

bool write(const std::string& projectDir, const std::string& slot, const nlohmann::json& meta,
           const nlohmann::json& profile, std::string* error) {
    if (!validName(slot)) {
        if (error) *error = "slot names are 1-64 characters of letters, digits, '_' or '-'";
        return false;
    }
    std::error_code ec;
    fs::create_directories(directory(projectDir), ec);
    nlohmann::json m = meta.is_object() ? meta : nlohmann::json::object();
    m["slot"] = slot;
    const nlohmann::json doc = {{"meta", m}, {"profile", profile}};
    // Write beside, then replace: a crash mid-write never leaves a half slot.
    const fs::path dst = fileFor(projectDir, slot);
    const fs::path tmp = dst.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (error) *error = "cannot write " + tmp.string();
            return false;
        }
        f << doc.dump(1);
        if (!f) {
            if (error) *error = "write failed: " + tmp.string();
            return false;
        }
    }
    fs::rename(tmp, dst, ec);
    if (ec) {
        fs::remove(dst, ec);
        fs::rename(tmp, dst, ec);
    }
    if (ec) {
        if (error) *error = "cannot replace " + dst.string() + ": " + ec.message();
        return false;
    }
    return true;
}

std::optional<nlohmann::json> read(const std::string& projectDir, const std::string& slot) {
    if (!validName(slot)) return std::nullopt;
    std::ifstream f(fileFor(projectDir, slot), std::ios::binary);
    if (!f) return std::nullopt;
    auto j = nlohmann::json::parse(f, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("profile")) return std::nullopt;
    if (!j.contains("meta") || !j["meta"].is_object()) j["meta"] = nlohmann::json::object();
    j["meta"]["slot"] = slot;
    return j;
}

std::vector<nlohmann::json> list(const std::string& projectDir) {
    std::vector<nlohmann::json> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(directory(projectDir), ec)) {
        if (!e.is_regular_file() || e.path().extension() != ".json") continue;
        const std::string slot = e.path().stem().string();
        if (auto j = read(projectDir, slot)) out.push_back((*j)["meta"]);
    }
    std::sort(out.begin(), out.end(), [](const nlohmann::json& a, const nlohmann::json& b) {
        const std::string ta = a.value("saved_at", std::string()), tb = b.value("saved_at", std::string());
        if (ta != tb) return ta > tb;
        return a.value("slot", std::string()) < b.value("slot", std::string());
    });
    return out;
}

bool remove(const std::string& projectDir, const std::string& slot) {
    if (!validName(slot)) return false;
    std::error_code ec;
    return fs::remove(fileFor(projectDir, slot), ec) && !ec;
}

std::string formatPlaytime(double seconds) {
    const long total = seconds > 0 ? static_cast<long>(seconds) : 0;
    char buf[32];
    if (total >= 3600)
        std::snprintf(buf, sizeof(buf), "%ld:%02ld:%02ld", total / 3600, (total / 60) % 60, total % 60);
    else
        std::snprintf(buf, sizeof(buf), "%ld:%02ld", total / 60, total % 60);
    return buf;
}

namespace { int g_selected = 0; }

void select(int index) { g_selected = index < 0 ? 0 : index; }
int selectedRaw() { return g_selected; }

int selected(const std::string& projectDir) {
    const int n = static_cast<int>(list(projectDir).size());
    return n == 0 ? 0 : std::min(g_selected, n - 1);
}

std::optional<std::string> token(const std::string& projectDir, const std::string& tok) {
    if (tok.rfind("save.", 0) != 0) return std::nullopt;
    const auto slots = list(projectDir);
    std::string rest = tok.substr(5);
    if (rest == "count") return std::to_string(slots.size());
    if (rest == "selected") return std::to_string(selected(projectDir));
    if (rest.rfind("selected.", 0) == 0) rest = std::to_string(selected(projectDir)) + rest.substr(8);
    const size_t dot = rest.find('.');
    if (dot == std::string::npos) return std::nullopt;
    const std::string idxS = rest.substr(0, dot), field = rest.substr(dot + 1);
    if (idxS.empty() || !std::all_of(idxS.begin(), idxS.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
        return std::nullopt;
    const size_t i = static_cast<size_t>(std::stoul(idxS));
    if (i >= slots.size()) return field == "exists" || field == "selected" ? std::string("0") : std::string();
    const auto& m = slots[i];
    if (field == "exists") return std::string("1");
    if (field == "selected") return static_cast<int>(i) == selected(projectDir) ? std::string("1") : std::string("0");
    if (field == "playtime") return formatPlaytime(m.value("playtime_s", 0.0));
    if (field == "playtime_s") return std::to_string(static_cast<long>(m.value("playtime_s", 0.0)));
    if (m.contains(field) && m[field].is_string()) return m[field].get<std::string>();
    return std::string();
}

std::string resolve(const std::string& projectDir, const std::string& slotOrIndexIn) {
    const std::string slotOrIndex =
        slotOrIndexIn == "selected" ? std::to_string(selected(projectDir)) : slotOrIndexIn;
    if (!slotOrIndex.empty() &&
        std::all_of(slotOrIndex.begin(), slotOrIndex.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        const auto slots = list(projectDir);
        const size_t i = static_cast<size_t>(std::stoul(slotOrIndex));
        if (i < slots.size()) return slots[i].value("slot", std::string());
    }
    return slotOrIndex;
}

std::string resolveForWrite(const std::string& projectDir, const std::string& slot) {
    auto fresh = [&] {
        for (int n = 1;; ++n) {
            const std::string name = "save_" + std::to_string(n);
            if (!read(projectDir, name)) return name;
        }
    };
    if (slot == "new") return fresh();
    if (slot == "selected") {
        const std::string s = resolve(projectDir, "selected");
        return (s.empty() || !read(projectDir, s)) ? fresh() : s;   // nothing selected yet: a new slot
    }
    return resolve(projectDir, slot);
}

void selectSlot(const std::string& projectDir, const std::string& slot) {
    const auto slots = list(projectDir);
    for (size_t i = 0; i < slots.size(); ++i)
        if (slots[i].value("slot", std::string()) == slot) { select(static_cast<int>(i)); return; }
}

}  // namespace SaveSlots
}  // namespace Core
}  // namespace Phyxel

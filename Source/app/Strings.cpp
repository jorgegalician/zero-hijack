#include "Text.h"

#include <unordered_map>

namespace zh {

namespace {
struct Entry { const char* key; const char* text; };

const Entry kEs[] = {
#include "strings/es.inc"
};
const Entry kEn[] = {
#include "strings/en.inc"
};

struct Table {
    const char* code;
    const char* nativeName;
    const Entry* entries;
    size_t count;
    std::unordered_map<std::string, const char*> map;
};

std::vector<Table>& tables() {
    static std::vector<Table> t = [] {
        std::vector<Table> v;
        // Order is the order of the selector after "like the system". Index values are saved in state.json (1 = Spanish,
        // 2 = English in the saved language choice), so new languages go at the end.
        v.push_back({"es", "Español", kEs, sizeof kEs / sizeof kEs[0], {}});
        v.push_back({"en", "English", kEn, sizeof kEn / sizeof kEn[0], {}});
        for (auto& tb : v)
            for (size_t i = 0; i < tb.count; ++i) tb.map.emplace(tb.entries[i].key, tb.entries[i].text);
        return v;
    }();
    return t;
}

int indexOfCode(const char* code) {
    auto& t = tables();
    for (size_t i = 0; i < t.size(); ++i)
        if (std::string(t[i].code) == code) return int(i);
    return -1;
}
}  // namespace

const Language* languages(int& count) {
    static std::vector<Language> list = [] {
        std::vector<Language> l;
        for (auto& t : tables()) l.push_back({t.code, t.nativeName});
        return l;
    }();
    count = int(list.size());
    return list.data();
}

std::atomic<int>& languageIndex() {
    static std::atomic<int> idx{indexOfCode("en")};
    return idx;
}

int systemLanguageIndex() {
    // The user's preferred languages in order, the first one we have wins.
    for (auto& lang : juce::StringArray::fromTokens(juce::SystemStats::getUserLanguage() + "," + juce::SystemStats::getDisplayLanguage(), ",", "")) {
        const auto code = lang.substring(0, 2).toLowerCase().toStdString();
        const int i = indexOfCode(code.c_str());
        if (i >= 0) return i;
    }
    return indexOfCode("en");
}

juce::String tr(const char* key) {
    auto& t = tables();
    const int cur = languageIndex().load();
    if (cur >= 0 && cur < int(t.size()))
        if (auto it = t[size_t(cur)].map.find(key); it != t[size_t(cur)].map.end()) return u8(it->second);
    const int en = indexOfCode("en");
    if (en >= 0)
        if (auto it = t[size_t(en)].map.find(key); it != t[size_t(en)].map.end()) return u8(it->second);
    return u8(key);   // a key with no text anywhere shows as itself: visible, not blank
}

}  // namespace zh

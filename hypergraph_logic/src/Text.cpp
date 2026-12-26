#include "Text.h"

#include <utility>
#include <vector>

namespace hypergraph_logic {

    namespace {
        Translator& translator() {
            static Translator current;
            return current;
        }
    }

    void setTranslator(Translator translator_function) {
        translator() = std::move(translator_function);
    }

    std::string text(const char* source, std::initializer_list<std::string> values) {
        const std::string pattern = translator() ? translator()(source) : std::string(source);
        const std::vector<std::string> args(values);
        // %1…%9, like QString::arg; anything else is copied as it is.
        std::string out;
        out.reserve(pattern.size());
        for (std::size_t i = 0; i < pattern.size(); ++i) {
            if (pattern[i] == '%' && i + 1 < pattern.size() && pattern[i + 1] >= '1' && pattern[i + 1] <= '9') {
                const std::size_t index = static_cast<std::size_t>(pattern[i + 1] - '1');
                if (index < args.size()) {
                    out += args[index];
                    ++i;
                    continue;
                }
            }
            out += pattern[i];
        }
        return out;
    }

    std::string shownName(const std::string& name, std::size_t max) {
        if (max == 0) max = 1;
        // A character starts at every byte that is not a UTF-8 continuation byte.
        auto starts = [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; };
        std::size_t characters = 0;
        std::size_t cut = name.size(); // byte where character number max-1 starts
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (!starts(name[i])) continue;
            if (characters == max - 1) cut = i;
            ++characters;
        }
        const bool too_long = characters > max;
        std::string out = too_long ? name.substr(0, cut) : name;
        for (char& c : out)
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (too_long) {
            while (!out.empty() && out.back() == ' ') out.pop_back(); // "Pozo …" reads as "Pozo…"
            out += "\xE2\x80\xA6"; // …
        }
        return out;
    }

} // namespace hypergraph_logic

#pragma once

#include "fs/gio_ptr.h"

#include <algorithm>
#include <cstddef>
#include <glib.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  inline std::string foldedDisplayText(const std::string& text) {
    // For non-NUL ASCII, casefolding is lowercasing and composition changes nothing.
    if (std::ranges::all_of(text, [](unsigned char c) { return c != 0 && c < 0x80; })) {
      std::string folded = text;
      for (auto& c : folded) {
        if (c >= 'A' && c <= 'Z') {
          c = static_cast<char>(c + ('a' - 'A'));
        }
      }
      return folded;
    }
    const GString valid(g_utf8_make_valid(text.c_str(), static_cast<gssize>(text.size())));
    const GString lower(g_utf8_casefold(valid.get(), -1));
    const GString normalized(g_utf8_normalize(lower.get(), -1, G_NORMALIZE_DEFAULT_COMPOSE));
    return normalized.get();
  }

  // A byte range of a display name.
  struct NameRange {
    std::size_t begin = 0;
    std::size_t end = 0;
    bool operator==(const NameRange&) const = default;
  };

  // Where `name` contains `foldedQuery` as the filter and the recursive search match it (foldedDisplayText of the name
  // contains the folded query): byte ranges of `name`, in order and apart. Each character is folded with the marks
  // that follow it, so a match covers whole characters; empty when nothing matches or the name is not UTF-8.
  inline std::vector<NameRange> matchedNameRanges(std::string_view name, std::string_view foldedQuery) {
    std::vector<NameRange> ranges;
    if (foldedQuery.empty() || name.empty()) {
      return ranges;
    }
    std::string folded;
    // The name's characters each folded byte came from.
    std::vector<NameRange> origin;
    if (std::ranges::all_of(name, [](unsigned char c) { return c != 0 && c < 0x80; })) {
      folded = foldedDisplayText(std::string(name));
      for (std::size_t i = 0; i < name.size(); ++i) {
        origin.push_back({i, i + 1});
      }
    } else {
      if (!g_utf8_validate(name.data(), static_cast<gssize>(name.size()), nullptr)) {
        return ranges;
      }
      const char* const start = name.data();
      const char* const end = start + name.size();
      for (const char* p = start; p < end;) {
        const char* const character = p;
        gunichar base = g_utf8_get_char(p);
        p = g_utf8_next_char(p);
        // A character runs on through its combining marks and through what composes with it: decomposed Hangul
        // (common in names made on macOS) folds to whole syllables, which one jamo alone never matches.
        for (gunichar joined = 0; p < end; p = g_utf8_next_char(p)) {
          const gunichar next = g_utf8_get_char(p);
          if (g_unichar_compose(base, next, &joined)) {
            base = joined;
          } else if (!g_unichar_ismark(next)) {
            break;
          }
        }
        const auto part = foldedDisplayText(std::string(character, p));
        folded += part;
        origin.insert(
            origin.end(), part.size(),
            {static_cast<std::size_t>(character - start), static_cast<std::size_t>(p - start)}
        );
      }
    }
    for (auto at = folded.find(foldedQuery); at != std::string::npos;
         at = folded.find(foldedQuery, at + foldedQuery.size())) {
      const NameRange range{origin[at].begin, origin[at + foldedQuery.size() - 1].end};
      if (!ranges.empty() && range.begin < ranges.back().end) {
        ranges.back().end = std::max(ranges.back().end, range.end);
      } else {
        ranges.push_back(range);
      }
    }
    return ranges;
  }

  // Pango markup of `name` with each range bold, and in `color` (#rrggbb) unless it is empty.
  inline std::string
  highlightedNameMarkup(std::string_view name, std::span<const NameRange> ranges, std::string_view color) {
    std::string markup;
    const auto append = [&markup](std::string_view part) {
      const GString escaped(g_markup_escape_text(part.data(), static_cast<gssize>(part.size())));
      markup += escaped.get();
    };
    std::size_t offset = 0;
    for (const auto& range : ranges) {
      append(name.substr(offset, range.begin - offset));
      markup +=
          color.empty() ? std::string("<b>") : R"(<span weight="bold" foreground=")" + std::string(color) + R"(">)";
      append(name.substr(range.begin, range.end - range.begin));
      markup += color.empty() ? "</b>" : "</span>";
      offset = range.end;
    }
    append(name.substr(offset));
    return markup;
  }
} // namespace luciole

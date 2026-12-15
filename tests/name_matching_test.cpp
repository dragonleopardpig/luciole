#include "fs/name_matching.h"
#include "test_check.h"

#include <print>
#include <stdexcept>

namespace {
  using luciole::NameRange;
  using Ranges = std::vector<NameRange>;

  Ranges ranges(std::string_view name, const std::string& query) {
    return luciole::matchedNameRanges(name, luciole::foldedDisplayText(query));
  }

  // Typing filters by a case-folded substring; every match in a name is marked, as HyprFM marks them.
  void testAsciiMatches() {
    TEST_CHECK(ranges("Report.txt", "rep") == (Ranges{{0, 3}}));
    TEST_CHECK(ranges("report-REPORT.md", "Report") == (Ranges{{0, 6}, {7, 13}}));
    TEST_CHECK(ranges("aaaa", "aa") == (Ranges{{0, 2}, {2, 4}}));
    TEST_CHECK(ranges("notes.txt", "zip").empty());
    TEST_CHECK(ranges("notes.txt", "").empty());
    TEST_CHECK(ranges("", "a").empty());
  }

  // Matches cover the name's own bytes: folding can lengthen a character, and a decomposed accent stays with its
  // letter.
  void testUnicodeMatches() {
    // "ß" folds to "ss"; the match is the two bytes of "ß".
    TEST_CHECK(ranges("Straße.txt", "STRASSE") == (Ranges{{0, 7}}));
    TEST_CHECK(ranges("Straße.txt", "ss") == (Ranges{{4, 6}}));
    // "Café" with a combining acute (NFD) matches a typed composed "é".
    TEST_CHECK(ranges("Cafe\xCC\x81.md", "caf\xC3\xA9") == (Ranges{{0, 6}}));
    TEST_CHECK(ranges("\xC3\x89t\xC3\xA9.ods", "\xC3\xA9") == (Ranges{{0, 2}, {3, 5}}));
    // Hangul written as separate jamo (NFD, as macOS names files) matches typed syllables, and the mark covers the
    // jamo of each syllable.
    TEST_CHECK(
        ranges(
            "\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB\xE1\x84\x80\xE1\x85\xB3\xE1\x86\xAF.txt", "\xED\x95\x9C\xEA\xB8\x80"
        )
        == (Ranges{{0, 18}})
    );
    // Not UTF-8: nothing is marked rather than a broken range.
    TEST_CHECK(ranges("bad\xFF", "bad").empty());
  }

  void testMarkup() {
    const Ranges matches{{0, 3}};
    TEST_CHECK(luciole::highlightedNameMarkup("a<b>&c", {}, {}) == "a&lt;b&gt;&amp;c");
    TEST_CHECK(
        luciole::highlightedNameMarkup("R&D.txt", matches, "#aabbcc")
        == "<span weight=\"bold\" foreground=\"#aabbcc\">R&amp;D</span>.txt"
    );
    TEST_CHECK(luciole::highlightedNameMarkup("R&D.txt", matches, {}) == "<b>R&amp;D</b>.txt");
  }
} // namespace

int main() {
  try {
    testAsciiMatches();
    testUnicodeMatches();
    testMarkup();
    std::println("name matching checks passed");
    return 0;
  } catch (const std::exception& error) {
    std::println(stderr, "name matching test: {}", error.what());
    return 1;
  }
}

#include "markdown/tex_markup.h"
#include "test_check.h"

#include <print>
#include <string>
#include <string_view>

// The formatted editor draws a formula the caret is not in as text: $x^2$ shows x with a raised 2. These are the
// formulas people write in notes, and what each shows.
namespace md = luciole::markdown;

namespace {
  bool shows(std::string_view tex, std::string_view text, std::string_view markup = {}) {
    const auto got = md::texText(tex);
    bool ok = got.text == text;
    if (!markup.empty()) {
      ok = ok && got.markup == markup;
    }
    if (!ok) {
      std::println(stderr, "{}\n  text:   {}\n  markup: {}\n  want:   {} {}", tex, got.text, got.markup, text, markup);
    }
    return ok;
  }

  // Thin space, as around = and +.
  constexpr std::string_view kThin = "\xE2\x80\x89";

  std::string spaced(std::string_view left, std::string_view sign, std::string_view right) {
    return std::string(left) + std::string(kThin) + std::string(sign) + std::string(kThin) + std::string(right);
  }

  void scripts() {
    TEST_CHECK(shows("x^2", "x2", "<i>x</i><sup>2</sup>"));
    TEST_CHECK(shows("y_1", "y1", "<i>y</i><sub>1</sub>"));
    // A script takes one letter or digit, or a whole group.
    TEST_CHECK(shows("x^ab", "xab", "<i>x</i><sup><i>a</i></sup><i>b</i>"));
    TEST_CHECK(shows("e^{i\\pi}", "eiπ", "<i>e</i><sup><i>i</i>π</sup>"));
    TEST_CHECK(shows("x_i^2", "xi2", "<i>x</i><sub><i>i</i></sub><sup>2</sup>"));
    TEST_CHECK(shows("10^{-3}", "10−3"));
  }

  void spacing() {
    TEST_CHECK(shows("x^2 + y_1", spaced("x2", "+", "y1")));
    TEST_CHECK(shows("a = b", spaced("a", "=", "b")));
    // A minus with nothing before it is a sign, without the spaces.
    TEST_CHECK(shows("-x", "−x"));
    TEST_CHECK(shows("a \\leq b", spaced("a", "≤", "b")));
    TEST_CHECK(shows("a < b", spaced("a", "<", "b"), "<i>a</i>\xE2\x80\x89&lt;\xE2\x80\x89<i>b</i>"));
    TEST_CHECK(shows("\\sin x", std::string("sin") + std::string(kThin) + "x"));
  }

  void fractionsAndRoots() {
    TEST_CHECK(shows("\\frac{1}{2}", "1⁄2"));
    TEST_CHECK(shows("\\frac{a+b}{c}", "(" + spaced("a", "+", "b") + ")⁄c"));
    TEST_CHECK(shows("\\frac12", "1⁄2"));
    TEST_CHECK(shows("\\sqrt{x}", "√x"));
    TEST_CHECK(shows("\\sqrt{x^2+1}", "√(" + spaced("x2", "+", "1") + ")"));
    TEST_CHECK(shows("\\sqrt[3]{x}", "3√x", "<sup>3</sup>√<i>x</i>"));
  }

  void symbols() {
    TEST_CHECK(shows("\\alpha\\beta\\Gamma", "αβΓ"));
    TEST_CHECK(shows("\\mathbb{R}^n", "ℝn"));
    TEST_CHECK(shows("\\text{if } x", "if x"));
    TEST_CHECK(shows("\\sum_{i=1}^{n} i", "∑" + spaced("i", "=", "1") + "ni"));
    TEST_CHECK(shows("\\int_0^\\infty", "∫0∞"));
    TEST_CHECK(shows("\\vec{v}", "v\xE2\x83\x97"));
    TEST_CHECK(shows("\\left( x \\right)", "(x)"));
    TEST_CHECK(shows("\\mathbf{F}", "F", "<b><i>F</i></b>"));
  }

  void unreadable() {
    // A command it does not know stays as written, and so does a stray brace.
    TEST_CHECK(shows("\\foo{x}", "\\foox"));
    TEST_CHECK(shows("a}", "a}"));
    TEST_CHECK(shows("\\", "\\"));
    TEST_CHECK(shows("{x", "x"));
    TEST_CHECK(shows("x^", "x"));
    TEST_CHECK(shows("", ""));
    // Markup in the formula is drawn, not read: < and & are escaped.
    TEST_CHECK(shows("a & b", "a b", "<i>a</i> <i>b</i>"));
    TEST_CHECK(shows(
        "<b>", spaced("", "<", "b") + std::string(kThin) + ">" + std::string(kThin),
        "\xE2\x80\x89&lt;\xE2\x80\x89<i>b</i>\xE2\x80\x89&gt;\xE2\x80\x89"
    ));
    // Deep nesting is kept, not followed into.
    std::string deep(200, '{');
    deep += 'x';
    const auto got = md::texText(deep);
    TEST_CHECK(got.text.contains('x'));
    // UTF-8 in a formula passes through whole.
    TEST_CHECK(shows("é + ü", spaced("é", "+", "ü")));
  }
} // namespace

int main() {
  scripts();
  spacing();
  fractionsAndRoots();
  symbols();
  unreadable();
  std::println("TeX formula checks passed");
}

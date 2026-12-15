#include "markdown/tex_markup.h"
#include "markdown/tex_tree.h"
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

namespace {
  // A formula's parts, written short: [row], 'text' (* after an operand), frac(over,under), atop for a binomial's,
  // sqrt(body,index), scripts(base,up,down), op(text), fenced(left body right), bar or under(body), and grid of so
  // many columns aligned so (cells; ...).
  std::string tree(const md::MathNode& node) {
    const auto all = [](const std::vector<md::MathNode>& nodes, std::string_view between) {
      std::string out;
      for (const auto& child : nodes) {
        out += (out.empty() ? "" : std::string(between)) + tree(child);
      }
      return out;
    };
    using Kind = md::MathNode::Kind;
    switch (node.kind) {
    case Kind::Row:
      return "[" + all(node.children, " ") + "]";
    case Kind::Text:
      return "'" + node.tex + "'" + (node.afterOperand ? "*" : "");
    case Kind::Fraction:
      return (node.rule ? "frac(" : "atop(") + all(node.children, ",") + ")";
    case Kind::Root:
      return "sqrt(" + all(node.children, ",") + ")";
    case Kind::Scripts:
      return "scripts(" + all(node.children, ",") + ")";
    case Kind::Operator:
      return "op(" + node.tex + (node.limits ? "" : " side") + ")";
    case Kind::Fenced:
      return "fenced(" + node.left + " " + all(node.children, ",") + " " + node.right + ")";
    case Kind::Bar:
      return (node.under ? "under(" : "bar(") + all(node.children, ",") + ")";
    case Kind::Grid:
      return "grid"
          + std::to_string(node.columns)
          + (node.equations ? "=" : node.align)
          + "("
          + all(node.children, ";")
          + ")";
    case Kind::Style:
      return "style(" + node.tex + ")";
    }
    return "?";
  }

  bool reads(std::string_view tex, std::string_view parts) {
    const auto got = tree(md::readTex(tex));
    if (got != parts) {
      std::println(stderr, "{}\n  read: {}\n  want: {}", tex, got, parts);
    }
    return got == parts;
  }

  // The parts a formula is set out from: what stays on one line is kept as TeX for texText.
  void parts() {
    TEST_CHECK(reads("x^2 + 1", "['x^2 + 1']"));
    TEST_CHECK(reads("\\frac{1}{2}", "[frac(['1'],['2'])]"));
    TEST_CHECK(reads("x + \\frac12 - y", "['x +' frac(['1'],['2']) '- y'*]"));
    TEST_CHECK(reads("e^{\\frac{1}{2}}", "[scripts('e',[frac(['1'],['2'])],[])]"));
    TEST_CHECK(reads("e^{i\\pi} \\frac a b", "['e^{i\\pi}' frac(['a'],['b'])]"));
    TEST_CHECK(reads("\\sqrt[3]{8}", "[sqrt(['8'],['3'])]"));
    TEST_CHECK(reads("\\sqrt x", "[sqrt(['x'],[])]"));
    TEST_CHECK(reads("\\binom{n}{k}", "[fenced(( atop(['n'],['k']) ))]"));
    TEST_CHECK(reads("\\left( \\frac{a}{b} \\right)^2", "[scripts(fenced(( [frac(['a'],['b'])] )),['2'],[])]"));
    TEST_CHECK(reads("\\left\\{ x \\right.", "[fenced({ ['x'] )]"));
    TEST_CHECK(reads("\\sum_{i=1}^n i", "[scripts(op(∑),['n'],['i=1']) 'i']"));
    TEST_CHECK(reads("\\int\\limits_0^1 f", "[scripts(op(∫),['1'],['0']) 'f']"));
    TEST_CHECK(reads("\\int_0^1 f", "[scripts(op(∫ side),['1'],['0']) 'f']"));
    TEST_CHECK(reads("\\lim_{x \\to 0} f(x)", "[scripts(op(lim),[],['x \\to 0']) 'f(x)']"));
    TEST_CHECK(reads("\\overline{AB} \\underline{c}", "[bar(['AB']) under(['c'])]"));
    TEST_CHECK(reads("\\displaystyle x", "[style(d) 'x']"));
    TEST_CHECK(
        reads("\\begin{pmatrix} 1 & 2 \\\\ 3 & 4 \\end{pmatrix}", "[fenced(( grid2c(['1'];['2'];['3'];['4']) ))]")
    );
    TEST_CHECK(reads(
        "|x| = \\begin{cases} x & x \\ge 0 \\\\ -x & x < 0 \\\\ \\end{cases}",
        "['|x| =' fenced({ grid2l(['x'];['x \\ge 0'];['-x'];['x < 0']) )]"
    ));
    TEST_CHECK(reads("\\begin{aligned} a &= b \\\\ c &= d \\end{aligned}", "[grid2=(['a'];['= b'];['c'];['= d'])]"));
    TEST_CHECK(reads("\\begin{array}{lr} a & b \\end{array}", "[grid2lr(['a'];['b'])]"));
    // Rows of different lengths are filled out; text commands keep their braces' text as written.
    TEST_CHECK(reads("\\begin{matrix} 1 \\\\ 2 & 3 \\end{matrix}", "[grid2c(['1'];[];['2'];['3'])]"));
    TEST_CHECK(reads("\\text{if } \\frac{x}{2}", "['\\text{if }' frac(['x'],['2'])]"));
    // What it cannot read stays as written: an unknown environment, unclosed groups.
    TEST_CHECK(reads("\\begin{tikz} x \\end{tikz}", "['\\begin{tikz} x \\end{tikz}']"));
    TEST_CHECK(reads("\\frac{1}{", "[frac(['1'],[])]"));
    TEST_CHECK(reads("{{{x", "['{{{x']"));
  }

  // Only formulas that read wrong on one line are set out stacked.
  void stacked() {
    TEST_CHECK(!md::stackedMath("x^2 + y_1", false));
    TEST_CHECK(!md::stackedMath("\\pi r^2", true));
    TEST_CHECK(!md::stackedMath("\\left( x + 1 \\right)", true));
    TEST_CHECK(md::stackedMath("\\frac{1}{2}", false));
    TEST_CHECK(md::stackedMath("\\sqrt{2}", false));
    TEST_CHECK(md::stackedMath("\\left( \\frac{1}{2} \\right)", false));
    TEST_CHECK(md::stackedMath("\\begin{matrix} 1 \\end{matrix}", false));
    TEST_CHECK(md::stackedMath("\\overline{z}", false));
    // A big operator sets its limits over and under it in display only, as TeX does.
    TEST_CHECK(md::stackedMath("\\sum_{i=1}^n i", true));
    TEST_CHECK(!md::stackedMath("\\sum_{i=1}^n i", false));
    TEST_CHECK(md::stackedMath("\\displaystyle\\sum_{i=1}^n i", false));
    TEST_CHECK(md::stackedMath("\\lim_{x \\to 0} f", true));
    TEST_CHECK(!md::stackedMath("\\lim_{x \\to 0} f", false));
    // After a fraction a minus is between two operands: spaced as a binary minus, not a sign.
    TEST_CHECK(md::texText("- y", true).text == spaced("", "−", "y"));
    TEST_CHECK(md::texText("- y").text == "−y");
  }
} // namespace

int main() {
  parts();
  stacked();
  scripts();
  spacing();
  fractionsAndRoots();
  symbols();
  unreadable();
  std::println("TeX formula checks passed");
}

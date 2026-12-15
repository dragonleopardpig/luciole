#include "ui/controls/math_view.h"

#include "markdown/tex_markup.h"
#include "markdown/tex_tree.h"
#include "render/core/render_styles.h"
#include "render/core/renderer.h"
#include "render/scene/rect_node.h"
#include "ui/controls/label.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>

namespace md = luciole::markdown;

namespace {
  // TeX's four styles: display, text, script and script of script.
  enum class MathStyle : std::uint8_t { Display, Text, Script, ScriptScript };

  float scaleOf(MathStyle style) {
    return style == MathStyle::Script ? 0.7F : style == MathStyle::ScriptScript ? 0.5F : 1.0F;
  }

  // The style of scripts and limits.
  MathStyle scriptOf(MathStyle style) {
    return style == MathStyle::Display || style == MathStyle::Text ? MathStyle::Script : MathStyle::ScriptScript;
  }

  // The style of a fraction's parts.
  MathStyle partsOf(MathStyle style) {
    return style == MathStyle::Display ? MathStyle::Text
        : style == MathStyle::Text     ? MathStyle::Script
                                       : MathStyle::ScriptScript;
  }

  // One thing drawn: text with its baseline at (x, y), or a line with its top left corner there.
  struct Piece {
    bool line = false;
    std::string markup;
    float size = 0.0F;
    float x = 0.0F;
    float y = 0.0F;
    float width = 0.0F;
    float height = 0.0F;
  };

  // What a part takes, around its baseline at y = 0; y grows down.
  struct Box {
    float width = 0.0F;
    float ascent = 0.0F;
    float descent = 0.0F;
    std::vector<Piece> pieces;

    // Puts `other` with its baseline at (x, y).
    void put(Box other, float x, float y) {
      for (auto& piece : other.pieces) {
        piece.x += x;
        piece.y += y;
        pieces.push_back(std::move(piece));
      }
    }

    void line(float x, float y, float width, float height) {
      pieces.push_back({.line = true, .markup = {}, .size = 0.0F, .x = x, .y = y, .width = width, .height = height});
    }
  };

  bool empty(const md::MathNode& row) { return row.kind == md::MathNode::Kind::Row && row.children.empty(); }

  // Delimiters drawn as lines when tall, as their characters look too heavy scaled up.
  constexpr std::array kRuled = std::to_array<std::string_view>({"[", "]", "|", "‖", "⌊", "⌋", "⌈", "⌉"});

  bool integral(std::string_view text) {
    return text.starts_with("∫") || text.starts_with("∬") || text.starts_with("∭") || text.starts_with("∮");
  }

  class Setter {
  public:
    Setter(Renderer& renderer, float base) : m_renderer(renderer), m_base(base) {}

    Box set(const md::MathNode& node, MathStyle style) {
      switch (node.kind) {
      case md::MathNode::Kind::Row:
        return row(node, style);
      case md::MathNode::Kind::Text:
        return text(md::texText(node.tex, node.afterOperand).markup, size(style));
      case md::MathNode::Kind::Fraction:
        return fraction(node, style);
      case md::MathNode::Kind::Root:
        return root(node, style);
      case md::MathNode::Kind::Scripts:
        return scripts(node, style);
      case md::MathNode::Kind::Operator:
        return op(node, nullptr, nullptr, style);
      case md::MathNode::Kind::Fenced:
        return fenced(node, style);
      case md::MathNode::Kind::Bar:
        return bar(node, style);
      case md::MathNode::Kind::Grid:
        return grid(node, style);
      case md::MathNode::Kind::Style:
        return {};
      }
      return {};
    }

  private:
    Renderer& m_renderer;
    float m_base;

    [[nodiscard]] float size(MathStyle style) const { return m_base * scaleOf(style); }

    // A line as thick as a fraction's bar, in whole pixels.
    static float thickness(float size) { return std::max(1.0F, std::round(size * 0.06F)); }

    TextMetrics measure(std::string_view markup, float size) {
      return m_renderer.measureText(markup, size, {}, 0.0F, 0, TextAlign::Start, TextEllipsize::End, true);
    }

    // The height of the math axis, where fraction bars sit: the middle of a minus sign.
    float axis(float size) {
      const auto minus = measure("−", size);
      return minus.inkBottom > minus.inkTop ? -(minus.inkTop + minus.inkBottom) / 2.0F : size * 0.25F;
    }

    Box text(std::string markup, float size) {
      Box box;
      if (markup.empty()) {
        return box;
      }
      const auto metrics = measure(markup, size);
      box.width = metrics.width;
      if (metrics.inkBottom > metrics.inkTop) {
        box.ascent = std::max(0.0F, -metrics.inkTop);
        box.descent = std::max(0.0F, metrics.inkBottom);
      }
      box.pieces.push_back({.markup = std::move(markup), .size = size});
      return box;
    }

    Box row(const md::MathNode& node, MathStyle style) {
      Box out;
      for (const auto& child : node.children) {
        if (child.kind == md::MathNode::Kind::Style) {
          style = child.tex == "d" ? MathStyle::Display
              : child.tex == "t"   ? MathStyle::Text
              : child.tex == "s"   ? MathStyle::Script
                                   : MathStyle::ScriptScript;
          continue;
        }
        auto box = set(child, style);
        const float x = out.width;
        out.width += box.width;
        out.ascent = std::max(out.ascent, box.ascent);
        out.descent = std::max(out.descent, box.descent);
        out.put(std::move(box), x, 0.0F);
      }
      return out;
    }

    Box fraction(const md::MathNode& node, MathStyle style) {
      const auto own = node.style == 'd' ? MathStyle::Display : node.style == 't' ? MathStyle::Text : style;
      const float size = this->size(own);
      auto top = set(node.children[0], partsOf(own));
      auto bottom = set(node.children[1], partsOf(own));
      const float rule = node.rule ? thickness(size) : 0.0F;
      const float gap = (own == MathStyle::Display ? 0.2F : 0.12F) * size * (node.rule ? 1.0F : 1.5F);
      const float middle = axis(size);
      const float inner = std::max(top.width, bottom.width) + 0.2F * size;
      const float pad = node.rule ? 0.1F * size : 0.0F;
      const float up = -(middle + rule / 2.0F + gap + top.descent);
      const float down = -middle + rule / 2.0F + gap + bottom.ascent;
      Box out;
      out.width = inner + 2.0F * pad;
      out.ascent = -up + top.ascent;
      out.descent = down + bottom.descent;
      const float topWidth = top.width;
      const float bottomWidth = bottom.width;
      out.put(std::move(top), pad + (inner - topWidth) / 2.0F, up);
      out.put(std::move(bottom), pad + (inner - bottomWidth) / 2.0F, down);
      if (node.rule) {
        out.line(pad, -(middle + rule / 2.0F), inner, rule);
      }
      return out;
    }

    Box root(const md::MathNode& node, MathStyle style) {
      const float size = this->size(style);
      auto body = set(node.children[0], style);
      const float rule = thickness(size);
      const float gap = rule + (style == MathStyle::Display ? 0.15F : 0.1F) * size;
      const float top = std::max(body.ascent, 0.6F * size) + gap + rule;
      const float need = top + std::max(body.descent, 0.1F * size);
      const auto plain = measure("√", size);
      const float plainHeight = plain.inkBottom - plain.inkTop;
      const float signSize = plainHeight > 0.0F ? size * std::max(1.0F, need / plainHeight) : size;
      const auto sign = measure("√", signSize);
      const float signY = -top - sign.inkTop;
      const float signHeight = sign.inkBottom - sign.inkTop;
      float shift = 0.0F;
      Box out;
      if (!empty(node.children[1])) {
        auto index = set(node.children[1], MathStyle::ScriptScript);
        const float right = sign.inkLeft + 0.55F * (sign.inkRight - sign.inkLeft);
        shift = std::max(0.0F, index.width - right);
        const float y = signY + sign.inkBottom - 0.55F * signHeight - index.descent;
        out.ascent = std::max(out.ascent, -y + index.ascent);
        const float left = shift + right - index.width;
        out.put(std::move(index), left, y);
      }
      const float bodyX = shift + sign.inkRight + 0.1F * size;
      const float end = bodyX + body.width + 0.1F * size;
      out.pieces.push_back({.markup = "√", .size = signSize, .x = shift, .y = signY});
      out.line(shift + sign.inkRight - 0.5F, -top, end - (shift + sign.inkRight - 0.5F), rule);
      out.width = end + 0.05F * size;
      out.ascent = std::max(out.ascent, top);
      out.descent = std::max(body.descent, signY + sign.inkBottom);
      out.put(std::move(body), bodyX, 0.0F);
      return out;
    }

    // `base` with `up` raised and `down` lowered, as TeX places scripts.
    Box attach(Box base, std::optional<Box> up, std::optional<Box> down, MathStyle style) {
      const float size = this->size(style);
      const float small = this->size(scriptOf(style));
      const float rule = thickness(size);
      float raise = 0.0F;
      float lower = 0.0F;
      if (up) {
        raise = std::max(
            {base.ascent - 0.386F * small, (style == MathStyle::Display ? 0.413F : 0.363F) * size,
             up->descent + 0.11F * size}
        );
      }
      if (down) {
        lower = std::max({base.descent + 0.05F * small, (up ? 0.247F : 0.15F) * size, down->ascent - 0.35F * size});
      }
      if (up && down) {
        const float clear = (raise - up->descent) - (down->ascent - lower);
        if (clear < 4.0F * rule) {
          lower += 4.0F * rule - clear;
        }
      }
      Box out;
      const float x = base.width;
      out.width = base.width;
      out.ascent = base.ascent;
      out.descent = base.descent;
      out.put(std::move(base), 0.0F, 0.0F);
      float scriptsWidth = 0.0F;
      if (up) {
        scriptsWidth = std::max(scriptsWidth, up->width);
        out.ascent = std::max(out.ascent, raise + up->ascent);
        out.put(std::move(*up), x, -raise);
      }
      if (down) {
        scriptsWidth = std::max(scriptsWidth, down->width);
        out.descent = std::max(out.descent, lower + down->descent);
        out.put(std::move(*down), x, lower);
      }
      out.width += scriptsWidth + 0.05F * size;
      return out;
    }

    std::optional<Box> part(const md::MathNode* node, MathStyle style) {
      if (node == nullptr || empty(*node)) {
        return std::nullopt;
      }
      return set(*node, style);
    }

    Box scripts(const md::MathNode& node, MathStyle style) {
      if (node.children[0].kind == md::MathNode::Kind::Operator) {
        return op(node.children[0], &node.children[1], &node.children[2], style);
      }
      auto base = set(node.children[0], style);
      return attach(
          std::move(base), part(&node.children[1], scriptOf(style)), part(&node.children[2], scriptOf(style)), style
      );
    }

    Box op(const md::MathNode& node, const md::MathNode* upNode, const md::MathNode* downNode, MathStyle style) {
      const float size = this->size(style);
      const bool display = style == MathStyle::Display;
      const float grow = node.big && display ? (integral(node.tex) ? 1.8F : 1.45F) : 1.0F;
      auto glyph = text(node.tex, size * grow);
      if (node.big) {
        // Centred on the axis.
        const float y = -axis(size) - (glyph.descent - glyph.ascent) / 2.0F;
        glyph.ascent -= y;
        glyph.descent += y;
        for (auto& piece : glyph.pieces) {
          piece.y += y;
        }
      }
      auto up = part(upNode, scriptOf(style));
      auto down = part(downNode, scriptOf(style));
      const float space = 0.17F * size;
      Box out;
      if (!(node.limits && display) || (!up && !down)) {
        auto attached = attach(std::move(glyph), std::move(up), std::move(down), style);
        out.width = attached.width + 2.0F * space;
        out.ascent = attached.ascent;
        out.descent = attached.descent;
        out.put(std::move(attached), space, 0.0F);
        return out;
      }
      const float gap = 0.15F * size;
      const float width = std::max({glyph.width, up ? up->width : 0.0F, down ? down->width : 0.0F});
      out.width = width + 2.0F * space;
      out.ascent = glyph.ascent;
      out.descent = glyph.descent;
      if (up) {
        const float y = -(glyph.ascent + gap + up->descent);
        out.ascent = -y + up->ascent;
        const float upWidth = up->width;
        out.put(std::move(*up), space + (width - upWidth) / 2.0F, y);
      }
      if (down) {
        const float y = glyph.descent + gap + down->ascent;
        out.descent = y + down->descent;
        const float downWidth = down->width;
        out.put(std::move(*down), space + (width - downWidth) / 2.0F, y);
      }
      const float glyphWidth = glyph.width;
      out.put(std::move(glyph), space + (width - glyphWidth) / 2.0F, 0.0F);
      return out;
    }

    // A delimiter `height` tall around the axis, at least its own height.
    Box delimiter(std::string_view drawn, float height, float size) {
      Box box;
      if (drawn.empty()) {
        box.width = 0.12F * size;
        return box;
      }
      const float middle = axis(size);
      const auto plain = measure(drawn, size);
      const float plainHeight = plain.inkBottom - plain.inkTop;
      if (plainHeight <= 0.0F || height <= plainHeight * 1.05F) {
        return text(std::string(drawn), size);
      }
      const float top = -middle - height / 2.0F;
      box.ascent = -top;
      box.descent = top + height;
      if (std::ranges::contains(kRuled, drawn)) {
        const float rule = std::max(1.0F, std::round(size * 0.07F));
        const float serif = 0.3F * size;
        const float pad = 0.1F * size;
        const bool right = drawn == "]" || drawn == "⌋" || drawn == "⌉";
        const bool topSerif = drawn == "[" || drawn == "]" || drawn == "⌈" || drawn == "⌉";
        const bool bottomSerif = drawn == "[" || drawn == "]" || drawn == "⌊" || drawn == "⌋";
        if (drawn == "|" || drawn == "‖") {
          box.line(pad, top, rule, height);
          if (drawn == "‖") {
            box.line(pad + rule + 0.12F * size, top, rule, height);
          }
          box.width = pad * 2.0F + (drawn == "‖" ? 2.0F * rule + 0.12F * size : rule);
          return box;
        }
        const float stem = right ? pad + serif - rule : pad;
        box.line(stem, top, rule, height);
        if (topSerif) {
          box.line(pad, top, serif, rule);
        }
        if (bottomSerif) {
          box.line(pad, top + height - rule, serif, rule);
        }
        box.width = 2.0F * pad + serif;
        return box;
      }
      const float grown = size * height / plainHeight;
      const auto metrics = measure(drawn, grown);
      const float y = -middle - (metrics.inkTop + metrics.inkBottom) / 2.0F;
      box.width = metrics.width;
      box.ascent = std::max(box.ascent, -(metrics.inkTop + y));
      box.descent = std::max(box.descent, metrics.inkBottom + y);
      box.pieces.push_back({.markup = std::string(drawn), .size = grown, .y = y});
      return box;
    }

    Box fenced(const md::MathNode& node, MathStyle style) {
      const float size = this->size(style);
      auto body = set(node.children[0], style);
      const float middle = axis(size);
      const float height = 2.0F * std::max(body.ascent - middle, body.descent + middle) + 0.1F * size;
      auto left = delimiter(node.left, height, size);
      auto right = delimiter(node.right, height, size);
      Box out;
      out.ascent = std::max({left.ascent, body.ascent, right.ascent});
      out.descent = std::max({left.descent, body.descent, right.descent});
      const float leftWidth = left.width;
      const float bodyWidth = body.width;
      out.width = leftWidth + bodyWidth + right.width;
      out.put(std::move(left), 0.0F, 0.0F);
      out.put(std::move(body), leftWidth, 0.0F);
      out.put(std::move(right), leftWidth + bodyWidth, 0.0F);
      return out;
    }

    Box bar(const md::MathNode& node, MathStyle style) {
      const float size = this->size(style);
      auto body = set(node.children[0], style);
      const float rule = thickness(size);
      const float gap = 0.12F * size;
      Box out;
      out.width = body.width;
      out.ascent = body.ascent;
      out.descent = body.descent;
      if (node.under) {
        out.line(0.0F, body.descent + gap, body.width, rule);
        out.descent += gap + rule;
      } else {
        out.line(0.0F, -(std::max(body.ascent, 0.5F * size) + gap + rule), body.width, rule);
        out.ascent = std::max(body.ascent, 0.5F * size) + gap + rule;
      }
      out.put(std::move(body), 0.0F, 0.0F);
      return out;
    }

    Box grid(const md::MathNode& node, MathStyle style) {
      const auto cells = node.equations || style != MathStyle::Display ? style : MathStyle::Text;
      const float size = this->size(cells);
      const std::size_t columns = std::max<std::size_t>(1, node.columns);
      const std::size_t rows = node.children.size() / columns;
      std::vector<Box> boxes;
      boxes.reserve(node.children.size());
      for (const auto& cell : node.children) {
        boxes.push_back(set(cell, cells));
      }
      std::vector<float> widths(columns, 0.0F);
      std::vector<float> ascents(rows, 0.7F * size);
      std::vector<float> descents(rows, 0.25F * size);
      for (std::size_t i = 0; i < boxes.size(); ++i) {
        widths[i % columns] = std::max(widths[i % columns], boxes[i].width);
        ascents[i / columns] = std::max(ascents[i / columns], boxes[i].ascent);
        descents[i / columns] = std::max(descents[i / columns], boxes[i].descent);
      }
      const float rowGap = (node.equations ? 0.35F : 0.25F) * size;
      const float pad = node.equations ? 0.0F : 0.2F * size;
      const auto columnGap = [&](std::size_t column) {
        if (node.equations) {
          return column % 2 == 1 ? 1.5F * size : 0.0F;
        }
        return 1.0F * size;
      };
      float height = 0.0F;
      for (std::size_t r = 0; r < rows; ++r) {
        height += ascents[r] + descents[r] + (r > 0 ? rowGap : 0.0F);
      }
      const float top = -axis(this->size(style)) - height / 2.0F;
      Box out;
      out.ascent = -top;
      out.descent = top + height;
      float y = top;
      for (std::size_t r = 0; r < rows; ++r) {
        y += ascents[r];
        float x = pad;
        for (std::size_t c = 0; c < columns; ++c) {
          auto& box = boxes[r * columns + c];
          const char align = node.equations ? (c % 2 == 0 ? 'r' : 'l')
                                            : node.align[std::min(c, std::max<std::size_t>(1, node.align.size()) - 1)];
          const float room = widths[c] - box.width;
          const float offset = align == 'r' ? room : align == 'l' ? 0.0F : room / 2.0F;
          out.put(std::move(box), x + offset, y);
          x += widths[c] + (c + 1 < columns ? columnGap(c) : 0.0F);
        }
        out.width = std::max(out.width, x + pad);
        y += descents[r] + rowGap;
      }
      return out;
    }
  };

  LayoutSize measured(Node& node, Renderer& renderer) {
    return node.measure(renderer, LayoutConstraints::unconstrained());
  }
} // namespace

MathView::MathView() { setHitTestVisible(false); }

void MathView::show(std::string_view tex, bool display, float fontSize, ColorRole color) {
  if (tex == m_tex && display == m_display && fontSize == m_fontSize && color == m_color) {
    return;
  }
  m_tex = tex;
  m_display = display;
  m_fontSize = fontSize;
  m_color = color;
  m_dirty = true;
}

MathView::Extent MathView::layout(Renderer& renderer) {
  const float scale = renderer.renderScale();
  const auto generation = renderer.textMetricsGeneration();
  RoundedRectStyle fill;
  fill.fill = colorForRole(m_color);
  if (!m_dirty && scale == m_scale && generation == m_generation) {
    for (std::size_t i = 0; i < m_usedRules; ++i) {
      m_rules[i]->setStyle(fill);
    }
    return m_extent;
  }
  m_dirty = false;
  m_scale = scale;
  m_generation = generation;
  Setter setter(renderer, m_fontSize);
  auto box = setter.set(md::readTex(m_tex), m_display ? MathStyle::Display : MathStyle::Text);
  m_extent = {.width = std::ceil(box.width), .ascent = std::ceil(box.ascent), .descent = std::ceil(box.descent)};
  m_usedLabels = 0;
  m_usedRules = 0;
  const float baseline = m_extent.ascent;
  for (auto& piece : box.pieces) {
    if (piece.line) {
      if (m_usedRules == m_rules.size()) {
        m_rules.push_back(static_cast<RectNode*>(addChild(std::make_unique<RectNode>())));
      }
      auto* rule = m_rules[m_usedRules++];
      rule->setVisible(true);
      rule->setStyle(fill);
      rule->setPosition(std::round(piece.x), std::round(baseline + piece.y));
      rule->setSize(std::max(1.0F, std::round(piece.width)), std::max(1.0F, std::round(piece.height)));
      continue;
    }
    if (m_usedLabels == m_labels.size()) {
      m_labels.push_back(static_cast<Label*>(addChild(std::make_unique<Label>())));
    }
    auto* label = m_labels[m_usedLabels++];
    label->setVisible(true);
    label->setUseMarkup(true);
    label->setFontSize(piece.size);
    label->setColor(colorSpecFromRole(m_color));
    label->setText(piece.markup);
    const auto size = measured(*label, renderer);
    label->arrange(
        renderer,
        {.x = piece.x, .y = baseline + piece.y - label->baselineOffset(), .width = size.width, .height = size.height}
    );
  }
  for (std::size_t i = m_usedLabels; i < m_labels.size(); ++i) {
    m_labels[i]->setVisible(false);
  }
  for (std::size_t i = m_usedRules; i < m_rules.size(); ++i) {
    m_rules[i]->setVisible(false);
  }
  setSize(m_extent.width, m_extent.ascent + m_extent.descent);
  return m_extent;
}

std::size_t MathView::lines() const { return m_usedRules; }
std::size_t MathView::texts() const { return m_usedLabels; }

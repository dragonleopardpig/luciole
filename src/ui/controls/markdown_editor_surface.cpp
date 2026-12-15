#include "ui/controls/markdown_editor_surface.h"

#include "core/input/key_modifiers.h"
#include "core/text_clipboard.h"
#include "cursor-shape-v1-client-protocol.h"
#include "markdown/tex_markup.h"
#include "markdown/tex_tree.h"
#include "render/backend/render_backend.h"
#include "render/core/color.h"
#include "render/core/image_decoder.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/custom_draw_node.h"
#include "render/scene/rect_node.h"
#include "ui/controls/glyph.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/math_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/text_input_service.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <span>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace md = luciole::markdown;

namespace {
  constexpr float kQuoteIndent = 18.0F;
  constexpr float kPictureGap = 6.0F;
  constexpr float kMaxPictureHeight = 360.0F;
  // Pictures one editor reads, at most.
  constexpr std::size_t kMaxPictures = 64;
  constexpr float kQuoteBar = 3.0F;
  constexpr float kListIndent = 26.0F;
  constexpr float kRightPad = 4.0F;
  constexpr float kCodePad = 8.0F;
  constexpr float kRuleHeight = 22.0F;
  constexpr float kCaretWidth = 2.0F;
  constexpr float kBoxSize = 16.0F;
  constexpr float kLineEndMark = 6.0F;
  constexpr float kCellPad = 6.0F;
  constexpr float kMinColumn = 48.0F;
  constexpr float kGridLine = 1.0F;
  constexpr float kFar = 1.0e6F;
  constexpr int kPageLines = 20;
  constexpr auto kBlinkInterval = std::chrono::milliseconds(530);
  constexpr std::uint32_t kMultiClickMs = 400;
  constexpr float kMultiClickSlop = 4.0F;
  // Drawn for an empty block so it has a line for the caret; never part of the text.
  constexpr std::string_view kEmptyLine = "​";

  bool list(const md::Container& container) { return container.kind != md::Container::Kind::Quote; }

  RoundedRectStyle filled(ColorRole role, float radius = 0.0F, float opacity = 1.0F) {
    RoundedRectStyle style;
    style.fill = colorForRole(role, opacity);
    style.radius = radius;
    return style;
  }

  LayoutSize measured(Node& node, Renderer& renderer, const LayoutConstraints& constraints) {
    return node.measure(renderer, constraints);
  }

  float headingSize(int level) {
    static constexpr std::array<float, 6> kScale{1.75F, 1.5F, 1.3F, 1.15F, 1.05F, 1.0F};
    return Style::fontSizeBody * kScale[static_cast<std::size_t>(std::clamp(level, 1, 6) - 1)];
  }

  std::string escaped(std::string_view text) {
    gchar* out = g_markup_escape_text(text.data(), static_cast<gssize>(text.size()));
    std::string result(out);
    g_free(out);
    return result;
  }

  // A stretch of a block's text and of the text drawn for it. A plain stretch is drawn byte for byte; a whole one is
  // drawn as other text, and the caret goes only to its ends: a formula drawn as math, an image, the composing text.
  struct Piece {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::size_t drawnBegin = 0;
    std::size_t drawnEnd = 0;
    bool whole = false;
  };

  struct Drawn {
    std::string markup;
    std::vector<Piece> pieces;
  };

  bool formula(const md::Span& span) { return span.style == md::Style::Math || span.style == md::Style::DisplayMath; }

  // The formulas the caret is in or beside, drawn as written for editing: their starts.
  std::vector<std::size_t> openFormulas(const md::Block& block, std::size_t caret) {
    std::vector<std::size_t> out;
    for (const auto& span : block.spans) {
      if (formula(span) && span.begin <= caret && caret <= span.end) {
        out.push_back(span.begin);
      }
    }
    return out;
  }

  // What an image shows in the text: its description, else its file's name.
  std::string imageLabel(const md::Span& span) {
    constexpr std::size_t kLongest = 60;
    std::string_view name = span.title;
    if (name.empty()) {
      name = span.target.starts_with("data:") ? std::string_view() : std::string_view(span.target);
      if (const auto slash = name.find_last_of('/'); slash != std::string_view::npos && slash + 1 < name.size()) {
        name = name.substr(slash + 1);
      }
    }
    std::string label = "\xE2\x96\xA3 "; // U+25A3, a framed square
    if (name.size() <= kLongest) {
      label += name;
      return label;
    }
    auto cut = kLongest;
    while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0U) == 0x80U) {
      --cut;
    }
    label.append(name.substr(0, cut)).append("\xE2\x80\xA6");
    return label;
  }

  // Text drawn as it is, with the composing text at `at`.
  Drawn plainDrawn(std::string_view text, std::size_t at, std::string_view preedit) {
    Drawn out;
    out.markup.append(text.substr(0, at)).append(preedit).append(text.substr(at));
    out.pieces.push_back({.begin = 0, .end = at, .drawnBegin = 0, .drawnEnd = at});
    if (!preedit.empty()) {
      out.pieces.push_back({.begin = at, .end = at, .drawnBegin = at, .drawnEnd = at + preedit.size(), .whole = true});
    }
    out.pieces.push_back(
        {.begin = at, .end = text.size(), .drawnBegin = at + preedit.size(), .drawnEnd = text.size() + preedit.size()}
    );
    return out;
  }

  // What stands in the text for a formula drawn stacked: room as wide and as tall as the formula.
  struct Placeholder {
    std::size_t begin = 0;
    std::string markup;
    std::size_t size = 0;
    bool operator==(const Placeholder&) const = default;
  };

  // No-break spaces sized and raised to take `extent`'s room in a line of text drawn `scale` times as big: the
  // first ones reach as high as the formula, the last as low, and together they are as wide. `space` measures one
  // space of the line's text: its width, and the line's height above and below the baseline.
  Placeholder placeholder(std::size_t begin, const MathView::Extent& extent, const TextMetrics& space, float scale) {
    constexpr std::string_view kSpace = "\xC2\xA0";
    constexpr int kPangoUnits = 1024;
    const float wide = space.width > 0.0F ? space.width : 1.0F;
    // A line's height above and below, and a space's width, for text one pixel big.
    const float up = std::max(0.01F, -space.top) / wide;
    const float down = std::max(0.01F, space.bottom) / wide;
    const float height = std::max(1.0F, extent.ascent + extent.descent);
    const float width = std::max(1.0F, extent.width);
    // Spaces as tall as the formula at most: so many of them fill its width, and at least two.
    const float tallest = height / (up + down);
    const auto count = std::max<std::size_t>(2, static_cast<std::size_t>(std::ceil(width / tallest)));
    const float each = width / static_cast<float>(count);
    const auto rise = [&](float logical) { return std::lround(logical * scale * kPangoUnits); };
    const auto percent = std::format("{:.3f}%", 100.0F * each / wide);
    const auto run = [&](std::size_t spaces, long raised) {
      auto out = std::format(R"(<span size="{}" rise="{}">)", percent, raised);
      for (std::size_t i = 0; i < spaces; ++i) {
        out += kSpace;
      }
      return out + "</span>";
    };
    return {
        .begin = begin,
        .markup = run(count - 1, rise(extent.ascent - up * each)) + run(1, rise(down * each - extent.descent)),
        .size = count * kSpace.size(),
    };
  }

  // Pango markup for a styled block: each run between style edges in one span carrying all its styles, and the
  // input method's composing text underlined at `preeditAt`. Formulas are drawn as math, except those whose starts
  // are in `open`, and one with a placeholder as its placeholder; images as a framed label with their description.
  Drawn formatted(
      const md::Block& block, std::size_t preeditAt, std::string_view preedit, std::span<const std::size_t> open,
      std::span<const Placeholder> placeholders
  ) {
    const auto& text = block.text;
    std::vector<const md::Span*> whole;
    for (const auto& span : block.spans) {
      const bool drawnAs =
          span.style == md::Style::Image || (formula(span) && !std::ranges::contains(open, span.begin));
      if (drawnAs && span.begin < span.end && span.end <= text.size()) {
        whole.push_back(&span);
      }
    }
    const auto within = [&](std::size_t at) {
      return std::ranges::any_of(whole, [&](const md::Span* span) { return span->begin < at && at < span->end; });
    };
    std::vector<std::size_t> edges{0, text.size()};
    for (const auto& span : block.spans) {
      for (const auto at : {span.begin, span.end}) {
        if (!within(at)) {
          edges.push_back(std::min(at, text.size()));
        }
      }
    }
    if (!preedit.empty()) {
      edges.push_back(std::min(preeditAt, text.size()));
    }
    std::ranges::sort(edges);
    const auto repeated = std::ranges::unique(edges);
    edges.erase(repeated.begin(), repeated.end());
    const auto link = formatRgbHex(colorForRole(ColorRole::Primary));
    const auto code = formatRgbHex(colorForRole(ColorRole::SurfaceContainerHighest));
    const auto math = formatRgbHex(colorForRole(ColorRole::Tertiary));
    Drawn out;
    std::size_t drawnSize = 0;
    const auto composing = [&](std::size_t at) {
      if (!preedit.empty() && at == preeditAt) {
        out.markup.append(R"(<span underline="single">)").append(escaped(preedit)).append("</span>");
        out.pieces.push_back(
            {.begin = at, .end = at, .drawnBegin = drawnSize, .drawnEnd = drawnSize + preedit.size(), .whole = true}
        );
        drawnSize += preedit.size();
      }
    };
    for (std::size_t i = 0; i + 1 < edges.size(); ++i) {
      const auto begin = edges[i];
      const auto end = edges[i + 1];
      composing(begin);
      std::string attributes;
      for (const auto& span : block.spans) {
        if (span.begin > begin || span.end < end) {
          continue;
        }
        switch (span.style) {
        case md::Style::Bold:
          attributes += R"( weight="bold")";
          break;
        case md::Style::Italic:
          attributes += R"( style="italic")";
          break;
        case md::Style::Strike:
          attributes += R"( strikethrough="true")";
          break;
        case md::Style::Code:
          attributes.append(R"( font_family="monospace" background=")").append(code).append(R"(")");
          break;
        case md::Style::Link:
          attributes.append(R"( foreground=")").append(link).append(R"(" underline="single")");
          break;
        case md::Style::Math:
        case md::Style::DisplayMath:
        case md::Style::Image:
          attributes.append(R"( foreground=")").append(math).append(R"(")");
          break;
        }
      }
      const auto source = std::string_view(text).substr(begin, end - begin);
      const auto folded =
          std::ranges::find_if(whole, [&](const md::Span* span) { return span->begin == begin && span->end == end; });
      std::string part;
      std::size_t size = source.size();
      if (folded == whole.end()) {
        part = escaped(source);
      } else if ((*folded)->style == md::Style::Image) {
        const auto label = imageLabel(**folded);
        part.append(R"(<span background=")").append(code).append(R"(">)").append(escaped(label)).append("</span>");
        size = label.size();
      } else if (
          const auto stands = std::ranges::find(placeholders, begin, &Placeholder::begin); stands != placeholders.end()
      ) {
        part = stands->markup;
        size = stands->size;
      } else {
        auto tex = md::texText(source);
        part = std::move(tex.markup);
        size = tex.text.size();
      }
      if (attributes.empty()) {
        out.markup += part;
      } else {
        out.markup.append("<span").append(attributes).append(">").append(part).append("</span>");
      }
      out.pieces.push_back(
          {.begin = begin,
           .end = end,
           .drawnBegin = drawnSize,
           .drawnEnd = drawnSize + size,
           .whole = folded != whole.end()}
      );
      drawnSize += size;
    }
    composing(text.size());
    return out;
  }

  int listLevel(const md::Block& block, std::size_t depth) {
    int level = 0;
    for (std::size_t i = 0; i < depth; ++i) {
      level += list(block.path[i]) ? 1 : 0;
    }
    return level;
  }

  // Selection and line-end marks, drawn under the text.
  class Marks final : public CustomDrawNode {
  public:
    Marks() { setHitTestVisible(false); }

    void setRects(std::vector<TextSelectionRect> rects) {
      if (m_rects != rects) {
        m_rects = std::move(rects);
        markPaintDirty();
      }
    }

    void draw(RenderBackend& backend, const CustomDrawContext& context) const override {
      const auto style = filled(ColorRole::PrimaryContainer, 0.0F, context.opacity);
      for (const auto& rect : m_rects) {
        backend.drawRect(
            context.surfaceWidth, context.surfaceHeight, rect.width, rect.height, style,
            context.transform * Mat3::translation(rect.x, rect.y)
        );
      }
    }

  private:
    std::vector<TextSelectionRect> m_rects;
  };

  // Column widths for a table `available` wide: each column as wide as its widest cell when they all fit;
  // otherwise the narrow ones keep theirs and the wide ones share what is left.
  std::vector<float> columnWidths(std::vector<float> natural, float available) {
    float total = 0.0F;
    for (auto& width : natural) {
      width = std::ceil(std::max(width, kMinColumn));
      total += width;
    }
    if (total <= available) {
      return natural;
    }
    std::vector<std::size_t> order(natural.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
      order[i] = i;
    }
    std::ranges::sort(order, [&](std::size_t left, std::size_t right) { return natural[left] < natural[right]; });
    std::vector<float> widths(natural.size());
    float left = available;
    for (std::size_t k = 0; k < order.size(); ++k) {
      const float share = std::floor(left / static_cast<float>(order.size() - k));
      widths[order[k]] = std::max(kMinColumn, std::min(natural[order[k]], share));
      left -= widths[order[k]];
    }
    return widths;
  }
} // namespace

// The lines of every table and the quote bars beside them, in the surface's coordinates, over the cells.
class MarkdownEditorSurface::TableLines final : public CustomDrawNode {
public:
  TableLines() {
    setHitTestVisible(false);
    setZIndex(1);
  }

  void setRects(std::vector<TextSelectionRect> rects) {
    if (m_rects != rects) {
      m_rects = std::move(rects);
      markPaintDirty();
    }
  }

  void draw(RenderBackend& backend, const CustomDrawContext& context) const override {
    const auto style = filled(ColorRole::OutlineVariant, 0.0F, context.opacity);
    for (const auto& rect : m_rects) {
      backend.drawRect(
          context.surfaceWidth, context.surfaceHeight, rect.width, rect.height, style,
          context.transform * Mat3::translation(rect.x, rect.y)
      );
    }
  }

private:
  std::vector<TextSelectionRect> m_rects;
};

// One block as it reads: its text with styles, the markers and bars of the lists and quotes around it, the shading
// of code, or a rule.
class MarkdownEditorSurface::BlockView final : public Node {
public:
  BlockView() {
    m_background = static_cast<RectNode*>(addChild(std::make_unique<RectNode>()));
    m_marks = static_cast<Marks*>(addChild(std::make_unique<Marks>()));
    m_rule = static_cast<RectNode*>(addChild(std::make_unique<RectNode>()));
    m_label = static_cast<Label*>(addChild(std::make_unique<Label>()));
    m_marker = static_cast<Label*>(addChild(std::make_unique<Label>()));
    m_box = static_cast<Glyph*>(addChild(std::make_unique<Glyph>()));
    m_marker->setUseMarkup(false);
    m_marker->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    m_box->setGlyphSize(kBoxSize);
    m_box->setColor(colorSpecFromRole(ColorRole::Primary));
  }

  // Whether the view already shows this block as it is.
  [[nodiscard]] bool shows(const md::Block& block, int number) const {
    auto plain = block;
    plain.chunk = 0;
    return m_shown && plain == m_block && number == m_number && m_preedit.empty();
  }

  // Shows the block with the input method's composing text at `preeditAt`, and the formulas starting at `open`
  // drawn as written.
  void show(
      const md::Block& block, int number, std::size_t preeditAt, std::string_view preedit,
      std::span<const std::size_t> open, bool force
  ) {
    auto plain = block;
    plain.chunk = 0;
    const auto at = preedit.empty() ? 0 : std::min(preeditAt, block.text.size());
    if (!force
        && m_shown
        && plain == m_block
        && number == m_number
        && preedit == m_preedit
        && at == m_preeditAt
        && std::ranges::equal(open, m_open)) {
      return;
    }
    m_shown = true;
    m_block = std::move(plain);
    m_number = number;
    m_preedit = preedit;
    m_preeditAt = at;
    m_open.assign(open.begin(), open.end());
    m_layout.reset();
    m_key.reset();
    const auto kind = m_block.kind;
    const bool plainText = kind == md::BlockKind::CodeBlock || kind == md::BlockKind::Raw;
    const bool header = kind == md::BlockKind::Cell && m_block.row == 0;
    m_label->setVisible(kind != md::BlockKind::Rule);
    m_label->setUseMarkup(!plainText);
    m_label->setFontFamily(plainText ? "monospace" : "");
    m_label->setFontSize(
        kind == md::BlockKind::Heading ? headingSize(m_block.level)
            : plainText                ? Style::fontSizeBody * 0.93F
                                       : Style::fontSizeBody
    );
    m_label->setFontWeight(kind == md::BlockKind::Heading || header ? FontWeight::Bold : FontWeight::Normal);
    m_label->setColor(
        colorSpecFromRole(kind == md::BlockKind::Raw ? ColorRole::OnSurfaceVariant : ColorRole::OnSurface)
    );
    redraw();
    m_background->setVisible(plainText || header);
    m_rule->setVisible(kind == md::BlockKind::Rule);
    const auto depth = md::itemDepth(m_block);
    const bool item = depth >= 0 && !m_block.continues && kind != md::BlockKind::Cell;
    m_box->setVisible(item && m_block.task);
    (void)m_box->setGlyph(m_block.checked ? "square-check" : "square");
    m_marker->setVisible(item && !m_block.task);
    if (item) {
      const auto& container = m_block.path[static_cast<std::size_t>(depth)];
      if (container.kind == md::Container::Kind::Ordered) {
        m_marker->setText(std::to_string(m_number) + container.marker);
      } else {
        static constexpr std::array<std::string_view, 3> kBullets{"•", "◦", "▪"};
        m_marker->setText(kBullets[static_cast<std::size_t>(listLevel(m_block, static_cast<std::size_t>(depth))) % 3]);
      }
    }
    restyle();
  }

  // Draws the block's text, with the placeholders of the formulas drawn stacked.
  void redraw() {
    const bool plainText = m_block.kind == md::BlockKind::CodeBlock || m_block.kind == md::BlockKind::Raw;
    auto drawn = plainText ? plainDrawn(m_block.text, m_preeditAt, m_preedit)
                           : formatted(m_block, m_preeditAt, m_preedit, m_open, m_placeholders);
    m_pieces = std::move(drawn.pieces);
    if (m_block.text.empty() && m_preedit.empty()) {
      drawn.markup = kEmptyLine;
      m_pieces.clear();
    }
    m_label->setText(drawn.markup);
  }

  // Sets out the formulas drawn stacked, and makes room for them in the text.
  void fitFormulas(Renderer& renderer) {
    std::vector<Placeholder> placeholders;
    std::size_t used = 0;
    const bool styled = m_block.kind != md::BlockKind::CodeBlock && m_block.kind != md::BlockKind::Raw;
    std::optional<TextMetrics> space;
    for (const auto& span : m_block.spans) {
      if (!styled
          || !formula(span)
          || std::ranges::contains(m_open, span.begin)
          || span.begin >= span.end
          || span.end > m_block.text.size()) {
        continue;
      }
      const auto tex = std::string_view(m_block.text).substr(span.begin, span.end - span.begin);
      const bool display = span.style == md::Style::DisplayMath;
      if (!md::stackedMath(tex, display)) {
        continue;
      }
      if (used == m_formulas.size()) {
        m_formulas.push_back(static_cast<MathView*>(addChild(std::make_unique<MathView>())));
      }
      auto* view = m_formulas[used++];
      view->show(tex, display, m_label->fontSize(), ColorRole::Tertiary);
      if (!space) {
        space = renderer.measureText("\xC2\xA0", m_label->fontSize(), m_label->font());
      }
      placeholders.push_back(placeholder(span.begin, view->layout(renderer), *space, renderer.renderScale()));
    }
    for (auto i = used; i < m_formulas.size(); ++i) {
      m_formulas[i]->setVisible(false);
    }
    if (placeholders != m_placeholders) {
      m_placeholders = std::move(placeholders);
      redraw();
    }
  }

  // Puts each formula drawn stacked over its placeholder, on the baseline of its line.
  void placeFormulas() {
    std::size_t at = 0;
    for (const auto& stands : m_placeholders) {
      auto* view = m_formulas[at++];
      const auto piece = std::ranges::find_if(m_pieces, [&](const Piece& piece) {
        return piece.whole && piece.begin == stands.begin && piece.drawnEnd - piece.drawnBegin == stands.size;
      });
      view->setVisible(m_layout && piece != m_pieces.end());
      if (!view->visible()) {
        continue;
      }
      const auto start = m_layout->caret(piece->drawnBegin);
      const auto end = m_layout->caret(piece->drawnEnd);
      const auto& extent = view->extent();
      const float room = end.line == start.line ? end.x - start.x : extent.width;
      const float x = originX() + start.x + std::max(0.0F, (room - extent.width) / 2.0F);
      const float baseline = m_textY + m_label->baselineOffset() + m_layout->baseline(start.line);
      view->setPosition(std::round(x), std::round(baseline - extent.ascent));
    }
  }

  void restyle() {
    const bool cell = m_block.kind == md::BlockKind::Cell;
    m_background->setStyle(filled(
        m_block.kind == md::BlockKind::Raw ? ColorRole::SurfaceContainer : ColorRole::SurfaceContainerHigh,
        cell ? 0.0F : Style::radiusSm
    ));
    m_rule->setStyle(filled(ColorRole::OutlineVariant));
    for (auto* bar : m_bars) {
      bar->setStyle(filled(ColorRole::OutlineVariant, kQuoteBar / 2.0F));
    }
  }

  // Lays the block out `width` wide; `barsUp` says which quote bars reach up through the gap above. Returns the
  // height.
  float
  layout(Renderer& renderer, float width, float gap, const std::vector<bool>& barsUp, MarkdownEditorSurface& surface) {
    float x = 0.0F;
    std::vector<float> bars;
    for (const auto& container : m_block.path) {
      if (list(container)) {
        x += kListIndent;
      } else {
        bars.push_back(x + 2.0F);
        x += kQuoteIndent;
      }
    }
    while (m_bars.size() < bars.size()) {
      m_bars.push_back(static_cast<RectNode*>(addChild(std::make_unique<RectNode>())));
    }
    for (std::size_t i = bars.size(); i < m_bars.size(); ++i) {
      m_bars[i]->setVisible(false);
    }
    restyle();
    const bool code = m_block.kind == md::BlockKind::CodeBlock || m_block.kind == md::BlockKind::Raw;
    m_textX = x + (code ? kCodePad : 0.0F);
    m_textY = code ? kCodePad : 0.0F;
    if (m_block.kind == md::BlockKind::Rule) {
      m_height = kRuleHeight;
      m_rule->setPosition(x, kRuleHeight / 2.0F - 1.0F);
      m_rule->setSize(std::max(1.0F, width - x - kRightPad), 2.0F);
    } else {
      const float wrap = std::max(1.0F, width - m_textX - kRightPad - (code ? kCodePad : 0.0F));
      // A formula set apart, as $$ ... $$ alone in its paragraph, stands in the middle.
      const bool apart = std::ranges::any_of(m_block.spans, [&](const md::Span& span) {
        return span.style == md::Style::DisplayMath && span.begin == 0 && span.end == m_block.text.size();
      });
      const auto size = shape(renderer, wrap, apart && m_preedit.empty() ? 0.5F : 0.0F);
      m_height = placePictures(renderer, surface, wrap, m_textY + size.height) + (code ? kCodePad : 0.0F);
    }
    m_background->setPosition(x, 0.0F);
    m_background->setSize(std::max(1.0F, width - x - kRightPad), m_height);
    const float baseline = m_textY + m_label->baselineOffset();
    if (m_marker->visible()) {
      const auto size = measured(*m_marker, renderer, LayoutConstraints::unconstrained());
      m_marker->arrange(
          renderer,
          {.x = x - kListIndent + 4.0F,
           .y = baseline - m_marker->baselineOffset(),
           .width = size.width,
           .height = size.height}
      );
    }
    if (m_box->visible()) {
      const auto size = measured(*m_box, renderer, LayoutConstraints::unconstrained());
      m_boxRect = {
          .x = x - kListIndent + 2.0F, .y = baseline - kBoxSize * 0.85F, .width = kBoxSize, .height = kBoxSize
      };
      m_box->arrange(renderer, {.x = m_boxRect.x, .y = m_boxRect.y, .width = size.width, .height = size.height});
    }
    for (std::size_t i = 0; i < bars.size(); ++i) {
      const bool up = i < barsUp.size() && barsUp[i];
      m_bars[i]->setVisible(true);
      m_bars[i]->setPosition(bars[i], up ? -gap : 0.0F);
      m_bars[i]->setSize(kQuoteBar, m_height + (up ? gap : 0.0F));
    }
    return m_height;
  }

  // A table cell `width` wide, its text padded and placed as its column aligns it. Returns the height it needs;
  // setRowHeight stretches it to its row's.
  float layoutCell(Renderer& renderer, float width) {
    for (auto* bar : m_bars) {
      bar->setVisible(false);
    }
    for (auto& picture : m_pictures) {
      picture.image->setVisible(false);
    }
    restyle();
    m_textX = kCellPad;
    m_textY = kCellPad;
    const float wrap = std::max(1.0F, width - 2.0F * kCellPad);
    const float place = m_block.align == 'c' ? 0.5F : m_block.align == 'r' ? 1.0F : 0.0F;
    const auto size = shape(renderer, wrap, place);
    setRowHeight(width, size.height + 2.0F * kCellPad);
    return m_height;
  }

  void setRowHeight(float width, float height) {
    m_height = height;
    m_background->setPosition(0.0F, 0.0F);
    m_background->setSize(width, height);
  }

  // The width of the cell's text on one line, padded.
  float naturalWidth(Renderer& renderer) {
    fitFormulas(renderer);
    return measured(*m_label, renderer, LayoutConstraints::unconstrained()).width + 2.0F * kCellPad;
  }

  [[nodiscard]] const md::Block& block() const { return m_block; }
  [[nodiscard]] std::vector<const MathView*> stackedFormulas() const {
    std::vector<const MathView*> out;
    for (const auto* view : m_formulas) {
      if (view->visible()) {
        out.push_back(view);
      }
    }
    return out;
  }
  [[nodiscard]] float height() const { return m_height; }

  [[nodiscard]] bool boxHit(float x, float y) const {
    return m_box->visible()
        && x >= m_boxRect.x - 2.0F
        && x <= m_boxRect.x + m_boxRect.width + 2.0F
        && y >= m_boxRect.y - 2.0F
        && y <= m_boxRect.y + m_boxRect.height + 2.0F;
  }

  // The caret before `offset`, in the view's coordinates.
  [[nodiscard]] LayoutRect caret(std::size_t offset) const {
    const float baseline = m_textY + m_label->baselineOffset();
    if (m_block.kind == md::BlockKind::Rule) {
      return {.x = 0.0F, .y = 0.0F, .width = kCaretWidth, .height = m_height};
    }
    if (!m_layout) {
      return {.x = m_textX, .y = m_textY, .width = kCaretWidth, .height = m_label->height()};
    }
    const auto at = m_layout->caret(toLayout(offset, true));
    return {.x = originX() + at.x, .y = baseline + at.y, .width = kCaretWidth, .height = at.height};
  }

  [[nodiscard]] int line(std::size_t offset) const {
    return m_layout ? m_layout->caret(toLayout(offset, true)).line : 0;
  }
  [[nodiscard]] int lines() const { return m_layout ? m_layout->lineCount() : 1; }

  [[nodiscard]] std::size_t indexAt(float x, float y) const {
    if (!m_layout) {
      return 0;
    }
    const float baseline = m_textY + m_label->baselineOffset();
    return fromLayout(m_layout->indexAt({x - originX(), y - baseline}));
  }

  [[nodiscard]] std::size_t step(std::size_t offset, bool forward, bool word) const {
    const auto size = m_block.text.size();
    if (!m_layout || m_block.text.empty()) {
      return forward ? size : 0;
    }
    // A formula drawn as math or an image is stepped over in one go.
    for (const auto& piece : m_pieces) {
      if (piece.whole && piece.begin < piece.end && (forward ? piece.begin : piece.end) == offset) {
        return forward ? piece.end : piece.begin;
      }
    }
    return std::min(fromLayout(m_layout->step(toLayout(offset, false), forward, word)), size);
  }

  // Marks [begin, end) of the text; `through` marks the line end too, as the selection runs on past the block.
  void select(std::size_t begin, std::size_t end, bool through) {
    std::vector<TextSelectionRect> rects;
    const float baseline = m_textY + m_label->baselineOffset();
    if (m_block.kind == md::BlockKind::Rule) {
      if (through || end > begin) {
        rects.push_back({0.0F, 0.0F, m_background->width(), m_height});
      }
    } else if (m_layout) {
      if (end > begin) {
        for (auto rect : m_layout->rects(toLayout(begin, false), toLayout(end, true))) {
          rect.x += originX();
          rect.y += baseline;
          rects.push_back(rect);
        }
      }
      if (through) {
        const auto at = caret(m_block.text.size());
        rects.push_back({at.x, at.y, kLineEndMark, at.height});
      }
    }
    m_marks->setRects(std::move(rects));
  }

private:
  struct ShapeKey {
    std::string text;
    TextFont font;
    float size, width, scale;
    std::uint64_t generation;
    bool operator==(const ShapeKey&) const = default;
  };

  // Lays the label out `wrap` wide from (m_textX, m_textY), moved right by `place` of the room it leaves, and
  // shapes its text for the caret and the selection.
  LayoutSize shape(Renderer& renderer, float wrap, float place) {
    fitFormulas(renderer);
    const auto size = measured(*m_label, renderer, LayoutConstraints::available(wrap, kFar));
    m_textX += std::floor(std::max(0.0F, wrap - size.width) * place);
    m_label->arrange(renderer, {.x = m_textX, .y = m_textY, .width = size.width, .height = size.height});
    const ShapeKey key{
        m_label->text(),          m_label->font(),        m_label->fontSize(),
        m_label->textWrapWidth(), renderer.renderScale(), renderer.textMetricsGeneration(),
    };
    if (m_key != key) {
      m_layout = renderer.makeTextSelectionLayout(
          m_label->text(), key.size, key.font, key.width, 0, TextAlign::Start, TextEllipsize::End, m_label->useMarkup()
      );
      m_key = key;
    }
    placeFormulas();
    return size;
  }

  // Where the label starts its text: layout x and caret x count from here.
  [[nodiscard]] float originX() const { return m_textX + m_label->textOriginX(); }

  // Where a text position falls in the drawn text. One inside something drawn whole goes to its start, or with
  // `late` to its end; `late` also puts a position where composing text stands after that text.
  [[nodiscard]] std::size_t toLayout(std::size_t offset, bool late) const {
    std::optional<std::size_t> found;
    for (const auto& piece : m_pieces) {
      if (offset < piece.begin || offset > piece.end) {
        continue;
      }
      if (!piece.whole) {
        found = piece.drawnBegin + (offset - piece.begin);
      } else if (offset == piece.begin && (piece.begin < piece.end || !late)) {
        found = piece.drawnBegin;
      } else if (offset == piece.end || late) {
        found = piece.drawnEnd;
      } else {
        found = piece.drawnBegin;
      }
      if (!late) {
        break;
      }
    }
    return found.value_or(m_pieces.empty() ? 0 : m_pieces.back().drawnEnd);
  }

  // The text position for a place in the drawn text: inside something drawn whole, its nearer end.
  [[nodiscard]] std::size_t fromLayout(std::size_t index) const {
    for (const auto& piece : m_pieces) {
      if (index < piece.drawnBegin || index > piece.drawnEnd) {
        continue;
      }
      if (!piece.whole) {
        return piece.begin + (index - piece.drawnBegin);
      }
      return index - piece.drawnBegin <= piece.drawnEnd - index ? piece.begin : piece.end;
    }
    return m_pieces.empty() ? 0 : m_pieces.back().end;
  }

  // The pictures of the block's images, under its text from `top`, each as wide as it is up to `wrap`. Returns
  // where they end.
  float placePictures(Renderer& renderer, MarkdownEditorSurface& surface, float wrap, float top) {
    std::size_t used = 0;
    for (const auto& span : m_block.spans) {
      const auto* pixels = span.style == md::Style::Image ? surface.picture(span.target) : nullptr;
      if (pixels == nullptr || pixels->width <= 0 || pixels->height <= 0) {
        continue;
      }
      if (used == m_pictures.size()) {
        auto image = std::make_unique<Image>();
        image->setRadius(Style::radiusSm);
        m_pictures.push_back({static_cast<Image*>(addChild(std::move(image))), nullptr});
      }
      auto& picture = m_pictures[used++];
      if (picture.pixels != pixels) {
        (void)picture.image->setSourceRaw(
            renderer, pixels->rgba.data(), pixels->rgba.size(), pixels->width, pixels->height, pixels->width * 4,
            PixmapFormat::RGBA
        );
        picture.pixels = pixels;
      }
      const auto natural = static_cast<float>(pixels->sourceWidth > 0 ? pixels->sourceWidth : pixels->width);
      float width = std::min(natural, wrap);
      float height = width * static_cast<float>(pixels->height) / static_cast<float>(pixels->width);
      if (height > kMaxPictureHeight) {
        width *= kMaxPictureHeight / height;
        height = kMaxPictureHeight;
      }
      top += kPictureGap;
      picture.image->setVisible(true);
      picture.image->arrange(
          renderer, {.x = m_textX, .y = top, .width = std::round(width), .height = std::round(height)}
      );
      top += std::round(height);
    }
    for (auto k = used; k < m_pictures.size(); ++k) {
      m_pictures[k].image->setVisible(false);
    }
    return top;
  }

  md::Block m_block;
  int m_number = 0;
  bool m_shown = false;
  std::string m_preedit;
  std::size_t m_preeditAt = 0;
  std::vector<std::size_t> m_open;
  std::vector<Piece> m_pieces;
  // An image's picture and the pixels it was given.
  struct Picture {
    Image* image = nullptr;
    const LoadedImageFile* pixels = nullptr;
  };
  std::vector<Picture> m_pictures;
  // The views of the formulas drawn stacked, and what stands for them in the text, in the order of the text.
  std::vector<MathView*> m_formulas;
  std::vector<Placeholder> m_placeholders;
  RectNode* m_background = nullptr;
  Marks* m_marks = nullptr;
  RectNode* m_rule = nullptr;
  Label* m_label = nullptr;
  Label* m_marker = nullptr;
  Glyph* m_box = nullptr;
  std::vector<RectNode*> m_bars;
  LayoutRect m_boxRect;
  float m_textX = 0.0F;
  float m_textY = 0.0F;
  float m_height = 0.0F;
  std::unique_ptr<TextSelectionLayout> m_layout;
  std::optional<ShapeKey> m_key;
};

MarkdownEditorSurface::MarkdownEditorSurface(md::Editor& editor) : m_editor(editor) {
  m_lines = static_cast<TableLines*>(addChild(std::make_unique<TableLines>()));
  m_caret = static_cast<RectNode*>(addChild(std::make_unique<RectNode>()));
  m_caret->setZIndex(1);
  m_caret->setVisible(false);
  m_caret->setStyle(filled(ColorRole::Primary));
  setFocusable(true);
  setRetainsFocusOnPointerRelease(true);
  setCapturesAllKeys(true);
  setAcceptedButtons(buttonMask(BTN_LEFT));
  setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
  setTextInputClient(this);
  setOnPress([this](const PointerData& pointer) { press(pointer); });
  setOnMotion([this](const PointerData& pointer) { drag(pointer); });
  setOnKeyDown([this](const KeyData& data) { key(data); });
  setOnFocusGain([this] { startBlink(); });
  setOnFocusLoss([this] {
    m_blink.stop();
    m_caret->setVisible(false);
  });
  m_paletteConn = paletteChanged().connect([this] {
    m_caret->setStyle(filled(ColorRole::Primary));
    m_dirty = true;
    markLayoutDirty();
  });
}

MarkdownEditorSurface::~MarkdownEditorSurface() {
  if (m_textInput != nullptr) {
    m_textInput->clearFocusedClient(this);
  }
}

void MarkdownEditorSurface::refresh() {
  m_dirty = true;
  markLayoutDirty();
  if (m_onReveal) {
    m_onReveal(*m_caret);
  }
}

std::optional<LayoutRect> MarkdownEditorSurface::blockRect(std::size_t block) const {
  if (block >= m_views.size() || m_views[block] == nullptr) {
    return std::nullopt;
  }
  const auto* view = m_views[block];
  return LayoutRect{.x = view->x(), .y = view->y(), .width = view->width(), .height = view->height()};
}

std::vector<const MathView*> MarkdownEditorSurface::stackedFormulas(std::size_t block) const {
  if (block >= m_views.size() || m_views[block] == nullptr) {
    return {};
  }
  return m_views[block]->stackedFormulas();
}

LayoutRect MarkdownEditorSurface::caretRect() const {
  return {.x = m_caret->x(), .y = m_caret->y(), .width = m_caret->width(), .height = m_caret->height()};
}

md::Position MarkdownEditorSurface::positionAt(float x, float y) const {
  if (m_rows.empty()) {
    return {};
  }
  std::size_t row = m_rows.size() - 1;
  for (std::size_t i = 0; i + 1 < m_rows.size(); ++i) {
    // Between two rows the nearer one takes the point.
    const float middle = (m_rows[i].bottom + m_rows[i + 1].top) / 2.0F;
    if (y < middle) {
      row = i;
      break;
    }
  }
  const auto block = blockAt(m_rows[row], x);
  const auto* view = m_views[block];
  return {block, view->indexAt(x - view->x(), y - view->y())};
}

std::size_t MarkdownEditorSurface::blockAt(const Row& row, float x) const {
  auto block = row.first;
  for (auto k = row.first + 1; k <= row.last; ++k) {
    if (x >= m_views[k]->x()) {
      block = k;
    }
  }
  return block;
}

std::size_t MarkdownEditorSurface::rowOf(std::size_t block) const {
  for (std::size_t i = 0; i < m_rows.size(); ++i) {
    if (block >= m_rows[i].first && block <= m_rows[i].last) {
      return i;
    }
  }
  return 0;
}

LayoutSize MarkdownEditorSurface::doMeasure(Renderer& renderer, const LayoutConstraints& constraints) {
  const float width = constraints.hasMaxWidth ? constraints.maxWidth : 480.0F;
  layoutViews(renderer, width);
  float height = 0.0F;
  if (!m_views.empty()) {
    height = m_views.back()->y() + m_views.back()->height();
  }
  return constraints.constrain({width, height});
}

void MarkdownEditorSurface::doArrange(Renderer& renderer, const LayoutRect& rect) {
  setPosition(rect.x, rect.y);
  if (m_dirty || m_relayout || rect.width != m_width || m_revision != m_editor.revision()) {
    layoutViews(renderer, rect.width);
  }
  float height = 0.0F;
  if (!m_views.empty()) {
    height = m_views.back()->y() + m_views.back()->height();
  }
  setSize(rect.width, std::max(rect.height, height));
}

const LoadedImageFile* MarkdownEditorSurface::picture(const std::string& target) {
  if (!m_loadPicture || target.empty()) {
    return nullptr;
  }
  if (const auto found = m_pictures.find(target); found != m_pictures.end()) {
    return found->second.get();
  }
  if (m_pictures.size() >= kMaxPictures) {
    return nullptr;
  }
  m_pictures.emplace(target, nullptr);
  m_loadPicture(target, [this, alive = std::weak_ptr<int>(m_alive), target](auto pixels) {
    if (alive.expired() || pixels == nullptr) {
      return;
    }
    m_pictures[target] = std::move(pixels);
    m_relayout = true;
    markLayoutDirty();
  });
  return m_pictures[target].get();
}

void MarkdownEditorSurface::doRebindRenderer(Renderer&) {
  m_dirty = true;
  markLayoutDirty();
}

void MarkdownEditorSurface::syncViews() {
  const auto& blocks = m_editor.blocks();
  const auto numbers = md::itemNumbers(blocks);
  const bool force = std::exchange(m_dirty, false);
  // Views keep the blocks they show: a block that moves keeps its shaped text.
  auto old = std::move(m_views);
  m_views.assign(blocks.size(), nullptr);
  constexpr std::size_t kLookAhead = 16;
  std::size_t from = 0;
  for (std::size_t i = 0; i < blocks.size() && !force; ++i) {
    for (auto k = from; k < old.size() && k < from + kLookAhead; ++k) {
      if (old[k] != nullptr && old[k]->shows(blocks[i], numbers[i])) {
        m_views[i] = std::exchange(old[k], nullptr);
        from = k + 1;
        break;
      }
    }
  }
  // Left over views take the blocks still without one, in order, before new ones are made.
  std::size_t spare = 0;
  for (auto*& view : m_views) {
    if (view != nullptr) {
      continue;
    }
    while (spare < old.size() && old[spare] == nullptr) {
      ++spare;
    }
    if (spare < old.size()) {
      view = std::exchange(old[spare], nullptr);
    } else {
      view = static_cast<BlockView*>(addChild(std::make_unique<BlockView>()));
    }
  }
  for (auto* view : old) {
    if (view != nullptr) {
      (void)removeChild(view);
    }
  }
  const auto caret = m_editor.selection().caret;
  m_open = {caret.block, openFormulas(blocks[caret.block], caret.offset)};
  for (std::size_t i = 0; i < blocks.size(); ++i) {
    const bool here = i == caret.block;
    m_views[i]->show(
        blocks[i], numbers[i], caret.offset, here ? std::string_view(m_preedit) : std::string_view(),
        here ? std::span<const std::size_t>(m_open.second) : std::span<const std::size_t>(), force
    );
  }
  m_revision = m_editor.revision();
}

void MarkdownEditorSurface::layoutViews(Renderer& renderer, float width) {
  m_relayout = false;
  syncViews();
  m_width = width;
  const auto& blocks = m_editor.blocks();
  m_rows.clear();
  std::vector<TextSelectionRect> lines;
  float y = 0.0F;
  for (std::size_t i = 0; i < m_views.size();) {
    float gap = 0.0F;
    std::vector<bool> barsUp;
    if (i > 0) {
      const auto& previous = blocks[i - 1];
      const auto& block = blocks[i];
      const auto shared = md::sharedContainers(previous, block);
      const bool tight = shared > 0 && list(previous.path[shared - 1]) && previous.path[shared - 1].tight;
      gap = block.kind == md::BlockKind::Heading    ? Style::spaceLg
          : previous.kind == md::BlockKind::Heading ? Style::spaceSm
          : tight                                   ? 3.0F
                                                    : 10.0F;
      for (std::size_t depth = 0; depth < block.path.size(); ++depth) {
        if (!list(block.path[depth])) {
          barsUp.push_back(depth < shared);
        }
      }
    }
    y += gap;
    if (blocks[i].kind == md::BlockKind::Cell) {
      const auto table = md::tableAt(blocks, i);
      y = layoutTable(renderer, table, width, y, gap, barsUp, lines);
      i = table.end;
      continue;
    }
    const float height = m_views[i]->layout(renderer, width, gap, barsUp, *this);
    m_views[i]->setPosition(0.0F, y);
    m_views[i]->setSize(width, height);
    m_rows.push_back({.first = i, .last = i, .top = y, .bottom = y + height});
    y += height;
    ++i;
  }
  m_lines->setRects(std::move(lines));
  m_shown = {};
  applySelection();
  placeCaret();
}

float MarkdownEditorSurface::layoutTable(
    Renderer& renderer, const md::TableSpan& table, float width, float top, float gap, const std::vector<bool>& barsUp,
    std::vector<TextSelectionRect>& lines
) {
  const auto& first = m_editor.blocks()[table.begin];
  float x = 0.0F;
  std::vector<float> bars;
  for (const auto& container : first.path) {
    if (list(container)) {
      x += kListIndent;
    } else {
      bars.push_back(x + 2.0F);
      x += kQuoteIndent;
    }
  }
  const auto columns = static_cast<std::size_t>(table.columns);
  std::vector<float> natural(columns, 0.0F);
  for (auto k = table.begin; k < table.end; ++k) {
    auto& widest = natural[(k - table.begin) % columns];
    widest = std::max(widest, m_views[k]->naturalWidth(renderer));
  }
  const auto widths = columnWidths(std::move(natural), std::max(kMinColumn, width - x - kRightPad));
  float y = std::round(top);
  for (auto k = table.begin; k < table.end; k += columns) {
    float height = 0.0F;
    for (std::size_t c = 0; c < columns; ++c) {
      height = std::max(height, m_views[k + c]->layoutCell(renderer, widths[c]));
    }
    height = std::ceil(height);
    float left = x;
    for (std::size_t c = 0; c < columns; ++c) {
      auto* view = m_views[k + c];
      view->setRowHeight(widths[c], height);
      view->setPosition(left, y);
      view->setSize(widths[c], height);
      left += widths[c];
    }
    m_rows.push_back({.first = k, .last = k + columns - 1, .top = y, .bottom = y + height});
    lines.push_back({.x = x, .y = y, .width = left - x, .height = kGridLine});
    y += height;
  }
  float tableWidth = 0.0F;
  for (const auto column : widths) {
    tableWidth += column;
  }
  const float bottom = y;
  lines.push_back({.x = x, .y = bottom - kGridLine, .width = tableWidth, .height = kGridLine});
  float edge = x;
  lines.push_back({.x = edge, .y = std::round(top), .width = kGridLine, .height = bottom - std::round(top)});
  for (const auto column : widths) {
    edge += column;
    lines.push_back(
        {.x = edge - kGridLine, .y = std::round(top), .width = kGridLine, .height = bottom - std::round(top)}
    );
  }
  for (std::size_t i = 0; i < bars.size(); ++i) {
    const bool up = i < barsUp.size() && barsUp[i];
    lines.push_back(
        {.x = bars[i], .y = top - (up ? gap : 0.0F), .width = kQuoteBar, .height = bottom - top + (up ? gap : 0.0F)}
    );
  }
  return bottom;
}

void MarkdownEditorSurface::placeCaret() {
  const auto caret = m_editor.selection().caret;
  if (caret.block >= m_views.size()) {
    m_caret->setVisible(false);
    return;
  }
  const auto* view = m_views[caret.block];
  const auto rect = view->caret(caret.offset);
  m_caret->setPosition(view->x() + rect.x, view->y() + rect.y);
  m_caret->setSize(rect.width, rect.height);
  m_caret->setVisible(focused() && m_caretOn);
}

void MarkdownEditorSurface::applySelection() {
  const auto& selection = m_editor.selection();
  if (selection == m_shown) {
    return;
  }
  m_shown = selection;
  const auto begin = selection.begin();
  const auto end = selection.end();
  for (std::size_t i = 0; i < m_views.size(); ++i) {
    if (selection.empty() || i < begin.block || i > end.block) {
      m_views[i]->select(0, 0, false);
      continue;
    }
    const auto from = i == begin.block ? begin.offset : 0;
    const auto to = i == end.block ? end.offset : m_views[i]->block().text.size();
    m_views[i]->select(from, to, i < end.block);
  }
}

void MarkdownEditorSurface::edited() {
  m_goalX.reset();
  if (m_textInput != nullptr) {
    m_textInput->notifyClientStateChanged(this, TextInputChangeCause::Other);
  }
  refresh();
  startBlink();
  if (m_onChanged) {
    m_onChanged();
  }
}

void MarkdownEditorSurface::moved() {
  if (m_textInput != nullptr) {
    m_textInput->notifyClientStateChanged(this, TextInputChangeCause::Other);
  }
  const auto caret = m_editor.selection().caret;
  const auto open = openFormulas(m_editor.caretBlock(), caret.offset);
  const bool reopened =
      (!open.empty() || !m_open.second.empty()) && (caret.block != m_open.first || open != m_open.second);
  if (m_revision != m_editor.revision() || !m_preedit.empty() || reopened) {
    // A formula the caret goes into is drawn as written, and one it leaves as math again.
    m_dirty = m_dirty || !m_preedit.empty();
    m_relayout = true;
    markLayoutDirty();
  } else {
    applySelection();
    placeCaret();
  }
  if (m_onReveal) {
    m_onReveal(*m_caret);
  }
  startBlink();
  if (m_onChanged) {
    m_onChanged();
  }
}

void MarkdownEditorSurface::startBlink() {
  m_caretOn = true;
  m_caret->setVisible(focused());
  if (!focused()) {
    m_blink.stop();
    return;
  }
  m_blink.startRepeating(kBlinkInterval, [this] {
    m_caretOn = !m_caretOn;
    m_caret->setVisible(focused() && m_caretOn);
  });
}

void MarkdownEditorSurface::press(const PointerData& pointer) {
  if (!pointer.pressed || m_views.empty()) {
    return;
  }
  const bool again = m_clicks > 0
      && pointer.time - m_lastPress < kMultiClickMs
      && std::abs(pointer.localX - m_pressX) < kMultiClickSlop
      && std::abs(pointer.localY - m_pressY) < kMultiClickSlop;
  m_clicks = again ? std::min(m_clicks + 1, 3) : 1;
  m_lastPress = pointer.time;
  m_pressX = pointer.localX;
  m_pressY = pointer.localY;
  m_preedit.clear();
  m_goalX.reset();
  const auto at = positionAt(pointer.localX, pointer.localY);
  const auto* view = m_views[at.block];
  if (m_clicks == 1 && !m_locked && view->boxHit(pointer.localX - view->x(), pointer.localY - view->y())) {
    m_editor.setChecked(at.block, !view->block().checked);
    edited();
    return;
  }
  if (m_clicks == 2) {
    const auto& text = view->block().text;
    const auto end = at.offset < text.size() ? view->step(at.offset, true, true) : at.offset;
    const auto begin = end > 0 ? view->step(end, false, true) : 0;
    m_editor.select({{at.block, begin}, {at.block, end}});
  } else if (m_clicks == 3) {
    m_editor.select({{at.block, 0}, {at.block, view->block().text.size()}});
  } else {
    m_editor.select(at);
  }
  m_dragAnchor = m_editor.selection().anchor;
  moved();
}

void MarkdownEditorSurface::drag(const PointerData& pointer) {
  if (!pressed() || m_clicks != 1 || m_views.empty()) {
    return;
  }
  const auto at = positionAt(pointer.localX, pointer.localY);
  if (at != m_editor.selection().caret) {
    m_editor.select({m_dragAnchor, at});
    moved();
  }
}

md::Position MarkdownEditorSurface::stepped(md::Position from, bool forward, bool word) const {
  const auto& blocks = m_editor.blocks();
  const auto size = blocks[from.block].text.size();
  if (forward) {
    if (from.offset < size) {
      return {from.block, m_views[from.block]->step(from.offset, true, word)};
    }
    return from.block + 1 < blocks.size() ? md::Position{from.block + 1, 0} : from;
  }
  if (from.offset > 0) {
    return {from.block, m_views[from.block]->step(from.offset, false, word)};
  }
  return from.block > 0 ? md::Position{from.block - 1, blocks[from.block - 1].text.size()} : from;
}

std::optional<md::Position> MarkdownEditorSurface::lineMove(int direction) {
  const auto caret = m_editor.selection().caret;
  const auto* view = m_views[caret.block];
  const auto rect = view->caret(caret.offset);
  const float goal = m_goalX.value_or(view->x() + rect.x);
  const int line = view->line(caret.offset);
  m_goalX = goal;
  if (direction < 0 && line > 0) {
    return md::Position{caret.block, view->indexAt(goal - view->x(), rect.y - 1.0F)};
  }
  if (direction > 0 && line + 1 < view->lines()) {
    return md::Position{caret.block, view->indexAt(goal - view->x(), rect.y + rect.height + 1.0F)};
  }
  // The row above or below, and in it the block or cell under the x the move keeps.
  const auto row = rowOf(caret.block);
  if (direction < 0 && row == 0) {
    return md::Position{0, 0};
  }
  if (direction > 0 && row + 1 >= m_rows.size()) {
    return md::Position{caret.block, view->block().text.size()};
  }
  const auto block = blockAt(m_rows[direction < 0 ? row - 1 : row + 1], goal);
  view = m_views[block];
  float y = 0.0F;
  if (direction < 0) {
    y = view->caret(view->block().text.size()).y + 1.0F;
  } else {
    const auto first = view->caret(0);
    y = first.y + first.height / 2.0F;
  }
  return md::Position{block, view->indexAt(goal - view->x(), y)};
}

md::Position MarkdownEditorSurface::lineEdge(bool end) const {
  const auto caret = m_editor.selection().caret;
  const auto* view = m_views[caret.block];
  const auto rect = view->caret(caret.offset);
  return {caret.block, view->indexAt(end ? kFar : -kFar, rect.y + rect.height / 2.0F)};
}

void MarkdownEditorSurface::moveTo(md::Position caret, bool extend) {
  m_preedit.clear();
  m_editor.select({extend ? m_editor.selection().anchor : caret, caret});
  moved();
}

void MarkdownEditorSurface::copy(bool cut) {
  if (m_editor.selection().empty()) {
    return;
  }
  if (auto* clipboard = Input::textClipboard(); clipboard != nullptr) {
    clipboard->setClipboardText(m_editor.copy());
  }
  if (cut) {
    m_editor.eraseSelection();
    edited();
  }
}

void MarkdownEditorSurface::paste() {
  auto* clipboard = Input::textClipboard();
  if (clipboard == nullptr) {
    return;
  }
  clipboard->requestClipboardText([this, alive = std::weak_ptr(m_alive)](std::optional<std::string> text) {
    if (alive.expired() || !text || text->empty()) {
      return;
    }
    m_preedit.clear();
    m_editor.paste(*text);
    edited();
  });
}

bool MarkdownEditorSurface::shortcut(std::uint32_t sym, std::uint32_t modifiers) {
  const bool shift = (modifiers & KeyMod::Shift) != 0;
  if ((modifiers & KeyMod::Ctrl) == 0 || (modifiers & KeyMod::Alt) != 0) {
    return false;
  }
  const auto letter = sym >= XKB_KEY_A && sym <= XKB_KEY_Z ? sym - XKB_KEY_A + XKB_KEY_a : sym;
  // Copy and Select all still work while a save runs.
  if (m_locked && letter != XKB_KEY_a && letter != XKB_KEY_c) {
    return true;
  }
  const auto toggle = [this](md::Style style) {
    m_editor.toggle(style);
    edited();
    return true;
  };
  switch (letter) {
  case XKB_KEY_a:
    m_editor.selectAll();
    moved();
    return true;
  case XKB_KEY_c:
    copy(false);
    return true;
  case XKB_KEY_x:
    if (shift) {
      return toggle(md::Style::Strike);
    }
    copy(true);
    return true;
  case XKB_KEY_v:
    paste();
    return true;
  case XKB_KEY_z:
    if (shift ? m_editor.redo() : m_editor.undo()) {
      edited();
    }
    return true;
  case XKB_KEY_y:
    if (m_editor.redo()) {
      edited();
    }
    return true;
  case XKB_KEY_b:
    return toggle(md::Style::Bold);
  case XKB_KEY_i:
    return toggle(md::Style::Italic);
  case XKB_KEY_e:
    return toggle(md::Style::Code);
  case XKB_KEY_m:
    return toggle(md::Style::Math);
  default:
    break;
  }
  if (sym >= XKB_KEY_0 && sym <= XKB_KEY_6 && !shift) {
    m_editor.setHeading(static_cast<int>(sym - XKB_KEY_0));
    edited();
    return true;
  }
  return false;
}

void MarkdownEditorSurface::key(const KeyData& data) {
  if (m_views.empty() || (m_onShortcut && m_onShortcut(data.sym, data.modifiers)) || data.preedit) {
    return;
  }
  if (shortcut(data.sym, data.modifiers)) {
    return;
  }
  const bool editing = data.sym == XKB_KEY_BackSpace
      || data.sym == XKB_KEY_Delete
      || data.sym == XKB_KEY_KP_Delete
      || data.sym == XKB_KEY_Return
      || data.sym == XKB_KEY_KP_Enter
      || data.sym == XKB_KEY_Tab
      || data.sym == XKB_KEY_ISO_Left_Tab
      || (data.utf32 >= 0x20U && data.utf32 != 0x7FU);
  const bool navigating = data.sym == XKB_KEY_Left
      || data.sym == XKB_KEY_Right
      || data.sym == XKB_KEY_Up
      || data.sym == XKB_KEY_Down
      || data.sym == XKB_KEY_Page_Up
      || data.sym == XKB_KEY_Page_Down
      || data.sym == XKB_KEY_Home
      || data.sym == XKB_KEY_End;
  if (m_locked && editing && !navigating) {
    return;
  }
  const bool shift = (data.modifiers & KeyMod::Shift) != 0;
  const bool ctrl = (data.modifiers & KeyMod::Ctrl) != 0;
  const bool alt = (data.modifiers & KeyMod::Alt) != 0;
  const auto& selection = m_editor.selection();
  const auto caret = selection.caret;
  const bool vertical = data.sym == XKB_KEY_Up
      || data.sym == XKB_KEY_Down
      || data.sym == XKB_KEY_Page_Up
      || data.sym == XKB_KEY_Page_Down;
  if (!vertical) {
    m_goalX.reset();
  }
  switch (data.sym) {
  case XKB_KEY_Left:
  case XKB_KEY_Right: {
    const bool forward = data.sym == XKB_KEY_Right;
    if (!shift && !selection.empty() && !ctrl) {
      moveTo(forward ? selection.end() : selection.begin(), false);
    } else {
      moveTo(stepped(caret, forward, ctrl), shift);
    }
    return;
  }
  case XKB_KEY_Up:
  case XKB_KEY_Down:
  case XKB_KEY_Page_Up:
  case XKB_KEY_Page_Down: {
    const int direction = data.sym == XKB_KEY_Up || data.sym == XKB_KEY_Page_Up ? -1 : 1;
    const int count = data.sym == XKB_KEY_Up || data.sym == XKB_KEY_Down ? 1 : kPageLines;
    const auto anchor = selection.anchor;
    m_preedit.clear();
    // Each line move starts where the last one ended; Up and Down keep the x they began at.
    for (int i = 0; i < count; ++i) {
      const auto next = lineMove(direction);
      if (!next || *next == m_editor.selection().caret) {
        break;
      }
      m_editor.select({anchor, *next});
    }
    const auto goal = m_goalX;
    m_editor.select({shift ? anchor : m_editor.selection().caret, m_editor.selection().caret});
    moved();
    m_goalX = goal;
    return;
  }
  case XKB_KEY_Home:
  case XKB_KEY_End: {
    const bool end = data.sym == XKB_KEY_End;
    if (ctrl) {
      const auto last = m_editor.blocks().size() - 1;
      moveTo(end ? md::Position{last, m_editor.blocks()[last].text.size()} : md::Position{}, shift);
    } else {
      moveTo(lineEdge(end), shift);
    }
    return;
  }
  case XKB_KEY_BackSpace:
    m_preedit.clear();
    m_editor.backspace(caret.offset > 0 ? m_views[caret.block]->step(caret.offset, false, ctrl) : 0);
    edited();
    return;
  case XKB_KEY_Delete:
  case XKB_KEY_KP_Delete:
    m_preedit.clear();
    m_editor.deleteForward(
        caret.offset < m_editor.caretBlock().text.size() ? m_views[caret.block]->step(caret.offset, true, ctrl)
                                                         : caret.offset
    );
    edited();
    return;
  case XKB_KEY_Return:
  case XKB_KEY_KP_Enter:
    m_preedit.clear();
    if (shift) {
      m_editor.lineBreak();
    } else {
      m_editor.enter();
    }
    edited();
    return;
  case XKB_KEY_Tab:
  case XKB_KEY_ISO_Left_Tab: {
    const bool back = shift || data.sym == XKB_KEY_ISO_Left_Tab;
    if (m_editor.inTable()) {
      // Tab goes from cell to cell, adding a row after the last.
      m_preedit.clear();
      const auto revision = m_editor.revision();
      (void)m_editor.nextCell(back);
      if (m_editor.revision() != revision) {
        edited();
      } else {
        moved();
      }
      return;
    }
    if (back ? m_editor.outdent() : m_editor.indent()) {
      edited();
    }
    return;
  }
  default:
    break;
  }
  if (data.utf32 >= 0x20U && data.utf32 != 0x7FU && !ctrl && !alt) {
    std::array<gchar, 6> utf8{};
    const auto length = g_unichar_to_utf8(static_cast<gunichar>(data.utf32), utf8.data());
    m_preedit.clear();
    m_editor.type(std::string_view(utf8.data(), static_cast<std::size_t>(length)));
    edited();
  }
}

TextInputState MarkdownEditorSurface::textInputState() const {
  const auto& selection = m_editor.selection();
  const auto& text = m_editor.caretBlock().text;
  const auto cursor = selection.caret.offset;
  const auto anchor = selection.anchor.block == selection.caret.block ? selection.anchor.offset : cursor;
  float x = 0.0F;
  float y = 0.0F;
  Node::absolutePosition(m_caret, x, y);
  return TextInputState{
      .surroundingText = text,
      .cursor = static_cast<std::int32_t>(cursor),
      .anchor = static_cast<std::int32_t>(anchor),
      .cursorRectX = static_cast<std::int32_t>(std::round(x)),
      .cursorRectY = static_cast<std::int32_t>(std::round(y)),
      .cursorRectWidth = static_cast<std::int32_t>(std::max(1.0F, std::round(m_caret->width()))),
      .cursorRectHeight = static_cast<std::int32_t>(std::max(1.0F, std::round(m_caret->height()))),
  };
}

void MarkdownEditorSurface::textInputApplyEdit(const TextInputEdit& edit) {
  m_preedit.clear();
  if (m_locked) {
    m_dirty = true;
    markLayoutDirty();
    return;
  }
  if (edit.hasDelete && (edit.deleteBeforeLength > 0 || edit.deleteAfterLength > 0)) {
    const auto caret = m_editor.selection().caret;
    const auto& text = m_editor.caretBlock().text;
    auto from = caret.offset - std::min<std::size_t>(edit.deleteBeforeLength, caret.offset);
    auto to = std::min(text.size(), caret.offset + edit.deleteAfterLength);
    while (from > 0 && (static_cast<unsigned char>(text[from]) & 0xC0U) == 0x80U) {
      --from;
    }
    while (to < text.size() && (static_cast<unsigned char>(text[to]) & 0xC0U) == 0x80U) {
      ++to;
    }
    if (from < to) {
      m_editor.select({{caret.block, from}, {caret.block, to}});
      m_editor.eraseSelection();
    }
  }
  if (edit.hasCommitText && !edit.commitText.empty()) {
    m_editor.type(edit.commitText);
  }
  if (edit.hasPreedit) {
    m_preedit = edit.preeditText;
  }
  m_goalX.reset();
  m_dirty = true;
  markLayoutDirty();
  if (m_onReveal) {
    m_onReveal(*m_caret);
  }
  startBlink();
  if (m_onChanged) {
    m_onChanged();
  }
}

void MarkdownEditorSurface::textInputResetPreedit() {
  if (!m_preedit.empty()) {
    m_preedit.clear();
    m_dirty = true;
    markLayoutDirty();
  }
}

void MarkdownEditorSurface::textInputActivated(TextInputService& service) { m_textInput = &service; }

void MarkdownEditorSurface::textInputDeactivated(TextInputService& service) {
  if (m_textInput == &service) {
    m_textInput = nullptr;
  }
}

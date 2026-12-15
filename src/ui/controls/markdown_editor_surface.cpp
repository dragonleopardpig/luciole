#include "ui/controls/markdown_editor_surface.h"

#include "core/input/key_modifiers.h"
#include "core/text_clipboard.h"
#include "cursor-shape-v1-client-protocol.h"
#include "render/backend/render_backend.h"
#include "render/core/color.h"
#include "render/core/renderer.h"
#include "render/scene/custom_draw_node.h"
#include "render/scene/rect_node.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/text_input_service.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace md = luciole::markdown;

namespace {
  constexpr float kQuoteIndent = 18.0F;
  constexpr float kQuoteBar = 3.0F;
  constexpr float kListIndent = 26.0F;
  constexpr float kRightPad = 4.0F;
  constexpr float kCodePad = 8.0F;
  constexpr float kRuleHeight = 22.0F;
  constexpr float kCaretWidth = 2.0F;
  constexpr float kBoxSize = 16.0F;
  constexpr float kLineEndMark = 6.0F;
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

  // Pango markup for a styled block: each run between style edges in one span carrying all its styles, and the
  // input method's composing text underlined at `preeditAt`.
  std::string markup(const md::Block& block, std::size_t preeditAt, std::string_view preedit) {
    const auto& text = block.text;
    std::vector<std::size_t> edges{0, text.size()};
    for (const auto& span : block.spans) {
      edges.push_back(std::min(span.begin, text.size()));
      edges.push_back(std::min(span.end, text.size()));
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
    std::string out;
    const auto composing = [&](std::size_t at) {
      if (!preedit.empty() && at == preeditAt) {
        out.append(R"(<span underline="single">)").append(escaped(preedit)).append("</span>");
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
      const auto part = escaped(std::string_view(text).substr(begin, end - begin));
      if (attributes.empty()) {
        out += part;
      } else {
        out.append("<span").append(attributes).append(">").append(part).append("</span>");
      }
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
} // namespace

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

  void show(const md::Block& block, int number, std::size_t preeditAt, std::string_view preedit, bool force) {
    auto plain = block;
    plain.chunk = 0;
    if (!force
        && m_shown
        && plain == m_block
        && number == m_number
        && preedit == m_preedit
        && preeditAt == m_preeditAt) {
      return;
    }
    m_shown = true;
    m_block = std::move(plain);
    m_number = number;
    m_preedit = preedit;
    m_preeditAt = std::min(preeditAt, m_block.text.size());
    m_layout.reset();
    m_key.reset();
    const auto kind = m_block.kind;
    const bool plainText = kind == md::BlockKind::CodeBlock || kind == md::BlockKind::Raw;
    m_label->setVisible(kind != md::BlockKind::Rule);
    m_label->setUseMarkup(!plainText);
    m_label->setFontFamily(plainText ? "monospace" : "");
    m_label->setFontSize(
        kind == md::BlockKind::Heading ? headingSize(m_block.level)
            : plainText                ? Style::fontSizeBody * 0.93F
                                       : Style::fontSizeBody
    );
    m_label->setFontWeight(kind == md::BlockKind::Heading ? FontWeight::Bold : FontWeight::Normal);
    m_label->setColor(
        colorSpecFromRole(kind == md::BlockKind::Raw ? ColorRole::OnSurfaceVariant : ColorRole::OnSurface)
    );
    std::string shown;
    if (plainText) {
      shown = m_block.text;
      shown.insert(m_preeditAt, m_preedit);
    } else {
      shown = markup(m_block, m_preeditAt, m_preedit);
    }
    if (m_block.text.empty() && m_preedit.empty()) {
      shown = kEmptyLine;
    }
    m_label->setText(shown);
    m_background->setVisible(plainText);
    m_rule->setVisible(kind == md::BlockKind::Rule);
    const auto depth = md::itemDepth(m_block);
    const bool item = depth >= 0 && !m_block.continues;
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

  void restyle() {
    m_background->setStyle(filled(
        m_block.kind == md::BlockKind::Raw ? ColorRole::SurfaceContainer : ColorRole::SurfaceContainerHigh,
        Style::radiusSm
    ));
    m_rule->setStyle(filled(ColorRole::OutlineVariant));
    for (auto* bar : m_bars) {
      bar->setStyle(filled(ColorRole::OutlineVariant, kQuoteBar / 2.0F));
    }
  }

  // Lays the block out `width` wide; `barsUp` says which quote bars reach up through the gap above. Returns the
  // height.
  float layout(Renderer& renderer, float width, float gap, const std::vector<bool>& barsUp) {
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
      const auto size = measured(*m_label, renderer, LayoutConstraints::available(wrap, kFar));
      m_label->arrange(renderer, {.x = m_textX, .y = m_textY, .width = size.width, .height = size.height});
      m_height = m_textY + size.height + (code ? kCodePad : 0.0F);
      const ShapeKey key{
          m_label->text(),          m_label->font(),        m_label->fontSize(),
          m_label->textWrapWidth(), renderer.renderScale(), renderer.textMetricsGeneration(),
      };
      if (m_key != key) {
        m_layout = renderer.makeTextSelectionLayout(
            m_label->text(), key.size, key.font, key.width, 0, TextAlign::Start, TextEllipsize::End,
            m_label->useMarkup()
        );
        m_key = key;
      }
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

  [[nodiscard]] const md::Block& block() const { return m_block; }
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
        for (auto rect : m_layout->rects(toLayout(begin, false), toLayout(end, false))) {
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

  // Where the label starts its text: layout x and caret x count from here.
  [[nodiscard]] float originX() const { return m_textX + m_label->textOriginX(); }

  // Offsets in the block's text and in the drawn text, which holds the composing text at the caret.
  [[nodiscard]] std::size_t toLayout(std::size_t offset, bool caret) const {
    if (m_block.text.empty() && m_preedit.empty()) {
      return 0;
    }
    if (m_preedit.empty() || offset < m_preeditAt) {
      return offset;
    }
    return offset == m_preeditAt && !caret ? offset : offset + m_preedit.size();
  }

  [[nodiscard]] std::size_t fromLayout(std::size_t index) const {
    if (m_block.text.empty() && m_preedit.empty()) {
      return 0;
    }
    if (m_preedit.empty() || index <= m_preeditAt) {
      return std::min(index, m_block.text.size());
    }
    return index < m_preeditAt + m_preedit.size() ? m_preeditAt : index - m_preedit.size();
  }

  md::Block m_block;
  int m_number = 0;
  bool m_shown = false;
  std::string m_preedit;
  std::size_t m_preeditAt = 0;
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

LayoutRect MarkdownEditorSurface::caretRect() const {
  return {.x = m_caret->x(), .y = m_caret->y(), .width = m_caret->width(), .height = m_caret->height()};
}

md::Position MarkdownEditorSurface::positionAt(float x, float y) const {
  if (m_views.empty()) {
    return {};
  }
  std::size_t block = m_views.size() - 1;
  for (std::size_t i = 0; i + 1 < m_views.size(); ++i) {
    // Between two blocks the nearer one takes the point.
    const float middle = (m_views[i]->y() + m_views[i]->height() + m_views[i + 1]->y()) / 2.0F;
    if (y < middle) {
      block = i;
      break;
    }
  }
  const auto* view = m_views[block];
  return {block, view->indexAt(x - view->x(), y - view->y())};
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
  if (m_dirty || rect.width != m_width || m_revision != m_editor.revision()) {
    layoutViews(renderer, rect.width);
  }
  float height = 0.0F;
  if (!m_views.empty()) {
    height = m_views.back()->y() + m_views.back()->height();
  }
  setSize(rect.width, std::max(rect.height, height));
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
  for (std::size_t i = 0; i < blocks.size(); ++i) {
    m_views[i]->show(
        blocks[i], numbers[i], caret.offset, i == caret.block ? std::string_view(m_preedit) : std::string_view(), force
    );
  }
  m_revision = m_editor.revision();
}

void MarkdownEditorSurface::layoutViews(Renderer& renderer, float width) {
  syncViews();
  m_width = width;
  const auto& blocks = m_editor.blocks();
  float y = 0.0F;
  for (std::size_t i = 0; i < m_views.size(); ++i) {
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
    const float height = m_views[i]->layout(renderer, width, gap, barsUp);
    m_views[i]->setPosition(0.0F, y);
    m_views[i]->setSize(width, height);
    y += height;
  }
  m_shown = {};
  applySelection();
  placeCaret();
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
  if (m_revision != m_editor.revision() || !m_preedit.empty()) {
    m_dirty = m_dirty || !m_preedit.empty();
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
  auto block = caret.block;
  const auto* view = m_views[block];
  const auto rect = view->caret(caret.offset);
  const float goal = m_goalX.value_or(view->x() + rect.x);
  const int line = view->line(caret.offset);
  float y = 0.0F;
  if (direction < 0 && line > 0) {
    y = rect.y - 1.0F;
  } else if (direction > 0 && line + 1 < view->lines()) {
    y = rect.y + rect.height + 1.0F;
  } else if (direction < 0) {
    if (block == 0) {
      return md::Position{0, 0};
    }
    view = m_views[--block];
    y = view->caret(view->block().text.size()).y + 1.0F;
  } else {
    if (block + 1 == m_views.size()) {
      return md::Position{block, view->block().text.size()};
    }
    view = m_views[++block];
    const auto first = view->caret(0);
    y = first.y + first.height / 2.0F;
  }
  m_goalX = goal;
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

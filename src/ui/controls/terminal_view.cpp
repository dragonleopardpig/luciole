#include "ui/controls/terminal_view.h"

#include "core/input/key_modifiers.h"
#include "core/text_clipboard.h"
#include "cursor-shape-v1-client-protocol.h"
#include "i18n/i18n.h"
#include "platform/terminal_pty.h"
#include "render/core/renderer.h"
#include "render/scene/rect_node.h"
#include "render/scene/text_node.h"
#include "ui/palette.h"
#include "ui/strata_palettes.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <ghostty/vt.h>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

namespace {
  constexpr float kPadding = 6.0F, kFontSize = 13.0F;
  constexpr auto kFeatures = "liga=0,clig=0,calt=0";
  constexpr std::size_t kPasteLimit = 1U << 19;

  Color color(GhosttyColorRgb rgb) { return rgba(colorByte(rgb.r), colorByte(rgb.g), colorByte(rgb.b)); }
  GhosttyColorRgb color(Color value) {
    return {
        static_cast<std::uint8_t>(value.r * 255.0F), static_cast<std::uint8_t>(value.g * 255.0F),
        static_cast<std::uint8_t>(value.b * 255.0F)
    };
  }

  void fill(RectNode& node, Color value) {
    RoundedRectStyle style{};
    style.fill = value;
    node.setStyle(style);
  }

  GhosttyMods mods(std::uint32_t keys) {
    return static_cast<GhosttyMods>(
        ((keys & KeyMod::Shift) ? GHOSTTY_MODS_SHIFT : 0)
        | ((keys & KeyMod::Ctrl) ? GHOSTTY_MODS_CTRL : 0)
        | ((keys & KeyMod::Alt) ? GHOSTTY_MODS_ALT : 0)
        | ((keys & KeyMod::Super) ? GHOSTTY_MODS_SUPER : 0)
    );
  }

  GhosttyKey ghosttyKey(std::uint32_t sym) {
    sym = xkb_keysym_to_lower(sym);
    if (sym >= XKB_KEY_a && sym <= XKB_KEY_z) {
      return static_cast<GhosttyKey>(GHOSTTY_KEY_A + sym - XKB_KEY_a);
    }
    if (sym >= XKB_KEY_0 && sym <= XKB_KEY_9) {
      return static_cast<GhosttyKey>(GHOSTTY_KEY_DIGIT_0 + sym - XKB_KEY_0);
    }
    if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F24) {
      return static_cast<GhosttyKey>(GHOSTTY_KEY_F1 + sym - XKB_KEY_F1);
    }
    if (sym >= XKB_KEY_KP_0 && sym <= XKB_KEY_KP_9) {
      return static_cast<GhosttyKey>(GHOSTTY_KEY_NUMPAD_0 + sym - XKB_KEY_KP_0);
    }
    switch (sym) {
    case XKB_KEY_Escape:
      return GHOSTTY_KEY_ESCAPE;
    case XKB_KEY_Return:
      return GHOSTTY_KEY_ENTER;
    case XKB_KEY_KP_Enter:
      return GHOSTTY_KEY_NUMPAD_ENTER;
    case XKB_KEY_BackSpace:
      return GHOSTTY_KEY_BACKSPACE;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
      return GHOSTTY_KEY_TAB;
    case XKB_KEY_Up:
    case XKB_KEY_KP_Up:
      return GHOSTTY_KEY_ARROW_UP;
    case XKB_KEY_Down:
    case XKB_KEY_KP_Down:
      return GHOSTTY_KEY_ARROW_DOWN;
    case XKB_KEY_Left:
    case XKB_KEY_KP_Left:
      return GHOSTTY_KEY_ARROW_LEFT;
    case XKB_KEY_Right:
    case XKB_KEY_KP_Right:
      return GHOSTTY_KEY_ARROW_RIGHT;
    case XKB_KEY_Home:
    case XKB_KEY_KP_Home:
      return GHOSTTY_KEY_HOME;
    case XKB_KEY_End:
    case XKB_KEY_KP_End:
      return GHOSTTY_KEY_END;
    case XKB_KEY_Page_Up:
    case XKB_KEY_KP_Page_Up:
      return GHOSTTY_KEY_PAGE_UP;
    case XKB_KEY_Page_Down:
    case XKB_KEY_KP_Page_Down:
      return GHOSTTY_KEY_PAGE_DOWN;
    case XKB_KEY_Insert:
    case XKB_KEY_KP_Insert:
      return GHOSTTY_KEY_INSERT;
    case XKB_KEY_Delete:
    case XKB_KEY_KP_Delete:
      return GHOSTTY_KEY_DELETE;
    case XKB_KEY_space:
      return GHOSTTY_KEY_SPACE;
    case XKB_KEY_bracketleft:
      return GHOSTTY_KEY_BRACKET_LEFT;
    case XKB_KEY_bracketright:
      return GHOSTTY_KEY_BRACKET_RIGHT;
    case XKB_KEY_backslash:
      return GHOSTTY_KEY_BACKSLASH;
    case XKB_KEY_minus:
    case XKB_KEY_underscore:
      return GHOSTTY_KEY_MINUS;
    case XKB_KEY_slash:
      return GHOSTTY_KEY_SLASH;
    case XKB_KEY_period:
      return GHOSTTY_KEY_PERIOD;
    case XKB_KEY_comma:
      return GHOSTTY_KEY_COMMA;
    case XKB_KEY_equal:
      return GHOSTTY_KEY_EQUAL;
    case XKB_KEY_semicolon:
      return GHOSTTY_KEY_SEMICOLON;
    case XKB_KEY_apostrophe:
      return GHOSTTY_KEY_QUOTE;
    case XKB_KEY_grave:
      return GHOSTTY_KEY_BACKQUOTE;
    default:
      return GHOSTTY_KEY_UNIDENTIFIED;
    }
  }

  struct Run {
    Color foreground, background;
    bool bold, underline;
    int column, cells = 0;
    std::string text;
    bool operator==(const Run&) const = default;
  };

  struct Row {
    Node* node;
    std::vector<Run> runs;
  };

  template <typename T, void (*Destroy)(T)>
  using GhosttyPtr = std::unique_ptr<std::remove_pointer_t<T>, decltype(Destroy)>;

  template <typename T, void (*Destroy)(T), typename Create, typename... Args>
  GhosttyPtr<T, Destroy> makeGhostty(Create create, Args... args) {
    T handle = nullptr;
    create(nullptr, args..., &handle);
    return {handle, Destroy};
  }
} // namespace

struct luciole::TerminalView::State {
  TerminalView& view;
  TextClipboard& clipboard;
  Actions actions;
  TerminalSize size;
  float cellWidth = 8.0F, cellHeight = 17.0F, baseline = 13.0F;
  GhosttyPtr<GhosttyTerminal, ghostty_terminal_free> terminal{nullptr, ghostty_terminal_free};
  GhosttyPtr<GhosttyRenderState, ghostty_render_state_free> render =
      makeGhostty<GhosttyRenderState, ghostty_render_state_free>(ghostty_render_state_new);
  GhosttyPtr<GhosttyRenderStateRowIterator, ghostty_render_state_row_iterator_free> rows =
      makeGhostty<GhosttyRenderStateRowIterator, ghostty_render_state_row_iterator_free>(
          ghostty_render_state_row_iterator_new
      );
  GhosttyPtr<GhosttyRenderStateRowCells, ghostty_render_state_row_cells_free> cells =
      makeGhostty<GhosttyRenderStateRowCells, ghostty_render_state_row_cells_free>(ghostty_render_state_row_cells_new);
  GhosttyPtr<GhosttyKeyEncoder, ghostty_key_encoder_free> keyEncoder =
      makeGhostty<GhosttyKeyEncoder, ghostty_key_encoder_free>(ghostty_key_encoder_new);
  GhosttyPtr<GhosttyKeyEvent, ghostty_key_event_free> keyEvent =
      makeGhostty<GhosttyKeyEvent, ghostty_key_event_free>(ghostty_key_event_new);
  GhosttyPtr<GhosttyMouseEncoder, ghostty_mouse_encoder_free> mouseEncoder =
      makeGhostty<GhosttyMouseEncoder, ghostty_mouse_encoder_free>(ghostty_mouse_encoder_new);
  GhosttyPtr<GhosttyMouseEvent, ghostty_mouse_event_free> mouseEvent =
      makeGhostty<GhosttyMouseEvent, ghostty_mouse_event_free>(ghostty_mouse_event_new);
  std::vector<Row> screen;
  RectNode* background;
  RectNode* cursor;
  bool dirty = true, selecting = false;
  // Follows its cell when output or the scrollback moves the text during a drag selection.
  GhosttyPtr<GhosttyTrackedGridRef, ghostty_tracked_grid_ref_free> anchor{nullptr, ghostty_tracked_grid_ref_free};
  // Pressed buttons, indexed by GhosttyMouseButton, so motion reports carry the held button.
  std::array<bool, GHOSTTY_MOUSE_BUTTON_MIDDLE + 1> held{};
  float wheel = 0.0F;
  TerminalPty pty;
  std::shared_ptr<int> lifetime = std::make_shared<int>(0);
  Signal<>::ScopedConnection palette;

  State(TerminalView& view, TextClipboard& clipboard, Actions actions)
      : view(view), clipboard(clipboard), actions(std::move(actions)),
        pty(
            [this](auto data) {
              ghostty_terminal_vt_write(terminal.get(), data.data(), data.size());
              repaint();
            },
            [this](bool started) {
              if (!started) {
                this->actions.error(i18n::tr("terminal.error.start"));
              }
              this->actions.exited();
            }
        ) {
    GhosttyTerminal handle = nullptr;
    ghostty_terminal_new(nullptr, &handle, size.columns, size.rows);
    terminal.reset(handle);
    background = static_cast<RectNode*>(view.addChild(std::make_unique<RectNode>()));
    cursor = static_cast<RectNode*>(view.addChild(std::make_unique<RectNode>()));
    cursor->setZIndex(2);
    if (terminal) {
      const std::size_t lines = 6000;
      ghostty_terminal_set(terminal.get(), GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &lines);
      ghostty_terminal_set(terminal.get(), GHOSTTY_TERMINAL_OPT_USERDATA, this);
      ghostty_terminal_set(
          terminal.get(), GHOSTTY_TERMINAL_OPT_WRITE_PTY,
          reinterpret_cast<const void*>(+[](GhosttyTerminal, void* self, const std::uint8_t* data, std::size_t bytes) {
            static_cast<State*>(self)->pty.send({reinterpret_cast<const char*>(data), bytes});
          })
      );
      // Answers XTWINOPS (CSI 14/16/18 t) and in-band size reports, which programs use to lay out and to size images.
      ghostty_terminal_set(
          terminal.get(), GHOSTTY_TERMINAL_OPT_SIZE,
          reinterpret_cast<const void*>(+[](GhosttyTerminal, void* self, GhosttySizeReportSize* out) {
            const auto& state = *static_cast<const State*>(self);
            *out = {
                .rows = state.size.rows,
                .columns = state.size.columns,
                .cell_width = static_cast<std::uint32_t>(state.cellWidth),
                .cell_height = static_cast<std::uint32_t>(state.cellHeight),
            };
            return true;
          })
      );
      applyColors();
      palette = paletteChanged().connect([this] { applyColors(); });
    }
  }

  void repaint() {
    dirty = true;
    view.markLayoutDirty();
  }

  void applyColors() {
    const auto foreground = color(colorForRole(ColorRole::OnSurface));
    const auto backgroundColor = color(colorForRole(ColorRole::SurfaceContainerLow));
    ghostty_terminal_set(terminal.get(), GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND, &foreground);
    ghostty_terminal_set(terminal.get(), GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND, &backgroundColor);
    ghostty_terminal_set(terminal.get(), GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, nullptr);
    if (const auto* theme = luciole::activeStrataPalette()) {
      std::array<GhosttyColorRgb, 256> colors{};
      ghostty_terminal_get(terminal.get(), GHOSTTY_TERMINAL_DATA_COLOR_PALETTE_DEFAULT, colors.data());
      std::ranges::transform(theme->ansi, colors.begin(), [](Color value) { return color(value); });
      ghostty_terminal_set(terminal.get(), GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, colors.data());
    }
    repaint();
  }

  bool mode(GhosttyMode mode) const {
    GhosttyTerminalModeConfig value{mode, false};
    ghostty_terminal_get(terminal.get(), GHOSTTY_TERMINAL_DATA_MODE, &value);
    return value.value;
  }

  void focus(bool focused) {
    if (pty.running() && mode(GHOSTTY_MODE_FOCUS_EVENT)) {
      pty.send(focused ? "\x1b[I" : "\x1b[O");
    }
    repaint();
  }

  void scroll(GhosttyTerminalScrollViewport request) {
    if (terminal) {
      ghostty_terminal_scroll_viewport(terminal.get(), request);
      repaint();
    }
  }

  void input(std::string_view text) {
    scroll({.tag = GHOSTTY_SCROLL_VIEWPORT_BOTTOM, .value = {}});
    if (!pty.send(text)) {
      actions.error(i18n::tr("terminal.error.input"));
    }
  }

  void paste() {
    const std::weak_ptr<int> alive = lifetime;
    clipboard.requestClipboardText([this, alive](std::optional<std::string> text) {
      if (alive.expired() || !text || text->empty() || !view.focused() || !pty.running()) {
        return;
      }
      if (text->size() > kPasteLimit) {
        actions.error(i18n::tr("terminal.error.input"));
        return;
      }
      const bool bracketed = mode(GHOSTTY_MODE_BRACKETED_PASTE);
      const bool confirm = !bracketed && (text->contains('\r') || !ghostty_paste_is_safe(text->data(), text->size()));
      auto send = [this, alive, text = std::move(*text)]() mutable {
        if (alive.expired() || !pty.running()) {
          return;
        }
        std::string encoded(text.size() + 12, '\0');
        std::size_t bytes = 0;
        if (ghostty_paste_encode(
                text.data(), text.size(), mode(GHOSTTY_MODE_BRACKETED_PASTE), encoded.data(), encoded.size(), &bytes
            )
            == GHOSTTY_SUCCESS) {
          input(std::string_view(encoded).substr(0, bytes));
        }
      };
      if (confirm) {
        actions.confirmPaste(std::move(send));
      } else {
        send();
      }
    });
  }

  GhosttyPointCoordinate cellAt(const PointerData& event) const {
    return {
        static_cast<std::uint16_t>(
            std::clamp(static_cast<int>((event.localX - kPadding) / cellWidth), 0, size.columns - 1)
        ),
        static_cast<std::uint32_t>(
            std::clamp(static_cast<int>((event.localY - kPadding) / cellHeight), 0, size.rows - 1)
        )
    };
  }

  void startSelection(GhosttyPointCoordinate cell) {
    GhosttyTrackedGridRef handle = nullptr;
    const GhosttyPoint start{.tag = GHOSTTY_POINT_TAG_VIEWPORT, .value = {.coordinate = cell}};
    anchor.reset(ghostty_terminal_grid_ref_track(terminal.get(), start, &handle) == GHOSTTY_SUCCESS ? handle : nullptr);
  }

  void select(GhosttyPointCoordinate cell, bool block) {
    if (!anchor) {
      return;
    }
    GhosttySelection selection{};
    selection.size = sizeof(selection);
    selection.rectangle = block;
    const GhosttyPoint end{.tag = GHOSTTY_POINT_TAG_VIEWPORT, .value = {.coordinate = cell}};
    if (ghostty_tracked_grid_ref_snapshot(anchor.get(), &selection.start) == GHOSTTY_SUCCESS
        && ghostty_terminal_grid_ref(terminal.get(), end, &selection.end) == GHOSTTY_SUCCESS) {
      ghostty_terminal_set(terminal.get(), GHOSTTY_TERMINAL_OPT_SELECTION, &selection);
      repaint();
    }
  }

  void copy() {
    GhosttyTerminalSelectionFormatOptions options{};
    options.size = sizeof(options);
    options.emit = GHOSTTY_FORMATTER_FORMAT_PLAIN;
    options.unwrap = true;
    options.trim = true;
    std::uint8_t* data = nullptr;
    std::size_t bytes = 0;
    if (ghostty_terminal_selection_format_alloc(terminal.get(), nullptr, options, &data, &bytes) == GHOSTTY_SUCCESS) {
      if (bytes > 0) {
        clipboard.setClipboardText(std::string(reinterpret_cast<const char*>(data), bytes));
      }
      ghostty_free(nullptr, data, bytes);
    }
  }

  // Button-event tracking only reports motion that names a held button; left, right, then middle, as Ghostty does.
  GhosttyMouseButton heldButton() const {
    for (const auto button : {GHOSTTY_MOUSE_BUTTON_LEFT, GHOSTTY_MOUSE_BUTTON_RIGHT, GHOSTTY_MOUSE_BUTTON_MIDDLE}) {
      if (held[button]) {
        return button;
      }
    }
    return GHOSTTY_MOUSE_BUTTON_UNKNOWN;
  }

  bool mouse(GhosttyMouseAction action, GhosttyMouseButton button, const PointerData& event) {
    bool tracking = false;
    ghostty_terminal_get(terminal.get(), GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    const auto modifiers = actions.modifiers();
    if (!tracking || (modifiers & KeyMod::Shift) || !mouseEvent || !mouseEncoder) {
      return false;
    }
    GhosttyMouseEncoderSize geometry{};
    geometry.size = sizeof(geometry);
    geometry.screen_width = static_cast<std::uint32_t>(view.width());
    geometry.screen_height = static_cast<std::uint32_t>(view.height());
    geometry.cell_width = static_cast<std::uint32_t>(cellWidth);
    geometry.cell_height = static_cast<std::uint32_t>(cellHeight);
    geometry.padding_left = geometry.padding_right = geometry.padding_top = geometry.padding_bottom =
        static_cast<std::uint32_t>(kPadding);
    const bool pressed = view.pressed();
    ghostty_mouse_encoder_setopt_from_terminal(mouseEncoder.get(), terminal.get());
    ghostty_mouse_encoder_setopt(mouseEncoder.get(), GHOSTTY_MOUSE_ENCODER_OPT_SIZE, &geometry);
    ghostty_mouse_encoder_setopt(mouseEncoder.get(), GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED, &pressed);
    ghostty_mouse_event_set_action(mouseEvent.get(), action);
    if (button == GHOSTTY_MOUSE_BUTTON_UNKNOWN) {
      ghostty_mouse_event_clear_button(mouseEvent.get());
    } else {
      ghostty_mouse_event_set_button(mouseEvent.get(), button);
    }
    ghostty_mouse_event_set_mods(mouseEvent.get(), mods(modifiers));
    ghostty_mouse_event_set_position(mouseEvent.get(), {event.localX, event.localY});
    std::array<char, 64> bytes;
    std::size_t written = 0;
    if (ghostty_mouse_encoder_encode(mouseEncoder.get(), mouseEvent.get(), bytes.data(), bytes.size(), &written)
            == GHOSTTY_SUCCESS
        && written > 0) {
      pty.send({bytes.data(), written});
    }
    return true;
  }

  void resize(Renderer& renderer, const LayoutRect& rectangle) {
    const TextFont font{.family = "monospace", .features = kFeatures};
    const auto nextWidth = std::max(1.0F, std::round(renderer.measureText("M", kFontSize, font).width));
    const auto metrics = renderer.measureFont(kFontSize, font);
    const auto nextHeight = std::max(1.0F, std::ceil(metrics.bottom - metrics.top));
    const auto nextBaseline = -metrics.top;
    const auto columns =
        static_cast<std::uint16_t>(std::clamp(static_cast<int>((rectangle.width - 2 * kPadding) / nextWidth), 2, 300));
    const auto lines = static_cast<std::uint16_t>(
        std::clamp(static_cast<int>((rectangle.height - 2 * kPadding) / nextHeight), 2, 120)
    );
    const TerminalSize next{
        columns, lines, static_cast<std::uint16_t>(columns * nextWidth), static_cast<std::uint16_t>(lines * nextHeight)
    };
    if (nextWidth != cellWidth || nextHeight != cellHeight || nextBaseline != baseline) {
      for (auto& row : screen) {
        row.runs.clear();
      }
      cellWidth = nextWidth;
      cellHeight = nextHeight;
      baseline = nextBaseline;
      dirty = true;
    }
    if (size != next) {
      size = next;
      ghostty_terminal_resize(
          terminal.get(), columns, lines, static_cast<std::uint32_t>(cellWidth), static_cast<std::uint32_t>(cellHeight)
      );
      pty.resize(size);
      dirty = true;
    }
  }

  void syncRow(Renderer& renderer, std::size_t index, std::vector<Run> runs, Color backgroundColor) {
    if (index == screen.size()) {
      auto node = std::make_unique<Node>(NodeType::Base);
      node->setHitTestVisible(false);
      screen.push_back({view.addChild(std::move(node)), {}});
    }
    auto& row = screen[index];
    row.node->setPosition(kPadding, kPadding + static_cast<float>(index) * cellHeight);
    if (row.runs != runs) {
      while (!row.node->children().empty()) {
        row.node->removeChild(row.node->children().back().get());
      }
      for (auto& run : runs) {
        const float x = static_cast<float>(run.column) * cellWidth;
        const float width = static_cast<float>(run.cells) * cellWidth;
        if (run.background != backgroundColor) {
          auto rect = std::make_unique<RectNode>();
          fill(*rect, run.background);
          rect->arrange(renderer, {x, 0, width, cellHeight});
          row.node->addChild(std::move(rect));
        }
        if (run.text.find_first_not_of(' ') != std::string::npos) {
          auto label = std::make_unique<TextNode>();
          label->setColor(run.foreground);
          label->setFontSize(kFontSize);
          label->setFontFamily("monospace");
          label->setFontFeatures(kFeatures);
          label->setFontWeight(run.bold ? FontWeight::Bold : FontWeight::Normal);
          label->setText(run.text);
          label->arrange(renderer, {x, baseline, width, cellHeight});
          row.node->addChild(std::move(label));
        }
        if (run.underline) {
          auto rect = std::make_unique<RectNode>();
          fill(*rect, run.foreground);
          rect->arrange(renderer, {x, cellHeight - 1.0F, width, 1.0F});
          row.node->addChild(std::move(rect));
        }
      }
      row.runs = std::move(runs);
    } else {
      row.node->layout(renderer);
    }
  }

  void draw(Renderer& renderer) {
    if (!dirty
        || !render
        || !rows
        || !cells
        || ghostty_render_state_update(render.get(), terminal.get()) != GHOSTTY_SUCCESS) {
      return;
    }
    dirty = false;
    GhosttyRenderStateColors colors{};
    colors.size = sizeof(colors);
    ghostty_render_state_colors_get(render.get(), &colors);
    const auto backgroundColor = color(colors.background);
    fill(*background, backgroundColor);
    auto rowHandle = rows.get();
    ghostty_render_state_get(render.get(), GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &rowHandle);
    std::size_t index = 0;
    while (ghostty_render_state_row_iterator_next(rowHandle)) {
      auto cell = cells.get();
      ghostty_render_state_row_get(rowHandle, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &cell);
      std::vector<Run> runs;
      int column = 0;
      while (ghostty_render_state_row_cells_next(cell)) {
        auto foreground = colors.foreground;
        auto cellBackground = colors.background;
        GhosttyStyle style{};
        style.size = sizeof(style);
        bool selected = false;
        ghostty_render_state_row_cells_get(cell, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR, &foreground);
        ghostty_render_state_row_cells_get(cell, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR, &cellBackground);
        ghostty_render_state_row_cells_get(cell, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style);
        ghostty_render_state_row_cells_get(cell, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_SELECTED, &selected);
        if (style.inverse) {
          std::swap(foreground, cellBackground);
        }
        const auto fg = selected ? colorForRole(ColorRole::OnPrimaryContainer) : color(foreground);
        const auto bg = selected ? colorForRole(ColorRole::PrimaryContainer) : color(cellBackground);
        const bool underline = style.underline != GHOSTTY_SGR_UNDERLINE_NONE;
        if (runs.empty()
            || runs.back().foreground != fg
            || runs.back().background != bg
            || runs.back().bold != style.bold
            || runs.back().underline != underline) {
          runs.push_back({fg, bg, style.bold, underline, column, 0, {}});
        }
        auto& run = runs.back();
        ++run.cells;
        ++column;
        GhosttyCell raw{};
        GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
        ghostty_render_state_row_cells_get(cell, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &raw);
        ghostty_cell_get(raw, GHOSTTY_CELL_DATA_WIDE, &wide);
        if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL) {
          continue;
        }
        std::array<std::uint8_t, 128> utf8;
        GhosttyBuffer buffer{.ptr = utf8.data(), .cap = utf8.size(), .len = 0};
        if (!style.invisible
            && ghostty_render_state_row_cells_get(cell, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &buffer)
                == GHOSTTY_SUCCESS
            && buffer.len > 0) {
          run.text.append(reinterpret_cast<const char*>(utf8.data()), buffer.len);
        } else {
          run.text.append(wide == GHOSTTY_CELL_WIDE_WIDE ? 2 : 1, ' ');
        }
      }
      syncRow(renderer, index++, std::move(runs), backgroundColor);
    }
    while (screen.size() > index) {
      view.removeChild(screen.back().node);
      screen.pop_back();
    }
    bool visible = false, positioned = false;
    ghostty_render_state_get(render.get(), GHOSTTY_RENDER_STATE_DATA_CURSOR_VISIBLE, &visible);
    ghostty_render_state_get(render.get(), GHOSTTY_RENDER_STATE_DATA_CURSOR_VIEWPORT_HAS_VALUE, &positioned);
    cursor->setVisible(visible && positioned && view.focused());
    if (cursor->visible()) {
      std::uint16_t x = 0, y = 0;
      ghostty_render_state_get(render.get(), GHOSTTY_RENDER_STATE_DATA_CURSOR_VIEWPORT_X, &x);
      ghostty_render_state_get(render.get(), GHOSTTY_RENDER_STATE_DATA_CURSOR_VIEWPORT_Y, &y);
      auto cursorColor = colors.cursor_has_value ? color(colors.cursor) : color(colors.foreground);
      cursorColor.a = 0.55F;
      fill(*cursor, cursorColor);
      cursor->arrange(renderer, {kPadding + x * cellWidth, kPadding + y * cellHeight, 2.0F, cellHeight});
    }
  }
};

luciole::TerminalView::TerminalView(TextClipboard& clipboard, Actions actions)
    : m_state(std::make_unique<State>(*this, clipboard, std::move(actions))) {
  setFocusable(true);
  setRetainsFocusOnPointerRelease(true);
  setClipChildren(true);
  setFlexGrow(1.0F);
  setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
  setTextInputClient(this);
  setAcceptedButtons(buttonMask({BTN_LEFT, BTN_MIDDLE, BTN_RIGHT}));
  setOnFocusGain([this] { m_state->focus(true); });
  setOnFocusLoss([this] { m_state->focus(false); });
  setOnPress([this](const PointerData& event) {
    auto& state = *m_state;
    const auto button = event.button == BTN_LEFT ? GHOSTTY_MOUSE_BUTTON_LEFT
        : event.button == BTN_RIGHT              ? GHOSTTY_MOUSE_BUTTON_RIGHT
                                                 : GHOSTTY_MOUSE_BUTTON_MIDDLE;
    state.held[button] = event.pressed;
    if (!state.selecting
        && state.mouse(event.pressed ? GHOSTTY_MOUSE_ACTION_PRESS : GHOSTTY_MOUSE_ACTION_RELEASE, button, event)) {
      return;
    }
    if (event.button == BTN_MIDDLE && event.pressed) {
      state.paste();
    }
    if (event.button != BTN_LEFT) {
      return;
    }
    if (event.pressed) {
      state.startSelection(state.cellAt(event));
      state.selecting = true;
      ghostty_terminal_set(state.terminal.get(), GHOSTTY_TERMINAL_OPT_SELECTION, nullptr);
      state.repaint();
    } else {
      state.selecting = false;
      state.anchor.reset();
    }
  });
  setOnMotion([this](const PointerData& event) {
    auto& state = *m_state;
    if (state.selecting) {
      state.select(state.cellAt(event), (state.actions.modifiers() & KeyMod::Alt) != 0);
    } else {
      state.mouse(GHOSTTY_MOUSE_ACTION_MOTION, state.heldButton(), event);
    }
  });
  setOnCancel([this] {
    auto& state = *m_state;
    state.selecting = false;
    state.anchor.reset();
    state.held = {};
  });
  setOnAxisHandler([this](const PointerData& event) {
    auto& state = *m_state;
    state.wheel =
        std::clamp(state.wheel + event.scrollDelta(state.cellHeight * 3.0F) / state.cellHeight, -36.0F, 36.0F);
    const auto delta = static_cast<int>(state.wheel);
    state.wheel -= static_cast<float>(delta);
    if (delta != 0
        && !state.mouse(
            GHOSTTY_MOUSE_ACTION_PRESS, delta < 0 ? GHOSTTY_MOUSE_BUTTON_FOUR : GHOSTTY_MOUSE_BUTTON_FIVE, event
        )) {
      state.scroll({.tag = GHOSTTY_SCROLL_VIEWPORT_DELTA, .value = {.delta = delta}});
    }
    return true;
  });
}

luciole::TerminalView::~TerminalView() {
  setOnFocusLoss({});
  setTextInputClient(nullptr);
}

bool luciole::TerminalView::start(const std::string& directory) {
  auto& state = *m_state;
  return state.terminal
      && state.render
      && state.rows
      && state.cells
      && state.keyEncoder
      && state.keyEvent
      && state.pty.start(directory, state.size);
}

std::string luciole::TerminalView::currentDirectory() const { return m_state->pty.currentDirectory(); }

bool luciole::TerminalView::inDirectory(const std::string& directory) const {
  return m_state->pty.inDirectory(directory);
}

void luciole::TerminalView::key(const KeyboardEvent& event) {
  auto& state = *m_state;
  if (event.preedit || !state.pty.running()) {
    return;
  }
  const auto sym = xkb_keysym_to_lower(event.sym);
  if (event.modifiers == (KeyMod::Ctrl | KeyMod::Shift) && (sym == XKB_KEY_c || sym == XKB_KEY_v)) {
    if (event.pressed && !event.repeat) {
      if (sym == XKB_KEY_c) {
        state.copy();
      } else {
        state.paste();
      }
    }
    return;
  }
  if (event.modifiers == KeyMod::Shift && (sym == XKB_KEY_Page_Up || sym == XKB_KEY_Page_Down)) {
    if (event.pressed) {
      const int delta = sym == XKB_KEY_Page_Up ? -state.size.rows : state.size.rows;
      state.scroll({.tag = GHOSTTY_SCROLL_VIEWPORT_DELTA, .value = {.delta = delta}});
    }
    return;
  }
  const GhosttyKey key = ghosttyKey(sym);
  std::array<char, 6> utf8{};
  const auto length =
      event.pressed && event.utf32 >= 32 && event.utf32 != 127 ? g_unichar_to_utf8(event.utf32, utf8.data()) : 0;
  if (key == GHOSTTY_KEY_UNIDENTIFIED) {
    if (length > 0) {
      state.input({utf8.data(), static_cast<std::size_t>(length)});
    }
    return;
  }
  ghostty_key_encoder_setopt_from_terminal(state.keyEncoder.get(), state.terminal.get());
  ghostty_key_event_set_action(
      state.keyEvent.get(),
      event.repeat        ? GHOSTTY_KEY_ACTION_REPEAT
          : event.pressed ? GHOSTTY_KEY_ACTION_PRESS
                          : GHOSTTY_KEY_ACTION_RELEASE
  );
  ghostty_key_event_set_key(state.keyEvent.get(), key);
  ghostty_key_event_set_mods(state.keyEvent.get(), mods(event.modifiers));
  const auto unshifted = xkb_keysym_to_utf32(sym);
  ghostty_key_event_set_unshifted_codepoint(state.keyEvent.get(), unshifted >= 32 ? unshifted : 0);
  ghostty_key_event_set_consumed_mods(state.keyEvent.get(), length > 0 ? mods(event.modifiers & KeyMod::Shift) : 0);
  ghostty_key_event_set_utf8(state.keyEvent.get(), utf8.data(), static_cast<std::size_t>(length));
  std::array<char, 128> out;
  std::size_t written = 0;
  if (ghostty_key_encoder_encode(state.keyEncoder.get(), state.keyEvent.get(), out.data(), out.size(), &written)
          == GHOSTTY_SUCCESS
      && written > 0) {
    state.input({out.data(), written});
  } else if (length > 0 && (event.modifiers & KeyMod::Ctrl) == 0) {
    state.input({utf8.data(), static_cast<std::size_t>(length)});
  }
}

void luciole::TerminalView::doArrange(Renderer& renderer, const LayoutRect& rect) {
  setPosition(rect.x, rect.y);
  setSize(rect.width, rect.height);
  m_state->background->arrange(renderer, {.width = rect.width, .height = rect.height});
  if (m_state->terminal) {
    m_state->resize(renderer, rect);
    m_state->draw(renderer);
  }
}

TextInputState luciole::TerminalView::textInputState() const {
  float x = 0.0F, y = 0.0F;
  mapToScene(this, m_state->cursor->x(), m_state->cursor->y(), x, y);
  TextInputState state;
  state.cursorRectX = static_cast<int>(x);
  state.cursorRectY = static_cast<int>(y);
  state.cursorRectHeight = static_cast<int>(m_state->cellHeight);
  state.sendSurroundingText = false;
  return state;
}

void luciole::TerminalView::textInputApplyEdit(const TextInputEdit& edit) {
  if (edit.hasCommitText && m_state->pty.running()) {
    m_state->input(edit.commitText);
  }
}
void luciole::TerminalView::textInputResetPreedit() {}
void luciole::TerminalView::textInputActivated(TextInputService&) {}
void luciole::TerminalView::textInputDeactivated(TextInputService&) {}

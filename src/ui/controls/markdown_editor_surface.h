#pragma once

#include "core/timer_manager.h"
#include "markdown/editor.h"
#include "render/scene/input_area.h"
#include "ui/signal.h"
#include "ui/text_input_client.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class MathView;
class RectNode;
struct LoadedImageFile;
struct TextSelectionRect;

// The Markdown being edited, drawn formatted: headings, lists with their markers and boxes, quotes, code and rules,
// bold and the other styles in the text, with a caret and a selection. Keys, pointer and input-method text edit
// the editor; the toolbar edits the same editor and calls refresh() after.
class MarkdownEditorSurface final : public InputArea, public TextInputClient {
public:
  explicit MarkdownEditorSurface(luciole::markdown::Editor& editor);
  ~MarkdownEditorSurface() override;
  MarkdownEditorSurface(const MarkdownEditorSurface&) = delete;
  MarkdownEditorSurface& operator=(const MarkdownEditorSurface&) = delete;

  // Redraws what changed in the editor and keeps the caret in view.
  void refresh();
  // After each edit or caret move the surface makes.
  void setOnChanged(std::function<void()> callback) { m_onChanged = std::move(callback); }
  // Sees each key first; true keeps it from the editor (Escape, Ctrl+S, Ctrl+K).
  void setOnShortcut(std::function<bool(std::uint32_t sym, std::uint32_t modifiers)> callback) {
    m_onShortcut = std::move(callback);
  }
  // While a save runs the text takes no edits; the caret and selection still move.
  void setLocked(bool locked) { m_locked = locked; }
  [[nodiscard]] bool locked() const noexcept { return m_locked; }
  // Reads the picture an image in the text shows, off the main thread, and gives it to `done` on it: nothing when
  // there is none to show. Without a reader images show only their description.
  using PictureLoader =
      std::function<void(const std::string& target, std::function<void(std::shared_ptr<const LoadedImageFile>)> done)>;
  void setPictureLoader(PictureLoader loader) { m_loadPicture = std::move(loader); }
  // Asks the scroll view around the surface to show the caret.
  void setOnReveal(std::function<void(const Node&)> callback) { m_onReveal = std::move(callback); }

  // Where a block is drawn and where the caret is, in the surface's own coordinates: for tests and the link
  // dialog. The caret rect is zero-sized until the surface is laid out.
  [[nodiscard]] std::optional<LayoutRect> blockRect(std::size_t block) const;
  [[nodiscard]] LayoutRect caretRect() const;
  // The formulas of a block drawn stacked, as they are shown: for tests.
  [[nodiscard]] std::vector<const MathView*> stackedFormulas(std::size_t block) const;
  // The text position under a point of the surface.
  [[nodiscard]] luciole::markdown::Position positionAt(float x, float y) const;

  TextInputState textInputState() const override;
  void textInputApplyEdit(const TextInputEdit& edit) override;
  void textInputResetPreedit() override;
  void textInputActivated(TextInputService& service) override;
  void textInputDeactivated(TextInputService& service) override;

private:
  class BlockView;
  class TableLines;
  // Blocks side by side: one block, or the cells of one table row.
  struct Row {
    std::size_t first = 0;
    std::size_t last = 0;
    float top = 0.0F;
    float bottom = 0.0F;
  };

  LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override;
  void doArrange(Renderer& renderer, const LayoutRect& rect) override;
  void doRebindRenderer(Renderer& renderer) override;
  // The picture for an image's target, once read; the first ask starts reading it.
  const LoadedImageFile* picture(const std::string& target);

  void syncViews();
  void layoutViews(Renderer& renderer, float width);
  // Lays the table's cells out in rows from `top`; returns its bottom.
  float layoutTable(
      Renderer& renderer, const luciole::markdown::TableSpan& table, float width, float top, float gap,
      const std::vector<bool>& barsUp, std::vector<TextSelectionRect>& lines
  );
  // The block of the row under `x`, and the row holding a block.
  [[nodiscard]] std::size_t blockAt(const Row& row, float x) const;
  [[nodiscard]] std::size_t rowOf(std::size_t block) const;
  void placeCaret();
  void applySelection();
  void edited();
  void moved();
  void startBlink();

  void press(const PointerData& pointer);
  void drag(const PointerData& pointer);
  void key(const KeyData& data);
  bool shortcut(std::uint32_t sym, std::uint32_t modifiers);
  // A caret move by keys; `extend` keeps the anchor.
  void moveTo(luciole::markdown::Position caret, bool extend);
  [[nodiscard]] luciole::markdown::Position stepped(luciole::markdown::Position from, bool forward, bool word) const;
  [[nodiscard]] std::optional<luciole::markdown::Position> lineMove(int direction);
  [[nodiscard]] luciole::markdown::Position lineEdge(bool end) const;
  void copy(bool cut);
  void paste();

  luciole::markdown::Editor& m_editor;
  std::vector<BlockView*> m_views;
  std::vector<Row> m_rows;
  TableLines* m_lines = nullptr;
  RectNode* m_caret = nullptr;
  std::uint64_t m_revision = 0;
  luciole::markdown::Selection m_shown;
  float m_width = 0.0F;
  bool m_dirty = true;
  // Lay the views out again at the next arrange: a picture came, or the caret went into or out of a formula.
  bool m_relayout = false;
  // The caret's block and the formulas there drawn as written.
  std::pair<std::size_t, std::vector<std::size_t>> m_open;
  PictureLoader m_loadPicture;
  std::unordered_map<std::string, std::shared_ptr<const LoadedImageFile>> m_pictures;
  bool m_locked = false;

  // Text the input method is composing, drawn at the caret and not yet in the editor.
  std::string m_preedit;
  TextInputService* m_textInput = nullptr;

  // Clicks in a row on one spot pick a word, then the block.
  int m_clicks = 0;
  // The last press's event time, in the compositor's milliseconds.
  std::uint32_t m_lastPress = 0;
  float m_pressX = 0.0F;
  float m_pressY = 0.0F;
  luciole::markdown::Position m_dragAnchor;
  // The x that Up and Down keep while they run.
  std::optional<float> m_goalX;

  Timer m_blink;
  bool m_caretOn = true;
  std::function<void()> m_onChanged;
  std::function<bool(std::uint32_t, std::uint32_t)> m_onShortcut;
  std::function<void(const Node&)> m_onReveal;
  Signal<>::ScopedConnection m_paletteConn;
  std::shared_ptr<int> m_alive = std::make_shared<int>(0);
};

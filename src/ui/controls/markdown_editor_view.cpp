#include "ui/controls/markdown_editor_view.h"

#include "core/input/key_symbols.h"
#include "i18n/i18n.h"
#include "markdown/editor.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/markdown_editor_surface.h"
#include "ui/controls/scroll_view.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/palette.h"

#include <algorithm>
#include <utility>

namespace md = luciole::markdown;

namespace {
  bool inList(const md::Block& block, md::Container::Kind kind) {
    const auto depth = md::itemDepth(block);
    return depth >= 0 && block.path[static_cast<std::size_t>(depth)].kind == kind;
  }

  bool inQuote(const md::Block& block) {
    return std::ranges::any_of(block.path, [](const md::Container& container) {
      return container.kind == md::Container::Kind::Quote;
    });
  }
} // namespace

MarkdownEditorView::MarkdownEditorView(bool popup, const std::string& title, std::string location, Actions actions)
    : m_actions(std::move(actions)), m_editor(std::make_unique<md::Editor>(md::Document{})) {
  setDirection(FlexDirection::Vertical);
  setAlign(FlexAlign::Stretch);
  if (popup) {
    luciole::applyDialogStyle(*this);
  } else {
    setPadding(Style::spaceMd);
    setGap(Style::spaceSm);
    setFill(colorSpecFromRole(ColorRole::Surface));
  }
  addChild(luciole::dialogHeader(title, "writing", m_actions.close));
  addChild(
      ui::label(
          {.text = std::move(location),
           .fontSize = Style::fontSizeCaption,
           .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
           .maxLines = 1,
           .ellipsize = TextEllipsize::Middle,
           .configure = [](Label& label) { label.setUseMarkup(false); }}
      )
  );

  // The toolbar wraps onto more rows in a narrow pane.
  auto tools = ui::row({.align = FlexAlign::Center, .wrap = true, .gap = Style::spaceXs});
  const auto group = [&tools] {
    auto row = ui::row({.align = FlexAlign::Center, .gap = 0.0F});
    auto* raw = row.get();
    tools->addChild(std::move(row));
    return raw;
  };
  auto& editor = *m_editor;
  auto* history = group();
  addTool(*history, "arrow-back-up", i18n::tr("preview.format.undo"), [&editor] { (void)editor.undo(); });
  m_undo = m_tools.back().button;
  addTool(*history, "arrow-forward-up", i18n::tr("preview.format.redo"), [&editor] { (void)editor.redo(); });
  m_redo = m_tools.back().button;
  auto* inline_ = group();
  const auto style = [&](std::string glyph, std::string_view key, md::Style which) {
    addTool(
        *inline_, std::move(glyph), i18n::tr(key), [&editor, which] { editor.toggle(which); },
        [&editor, which] { return editor.active(which); }
    );
  };
  style("bold", "preview.format.bold", md::Style::Bold);
  style("italic", "preview.format.italic", md::Style::Italic);
  style("strikethrough", "preview.format.strike", md::Style::Strike);
  style("code", "preview.format.code", md::Style::Code);
  style("math", "preview.format.formula", md::Style::Math);
  addTool(*inline_, "link", i18n::tr("preview.format.link"), {}, [&editor] { return editor.link().has_value(); });
  m_tools.back().button->setOnClick([this] { openLink(); });
  addTool(*inline_, "photo", i18n::tr("preview.format.image"), {}, [&editor] { return editor.image().has_value(); });
  m_tools.back().button->setOnClick([this] { openImage(); });
  auto* headings = group();
  const auto heading = [&](std::string glyph, int level) {
    addTool(
        *headings, std::move(glyph), i18n::tr("preview.format.heading", "level", std::to_string(level)),
        [&editor, level] { editor.setHeading(level); },
        [&editor, level] {
          const auto& block = editor.caretBlock();
          return block.kind == md::BlockKind::Heading && block.level == level;
        }
    );
  };
  heading("h-1", 1);
  heading("h-2", 2);
  heading("h-3", 3);
  addTool(
      *headings, "pilcrow", i18n::tr("preview.format.paragraph"), [&editor] { editor.setHeading(0); },
      [&editor] { return editor.caretBlock().kind == md::BlockKind::Paragraph; }
  );
  auto* blocks = group();
  addTool(
      *blocks, "list", i18n::tr("preview.format.bullets"),
      [&editor] { editor.toggleList(md::Container::Kind::Bullet); },
      [&editor] { return inList(editor.caretBlock(), md::Container::Kind::Bullet) && !editor.caretBlock().task; }
  );
  addTool(
      *blocks, "list-numbers", i18n::tr("preview.format.numbers"),
      [&editor] { editor.toggleList(md::Container::Kind::Ordered); },
      [&editor] { return inList(editor.caretBlock(), md::Container::Kind::Ordered); }
  );
  addTool(
      *blocks, "list-check", i18n::tr("preview.format.tasks"), [&editor] { editor.toggleTask(); },
      [&editor] { return editor.caretBlock().task; }
  );
  addTool(
      *blocks, "blockquote", i18n::tr("preview.format.quote"), [&editor] { editor.toggleQuote(); },
      [&editor] { return inQuote(editor.caretBlock()); }
  );
  addTool(
      *blocks, "source-code", i18n::tr("preview.format.code-block"), [&editor] { editor.toggleCodeBlock(); },
      [&editor] { return editor.caretBlock().kind == md::BlockKind::CodeBlock; }
  );
  addTool(*blocks, "separator-horizontal", i18n::tr("preview.format.rule"), [&editor] { editor.insertRule(); });
  addTool(
      *blocks, "table", i18n::tr("preview.format.table"), [&editor] { editor.insertTable(3, 3); },
      [&editor] { return editor.inTable(); }
  );
  auto* levels = group();
  addTool(*levels, "indent-decrease", i18n::tr("preview.format.outdent"), [&editor] { (void)editor.outdent(); });
  addTool(*levels, "indent-increase", i18n::tr("preview.format.indent"), [&editor] { (void)editor.indent(); });
  // A table's rows, columns and alignment: always in the toolbar, so the text never moves under the pointer when
  // the caret goes into a table, and greyed out elsewhere.
  const auto firstTableTool = m_tools.size();
  auto* lines = group();
  addTool(*lines, "row-insert-top", i18n::tr("preview.format.row-above"), [&editor] { editor.insertRow(false); });
  addTool(*lines, "row-insert-bottom", i18n::tr("preview.format.row-below"), [&editor] { editor.insertRow(true); });
  addTool(*lines, "column-insert-left", i18n::tr("preview.format.column-left"), [&editor] {
    editor.insertColumn(false);
  });
  addTool(*lines, "column-insert-right", i18n::tr("preview.format.column-right"), [&editor] {
    editor.insertColumn(true);
  });
  auto* removals = group();
  addTool(*removals, "row-remove", i18n::tr("preview.format.row-remove"), [&editor] { editor.removeRow(); });
  addTool(*removals, "column-remove", i18n::tr("preview.format.column-remove"), [&editor] { editor.removeColumn(); });
  addTool(*removals, "table-off", i18n::tr("preview.format.table-remove"), [&editor] { editor.removeTable(); });
  auto* aligns = group();
  const auto align = [&](std::string glyph, std::string_view key, char which) {
    addTool(
        *aligns, std::move(glyph), i18n::tr(key),
        [&editor, which] { editor.setAlignment(editor.alignment() == which ? '\0' : which); },
        [&editor, which] { return editor.inTable() && editor.alignment() == which; }
    );
  };
  align("align-left", "preview.format.align-left", 'l');
  align("align-center", "preview.format.align-center", 'c');
  align("align-right", "preview.format.align-right", 'r');
  for (auto k = firstTableTool; k < m_tools.size(); ++k) {
    m_tools[k].table = true;
  }
  addChild(std::move(tools));

  addLinkRow();
  addImageRow();

  auto page = ui::scrollView(
      {.out = &m_scroll,
       .viewportPaddingH = Style::spaceMd,
       .viewportPaddingV = Style::spaceMd,
       .fill = colorSpecFromRole(ColorRole::SurfaceContainerLow),
       .radius = Style::radiusMd,
       .fillWidth = true,
       .flexGrow = 1}
  );
  page->content()->setAlign(FlexAlign::Stretch);
  auto surface = std::make_unique<MarkdownEditorSurface>(*m_editor);
  m_surface = surface.get();
  m_surface->setLocked(true);
  m_surface->setOnShortcut([this](std::uint32_t sym, std::uint32_t modifiers) { return shortcut(sym, modifiers); });
  m_surface->setOnChanged([this] { edited(); });
  m_surface->setOnReveal([this](const Node& node) { m_scroll->requestScrollIntoView(&node); });
  m_surface->setPictureLoader(m_actions.picture);
  page->content()->addChild(std::move(surface));
  addChild(std::move(page));

  addChild(
      ui::label(
          {.out = &m_message,
           .fontSize = Style::fontSizeCaption,
           .color = colorSpecFromRole(ColorRole::Error),
           .maxLines = 3,
           .configure = [](Label& label) { label.setUseMarkup(false); }}
      )
  );
  auto footer = ui::row({.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceXs});
  if (m_actions.discard) {
    footer->addChild(
        ui::button(
            {.out = &m_discard,
             .text = i18n::tr("preview.edit.discard"),
             .variant = ButtonVariant::Outline,
             .onClick = m_actions.discard}
        )
    );
  }
  footer->addChild(
      ui::button(
          {.out = &m_save,
           .text = i18n::tr("create.dialog.save"),
           .variant = ButtonVariant::Primary,
           .tooltip = i18n::tr("scratchpad.editor.save-shortcut"),
           .onClick = m_actions.save}
      )
  );
  addChild(std::move(footer));
  refreshTools();
}

void MarkdownEditorView::addLinkRow() {
  // Ctrl+K and the Link button open this row over the text: the selection becomes a link to what is typed.
  auto link = ui::row({.out = &m_linkRow, .align = FlexAlign::Center, .gap = Style::spaceXs, .visible = false});
  link->addChild(
      ui::input(
          {.out = &m_linkInput,
           .placeholder = i18n::tr("preview.format.link-placeholder"),
           .flexGrow = 1,
           .onSubmit = [this](const std::string&) { applyLink(false); },
           .onKeyEvent =
               [this](std::uint32_t sym, std::uint32_t modifiers) {
                 if (sym == XKB_KEY_Escape && modifiers == 0) {
                   closeLink();
                   return true;
                 }
                 return false;
               }}
      )
  );
  link->addChild(
      ui::button({.text = i18n::tr("preview.format.link-apply"), .variant = ButtonVariant::Primary, .onClick = [this] {
                    applyLink(false);
                  }})
  );
  link->addChild(
      ui::button(
          {.glyph = "unlink",
           .variant = ButtonVariant::Ghost,
           .tooltip = i18n::tr("preview.format.link-remove"),
           .onClick = [this] { applyLink(true); }}
      )
  );
  link->addChild(
      ui::button(
          {.glyph = "x", .variant = ButtonVariant::Ghost, .tooltip = i18n::tr("common.cancel"), .onClick = [this] {
             closeLink();
           }}
      )
  );
  m_linkRow->setParticipatesInLayout(false);
  addChild(std::move(link));
}

void MarkdownEditorView::addImageRow() {
  // The Image button opens this row: a picture next to the note, or an address, and the words that describe it.
  const auto imageKeys = [this](std::uint32_t sym, std::uint32_t modifiers) {
    if (sym == XKB_KEY_Escape && modifiers == 0) {
      closeImage();
      return true;
    }
    return false;
  };
  auto image = ui::row({.out = &m_imageRow, .align = FlexAlign::Center, .gap = Style::spaceXs, .visible = false});
  image->addChild(
      ui::input(
          {.out = &m_imageInput,
           .placeholder = i18n::tr("preview.format.image-placeholder"),
           .flexGrow = 1,
           .onSubmit = [this](const std::string&) { applyImage(false); },
           .onKeyEvent = imageKeys}
      )
  );
  image->addChild(
      ui::input(
          {.out = &m_descriptionInput,
           .placeholder = i18n::tr("preview.format.image-description"),
           .flexGrow = 1,
           .onSubmit = [this](const std::string&) { applyImage(false); },
           .onKeyEvent = imageKeys}
      )
  );
  image->addChild(
      ui::button({.text = i18n::tr("preview.format.link-apply"), .variant = ButtonVariant::Primary, .onClick = [this] {
                    applyImage(false);
                  }})
  );
  image->addChild(
      ui::button(
          {.glyph = "photo-off",
           .variant = ButtonVariant::Ghost,
           .tooltip = i18n::tr("preview.format.image-remove"),
           .onClick = [this] { applyImage(true); }}
      )
  );
  image->addChild(
      ui::button(
          {.glyph = "x", .variant = ButtonVariant::Ghost, .tooltip = i18n::tr("common.cancel"), .onClick = [this] {
             closeImage();
           }}
      )
  );
  m_imageRow->setParticipatesInLayout(false);
  addChild(std::move(image));
}

MarkdownEditorView::~MarkdownEditorView() = default;

void MarkdownEditorView::addTool(
    Flex& row, std::string glyph, std::string tooltip, std::function<void()> action, std::function<bool()> active
) {
  Button* button = nullptr;
  row.addChild(
      ui::button(
          {.out = &button,
           .glyph = std::move(glyph),
           .glyphSize = Style::baseGlyphSize,
           .controlHeight = Style::controlHeightSm,
           .variant = ButtonVariant::Ghost,
           .tooltip = std::move(tooltip),
           .minWidth = Style::controlHeightSm,
           .padding = 0.0F,
           .onClick = [this, action = std::move(action)] {
             if (action) {
               apply(action);
             }
           }}
      )
  );
  m_tools.push_back({button, std::move(active)});
}

void MarkdownEditorView::apply(const std::function<void()>& edit) {
  if (!m_busy && m_loaded) {
    edit();
    m_surface->refresh();
    edited();
  }
  // The text keeps the keyboard after a toolbar click, so typing goes on with the new style.
  if (m_actions.focus) {
    m_actions.focus(m_surface);
  }
}

void MarkdownEditorView::edited() {
  refreshTools();
  if (m_editor->revision() != m_revision) {
    m_revision = m_editor->revision();
    if (m_actions.changed) {
      m_actions.changed();
    }
  }
}

void MarkdownEditorView::refreshTools() {
  const bool table = m_loaded && m_editor->inTable();
  for (const auto& tool : m_tools) {
    tool.button->setEnabled(!m_busy && m_loaded && (!tool.table || table));
    tool.button->setSelected(tool.active && m_loaded && tool.active());
  }
  m_undo->setEnabled(!m_busy && m_editor->canUndo());
  m_redo->setEnabled(!m_busy && m_editor->canRedo());
}

bool MarkdownEditorView::shortcut(std::uint32_t sym, std::uint32_t modifiers) {
  if (sym == XKB_KEY_Escape && modifiers == 0) {
    m_actions.close();
    return true;
  }
  if ((sym == XKB_KEY_s || sym == XKB_KEY_S) && modifiers == KeyMod::Ctrl) {
    m_actions.save();
    return true;
  }
  if ((sym == XKB_KEY_k || sym == XKB_KEY_K) && modifiers == KeyMod::Ctrl) {
    openLink();
    return true;
  }
  return false;
}

void MarkdownEditorView::openLink() {
  if (m_busy || !m_loaded) {
    return;
  }
  m_linkInput->setValue(m_editor->link().value_or(""));
  m_linkRow->setVisible(true);
  m_linkRow->setParticipatesInLayout(true);
  if (m_actions.focus) {
    m_actions.focus(m_linkInput->inputArea());
  }
}

void MarkdownEditorView::closeLink() {
  m_linkRow->setVisible(false);
  m_linkRow->setParticipatesInLayout(false);
  if (m_actions.focus) {
    m_actions.focus(m_surface);
  }
}

void MarkdownEditorView::applyLink(bool remove) {
  const auto target = remove ? std::string() : m_linkInput->value();
  closeLink();
  if (!remove && target.empty()) {
    return;
  }
  apply([this, &target] { m_editor->setLink(target); });
}

void MarkdownEditorView::openImage() {
  if (m_busy || !m_loaded) {
    return;
  }
  const auto image = m_editor->image();
  m_imageInput->setValue(image ? image->target : "");
  m_descriptionInput->setValue(image ? image->description : "");
  m_imageRow->setVisible(true);
  m_imageRow->setParticipatesInLayout(true);
  if (m_actions.focus) {
    m_actions.focus(m_imageInput->inputArea());
  }
}

void MarkdownEditorView::closeImage() {
  m_imageRow->setVisible(false);
  m_imageRow->setParticipatesInLayout(false);
  if (m_actions.focus) {
    m_actions.focus(m_surface);
  }
}

void MarkdownEditorView::applyImage(bool remove) {
  const md::Editor::Picture picture{
      .target = remove ? std::string() : m_imageInput->value(), .description = m_descriptionInput->value()
  };
  closeImage();
  if (!remove && picture.target.empty()) {
    return;
  }
  apply([this, &picture] { m_editor->setImage(picture); });
}

void MarkdownEditorView::load(std::string_view markdown) {
  // The surface and the tools hold this editor: it takes the file's text in place.
  *m_editor = md::Editor(md::parse(markdown));
  m_revision = m_editor->revision();
  m_loaded = true;
  m_surface->setLocked(m_busy);
  m_surface->refresh();
  refreshTools();
}

bool MarkdownEditorView::overText(float x, float y) const {
  if (!m_loaded || m_busy || m_scroll == nullptr || !visible()) {
    return false;
  }
  float left = 0;
  float top = 0;
  Node::absolutePosition(m_scroll, left, top);
  return x >= left && y >= top && x < left + m_scroll->width() && y < top + m_scroll->height();
}

void MarkdownEditorView::dropPictures(float x, float y, const std::vector<std::string>& targets) {
  float left = 0;
  float top = 0;
  Node::absolutePosition(m_surface, left, top);
  const auto at = m_surface->positionAt(x - left, y - top);
  std::vector<md::Editor::Picture> pictures;
  for (const auto& target : targets) {
    const auto name = target.substr(target.find_last_of('/') + 1);
    pictures.push_back({.target = target, .description = name.substr(0, name.find_last_of('.'))});
  }
  apply([&] {
    m_editor->select(at);
    m_editor->insertImages(pictures);
  });
}

std::string MarkdownEditorView::markdown() const { return m_editor->markdown(); }

bool MarkdownEditorView::modified() const { return m_editor->modified(); }

void MarkdownEditorView::markSaved() { m_editor->markSaved(); }

InputArea* MarkdownEditorView::editorInput() const { return m_surface; }

InputArea* MarkdownEditorView::descriptionInput() const { return m_descriptionInput->inputArea(); }

bool MarkdownEditorView::ownsInput(const InputArea* focus) const {
  return focus != nullptr
      && (focus == m_surface
          || focus == m_linkInput->inputArea()
          || focus == m_imageInput->inputArea()
          || focus == m_descriptionInput->inputArea());
}

void MarkdownEditorView::sync(bool busy, const std::string& message, bool confirmDiscard) {
  m_busy = busy;
  m_surface->setLocked(busy || !m_loaded);
  m_save->setEnabled(!busy && m_loaded);
  m_save->setText(i18n::tr(busy ? "common.saving" : "create.dialog.save"));
  if (m_discard != nullptr) {
    m_discard->setVisible(confirmDiscard);
    m_discard->setParticipatesInLayout(confirmDiscard);
  }
  m_message->setText(message);
  m_message->setVisible(!message.empty());
  m_message->setParticipatesInLayout(!message.empty());
  refreshTools();
}

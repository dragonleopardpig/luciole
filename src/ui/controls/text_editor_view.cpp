#include "ui/controls/text_editor_view.h"

#include "core/input/key_symbols.h"
#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/input.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/palette.h"

#include <utility>

TextEditorView::TextEditorView(
    bool popup, std::string title, std::string location, std::optional<std::string> name, std::string text,
    Actions actions
)
    : m_actions(std::move(actions)) {
  setDirection(FlexDirection::Vertical);
  setAlign(FlexAlign::Stretch);
  if (popup) {
    luciole::applyDialogStyle(*this);
  } else {
    setPadding(Style::spaceMd);
    setGap(Style::spaceSm);
    setFill(colorSpecFromRole(ColorRole::Surface));
  }
  addChild(luciole::dialogHeader(std::move(title), name ? "notes" : "pencil", m_actions.close));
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
  const auto shortcut = [this](std::uint32_t sym, std::uint32_t modifiers) {
    if (sym == XKB_KEY_Escape && modifiers == 0) {
      m_actions.close();
      return true;
    }
    if (sym == XKB_KEY_s && modifiers == KeyMod::Ctrl) {
      m_actions.save();
      return true;
    }
    return false;
  };
  if (name) {
    m_acceptedName = *name;
    addChild(
        ui::input(
            {.out = &m_name,
             .value = std::move(*name),
             .placeholder = i18n::tr("common.name"),
             .onChange =
                 [this](const std::string& value) { edited(*m_name, m_acceptedName, value, m_actions.nameChanged); },
             .onSubmit = [this](const std::string&) { m_actions.save(); },
             .onKeyEvent = shortcut}
        )
    );
  }
  m_acceptedText = text;
  addChild(
      ui::input(
          {.out = &m_editor,
           .value = std::move(text),
           .placeholder = name ? i18n::tr("scratchpad.editor.placeholder") : std::string{},
           .flexGrow = 1,
           .onChange =
               [this](const std::string& value) { edited(*m_editor, m_acceptedText, value, m_actions.textChanged); },
           .onKeyEvent = shortcut,
           .configure =
               [](Input& input) {
                 input.setMultiline(true);
                 input.setControlHeight(64.0F);
               }}
      )
  );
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
}

void TextEditorView::edited(
    Input& input, std::string& accepted, const std::string& value, const std::function<void(std::string)>& changed
) {
  // Text typed while a save ran used to be accepted, then dropped when the save closed the editor.
  if (m_busy) {
    if (value != accepted) {
      input.setValue(accepted);
    }
    return;
  }
  accepted = value;
  if (changed) {
    changed(value);
  }
}

bool TextEditorView::ownsInput(const InputArea* focus) const {
  return focus && (focus == m_editor->inputArea() || (m_name && focus == m_name->inputArea()));
}

void TextEditorView::sync(bool busy, bool canSave, const std::string& message, bool canEdit, bool confirmDiscard) {
  m_busy = busy;
  if (m_name) {
    m_name->setEnabled(!busy);
  }
  m_editor->setEnabled(!busy && canEdit);
  m_save->setEnabled(!busy && canSave);
  m_save->setText(i18n::tr(busy ? "common.saving" : "create.dialog.save"));
  if (m_discard) {
    m_discard->setVisible(confirmDiscard);
    m_discard->setParticipatesInLayout(confirmDiscard);
  }
  m_message->setText(message);
  m_message->setVisible(!message.empty());
  m_message->setParticipatesInLayout(!message.empty());
}

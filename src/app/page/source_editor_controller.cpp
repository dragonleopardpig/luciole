#include "app/page/source_editor_controller.h"

#include "app/page/active_popup.h"
#include "app/page/page_context.h"
#include "browser/browser_controller.h"
#include "browser/location_presentation.h"
#include "core/input/key_symbols.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/input.h"
#include "ui/controls/text_editor_view.h"
#include "wayland/popup_surface.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <utility>

void SourceEditorController::open(luciole::Location location, bool popup) {
  if (m_location) {
    return;
  }
  if (m_dock) {
    (void)m_page.sceneRoot().removeChild(m_dock);
    m_dock = nullptr;
  }
  m_location = location;
  m_popupMode = popup;
  m_text.clear();
  m_message = i18n::tr("preview.edit.loading");
  if (popup) {
    auto view = makeView();
    auto* control = view.get();
    const auto height = std::clamp(static_cast<float>(m_page.surface().height()) - 56.0F, 160.0F, 600.0F);
    view->setMinHeight(height);
    view->setMaxHeight(height);
    m_page.showDialog(std::move(view), DialogWidth::Large);
    if (!m_page.popupSurface()) {
      close();
      return;
    }
    m_popup = control;
    m_page.activePopup().bind(ActivePopup::Kind::SourceEditor, [this] {
      m_popup = nullptr;
      // A popup can close during a rebind. Keep the document in its pane if it contains changes.
      if (pendingChanges()) {
        m_popupMode = false;
      } else if (m_location) {
        close();
      }
    });
  }
  m_request = std::make_shared<int>(0);
  luciole::runJob<luciole::EditableText>(
      [location = std::move(location)] { return luciole::readEditableText(location); },
      [this, ticket = std::weak_ptr(m_request)](luciole::JobResult<luciole::EditableText> result) {
        if (ticket.expired()) {
          return;
        }
        if (result) {
          m_document = std::move(*result);
          m_text = m_document->text;
          m_message.clear();
          if (auto* view = m_popup ? m_popup : m_dock) {
            view->editor().setValue(m_text);
          }
          m_focus = true;
        } else {
          m_message = result.error().message;
        }
        sync();
      }
  );
  sync();
}

std::unique_ptr<TextEditorView> SourceEditorController::makeView() {
  auto view = std::make_unique<TextEditorView>(
      m_popupMode, i18n::tr("preview.edit.title"), luciole::locationEditText(*m_location), std::nullopt, m_text,
      TextEditorView::Actions{
          .nameChanged = {},
          .textChanged =
              [this](std::string text) {
                m_text = std::move(text);
                m_confirmDiscard = false;
                m_message.clear();
                sync();
              },
          .save = [this] { save(); },
          .close = [this] { requestClose(); },
          .discard = [this] { close(); },
      }
  );
  view->sync(m_saving, pendingChanges(), m_message, m_document.has_value(), m_confirmDiscard);
  return view;
}

bool SourceEditorController::layout(const std::optional<LayoutRect>& bounds) {
  if (!docked() || !bounds || !m_page.active() || m_page.overlay()) {
    if (m_dock) {
      m_dock->setVisible(false);
    }
    return false;
  }
  if (!m_dock) {
    auto view = makeView();
    m_dock = view.get();
    m_dock->setParticipatesInLayout(false);
    m_dock->setZIndex(21);
    m_page.sceneRoot().addChild(std::move(view));
  }
  m_dock->setVisible(true);
  m_dock->arrange(m_page.surface().renderTarget().renderer(), *bounds);
  if (std::exchange(m_focus, false)) {
    m_page.dispatcher().setFocus(m_dock->editor().inputArea());
  }
  return true;
}

bool SourceEditorController::keyboard(const KeyboardEvent& event) {
  if (m_popup && event.pressed && !event.preedit && event.modifiers == 0 && event.sym == XKB_KEY_Escape) {
    requestClose();
    return true;
  }
  auto* view = m_page.popupSurface() ? m_popup : m_dock;
  auto& input = m_page.popupSurface() ? m_page.popupDispatcher() : m_page.dispatcher();
  if (view && view->visible() && view->ownsInput(input.focusedArea()) && !KeySymbol::isTab(event.sym)) {
    // While a save runs, keys go nowhere: not into text the save would drop, nor to the file list behind.
    if (!view->busy()) {
      input.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
    }
    return true;
  }
  return false;
}

void SourceEditorController::save() {
  if (m_saving || !m_document || !pendingChanges()) {
    return;
  }
  m_saving = true;
  m_confirmDiscard = false;
  m_message.clear();
  sync();
  luciole::runJob<bool>(
      [document = *m_document, text = m_text] {
        luciole::saveEditableText(document, text);
        return true;
      },
      [this, ticket = std::weak_ptr(m_request)](luciole::JobResult<bool> result) {
        if (ticket.expired()) {
          return;
        }
        m_saving = false;
        if (!result) {
          m_message = result.error().message;
          sync();
          return;
        }
        const auto& model = m_page.browser().model();
        const auto selected = model.selectedIds();
        const bool reveal =
            selected.empty() || (selected.size() == 1 && model.location(selected.front()) == m_location);
        m_page.refreshAfterRename(*m_location, reveal ? m_location : std::nullopt);
        m_page.actionError(i18n::tr("preview.edit.saved"));
        close();
      }
  );
}

void SourceEditorController::requestClose() {
  if (m_saving) {
    return;
  }
  if (pendingChanges()) {
    m_confirmDiscard = true;
    m_message = i18n::tr("preview.edit.unsaved");
    sync();
    return;
  }
  close();
}

void SourceEditorController::close() {
  m_request.reset();
  m_location.reset();
  m_document.reset();
  m_confirmDiscard = false;
  m_focus = false;
  if (m_popup) {
    m_page.dismissPopup();
  }
  if (m_dock) {
    // This can run inside the input's callback. Release the hidden control when another editor opens.
    m_dock->setVisible(false);
    m_page.focusFileList();
  }
  m_page.requestSync();
}

void SourceEditorController::sync() {
  auto* editor = m_popup ? m_popup : m_dock;
  if (editor) {
    editor->sync(m_saving, pendingChanges(), m_message, m_document.has_value(), m_confirmDiscard);
  }
  if (m_popup && m_page.popupSurface()) {
    if (std::exchange(m_focus, false)) {
      m_page.popupDispatcher().setFocus(m_popup->editor().inputArea());
    }
    m_page.popupSurface()->requestLayout();
  }
  m_page.surface().requestLayout();
}

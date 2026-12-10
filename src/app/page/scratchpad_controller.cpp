#include "app/page/scratchpad_controller.h"

#include "app/operation_hub.h"
#include "app/page/active_popup.h"
#include "app/page/page_context.h"
#include "browser/browser_controller.h"
#include "browser/location_presentation.h"
#include "core/deferred_call.h"
#include "core/input/key_symbols.h"
#include "fs/filename.h"
#include "fs/gio_ptr.h"
#include "i18n/i18n.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_dispatcher.h"
#include "ui/browser/file_error_text.h"
#include "ui/controls/input.h"
#include "ui/controls/text_editor_view.h"
#include "wayland/popup_surface.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <glib.h>
#include <utility>

bool ScratchpadController::available() {
  if (m_page.choosing()) {
    return false;
  }
  const auto& location = m_page.locationBrowser().model().snapshot().location;
  return m_folder.has_value() || (location && location->isNative());
}

void ScratchpadController::toggle(bool useDock) {
  if (!available()) {
    return;
  }
  if (m_popup || (useDock && m_docked)) {
    close();
    return;
  }
  if (!m_folder || (!m_job && m_text.empty() && m_name == m_defaultName)) {
    m_folder = m_page.locationBrowser().model().snapshot().location;
    if (!m_folder || !m_folder->isNative()) {
      m_folder.reset();
      return;
    }
    const std::unique_ptr<GDateTime, decltype(&g_date_time_unref)> now(g_date_time_new_now_local(), g_date_time_unref);
    const luciole::GString stamp(g_date_time_format(now.get(), "%Y-%m-%d %H%M%S"));
    m_defaultName = i18n::tr("scratchpad.editor.default-name", "date", stamp.get()) + ".txt";
    m_name = m_defaultName;
    m_error.clear();
  }

  m_docked = useDock;
  if (useDock) {
    if (m_dock) {
      (void)m_page.sceneRoot().removeChild(m_dock);
      m_dock = nullptr;
    }
    m_focus = true;
    m_page.surface().requestLayout();
    return;
  }
  auto editor = makeView(true);
  auto* control = editor.get();
  editor->setMinHeight(std::clamp(static_cast<float>(m_page.surface().height()) - 56.0F, 160.0F, 520.0F));
  m_page.showDialog(std::move(editor), DialogWidth::Large);
  if (m_page.popupSurface()) {
    m_popup = control;
    m_page.activePopup().bind(ActivePopup::Kind::Scratchpad, [this] { m_popup = nullptr; });
    m_page.popupDispatcher().setFocus(m_popup->editor().inputArea());
  }
}

std::unique_ptr<TextEditorView> ScratchpadController::makeView(bool popup) {
  auto result = std::make_unique<TextEditorView>(
      popup, i18n::tr("scratchpad.editor.title"), luciole::locationEditText(*m_folder), m_name, m_text,
      TextEditorView::Actions{
          .nameChanged =
              [this](std::string value) {
                m_name = std::move(value);
                sync();
              },
          .textChanged =
              [this](std::string value) {
                m_text = std::move(value);
                sync();
              },
          .save = [this] { save(); },
          .close = [this] { close(); },
          .discard = {},
      }
  );
  result->sync(m_job != nullptr, canSave(), m_error);
  return result;
}

void ScratchpadController::layout(const std::optional<LayoutRect>& bounds) {
  if (!m_docked || !bounds || !m_page.active() || m_page.overlay()) {
    if (m_dock) {
      m_dock->setVisible(false);
    }
    return;
  }
  if (!m_dock) {
    auto editor = makeView(false);
    m_dock = editor.get();
    m_dock->setParticipatesInLayout(false);
    m_dock->setZIndex(21);
    m_page.sceneRoot().addChild(std::move(editor));
  }
  m_dock->setVisible(true);
  m_dock->arrange(m_page.surface().renderTarget().renderer(), *bounds);
  if (std::exchange(m_focus, false)) {
    m_page.dispatcher().setFocus(m_dock->editor().inputArea());
  }
}

bool ScratchpadController::keyboard(const KeyboardEvent& event) {
  if (m_popup && event.pressed && !event.preedit && event.modifiers == 0 && event.sym == XKB_KEY_Escape) {
    close();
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

void ScratchpadController::close() {
  if (m_popup) {
    m_page.dismissPopup();
  } else if (m_docked) {
    m_docked = false;
    m_focus = false;
    m_page.focusFileList();
    m_page.surface().requestLayout();
  }
}

bool ScratchpadController::canSave() const { return m_folder && !m_name.empty() && !m_text.empty(); }

void ScratchpadController::discard() {
  m_folder.reset();
  m_name.clear();
  m_defaultName.clear();
  m_text.clear();
  m_error.clear();
  close();
}

void ScratchpadController::save() {
  if (m_job || !canSave()) {
    return;
  }
  if (const auto problem = luciole::filenameProblem(m_name)) {
    m_error = *problem;
    sync();
    return;
  }
  m_error.clear();
  m_job = m_page.jobs().create<luciole::CreateService>();
  const std::weak_ptr<int> alive = m_lifetime;
  m_job->whenIdle([this, alive](OperationJob& job) {
    if (!alive.expired() && m_job.get() == &job && job.service<luciole::CreateService>().canCreate()) {
      job.service<luciole::CreateService>().create(m_name);
    }
  });
  if (!m_job->service<luciole::CreateService>().prepareText(*m_folder, m_text)) {
    m_job.reset();
    m_error = i18n::tr("create.error.busy");
  }
  sync();
}

bool ScratchpadController::creationChanged(OperationJob& job) {
  if (m_job.get() != &job) {
    return false;
  }
  const auto& snapshot = job.service<luciole::CreateService>().snapshot();
  using Status = luciole::CreateStatus;
  if (job.running() || snapshot.status == Status::Ready) {
    return true;
  }
  if (!job.takeResult()) {
    return true;
  }
  m_job.reset();
  m_error = snapshot.error ? luciole::nameErrorText(*snapshot.error, i18n::tr("create.error.destination-gone"))
                           : std::string{};
  if (snapshot.status == Status::Succeeded || snapshot.status == Status::Partial) {
    auto& browser = m_page.locationBrowser();
    if (browser.model().snapshot().location == m_folder) {
      browser.refresh();
    }
    m_page.actionError(m_error.empty() ? i18n::tr("scratchpad.editor.saved", "name", m_name) : m_error);
    discard();
  }
  sync();
  return true;
}

void ScratchpadController::sync() {
  for (auto* editor : {m_dock, m_popup}) {
    if (editor) {
      editor->sync(m_job != nullptr, canSave(), m_error);
    }
  }
  if (m_popup && m_page.popupSurface()) {
    m_page.popupSurface()->requestLayout();
  }
  m_page.surface().requestLayout();
}

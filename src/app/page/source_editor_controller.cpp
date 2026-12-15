#include "app/page/source_editor_controller.h"

#include "app/page/active_popup.h"
#include "app/page/page_context.h"
#include "browser/browser_controller.h"
#include "browser/location_presentation.h"
#include "core/input/key_symbols.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"
#include "markdown/picture_files.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "thumbnails/structured_preview.h"
#include "ui/controls/input.h"
#include "ui/controls/text_editor_view.h"
#ifdef LUCIOLE_VISUAL_MARKDOWN
#include "ui/controls/markdown_editor_view.h"
#endif
#include "wayland/popup_surface.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <filesystem>
#include <utility>

namespace {
#ifdef LUCIOLE_VISUAL_MARKDOWN
  MarkdownEditorView* formattedView(bool formatted, Flex& view) {
    return formatted ? static_cast<MarkdownEditorView*>(&view) : nullptr;
  }
#else
  constexpr std::nullptr_t formattedView(bool, Flex&) { return nullptr; }
#endif
  TextEditorView* sourceView(bool formatted, Flex& view) {
    return formatted ? nullptr : static_cast<TextEditorView*>(&view);
  }
} // namespace

void SourceEditorController::open(luciole::Location location, bool popup, bool formatted) {
  if (m_location) {
    return;
  }
#ifndef LUCIOLE_VISUAL_MARKDOWN
  formatted = false;
#endif
  if (m_dock) {
    (void)m_page.sceneRoot().removeChild(m_dock);
    m_dock = nullptr;
  }
  m_location = location;
  m_popupMode = popup;
  m_formatted = formatted;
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
            load(*view);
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

std::unique_ptr<Flex> SourceEditorController::makeView() {
  const auto edited = [this](std::string text) {
    m_text = std::move(text);
    m_confirmDiscard = false;
    m_message.clear();
    sync();
  };
  std::unique_ptr<Flex> view;
#ifdef LUCIOLE_VISUAL_MARKDOWN
  if (m_formatted) {
    view = std::make_unique<MarkdownEditorView>(
        m_popupMode, i18n::tr("preview.format.title"), luciole::locationEditText(*m_location),
        MarkdownEditorView::Actions{
            // The editor writes the whole file only after an edit, never for a caret move.
            .changed =
                [this, edited] {
                  if (auto* shown = m_popup ? m_popup : m_dock) {
                    edited(formattedView(true, *shown)->markdown());
                  }
                },
            .save = [this] { save(); },
            .close = [this] { requestClose(); },
            .discard = [this] { close(); },
            .focus = [this](InputArea* area) { focus(area); },
            // Pictures next to the note, read as the preview reads them.
            .picture =
                [native = m_location->nativePath()](
                    const std::string& target, std::function<void(std::shared_ptr<const LoadedImageFile>)> done
                ) {
                  if (!native) {
                    return;
                  }
                  luciole::runJob<std::shared_ptr<const LoadedImageFile>>(
                      [path = *native, target] { return luciole::markdownImage(path, target, nullptr); },
                      [done = std::move(done)](luciole::JobResult<std::shared_ptr<const LoadedImageFile>> result) {
                        done(result ? std::move(*result) : nullptr);
                      }
                  );
                },
        }
    );
  }
#endif
  if (!view) {
    view = std::make_unique<TextEditorView>(
        m_popupMode, i18n::tr("preview.edit.title"), luciole::locationEditText(*m_location), std::nullopt, m_text,
        TextEditorView::Actions{
            .nameChanged = {},
            .textChanged = edited,
            .save = [this] { save(); },
            .close = [this] { requestClose(); },
            .discard = [this] { close(); },
        }
    );
  }
  if (m_document && m_formatted) {
    load(*view);
  }
  syncView(*view);
  return view;
}

void SourceEditorController::load(Flex& view) const {
  if (auto* formatted = formattedView(m_formatted, view)) {
    formatted->load(m_text);
  } else {
    sourceView(m_formatted, view)->editor().setValue(m_text);
  }
}

InputArea* SourceEditorController::focusTarget(Flex& view) const {
  if (auto* formatted = formattedView(m_formatted, view)) {
    return formatted->editorInput();
  }
  return sourceView(m_formatted, view)->editor().inputArea();
}

bool SourceEditorController::ownsInput(Flex& view, const InputArea* focus) const {
  if (auto* formatted = formattedView(m_formatted, view)) {
    return formatted->ownsInput(focus);
  }
  return sourceView(m_formatted, view)->ownsInput(focus);
}

bool SourceEditorController::busy(Flex& view) const {
  if (auto* formatted = formattedView(m_formatted, view)) {
    return formatted->busy();
  }
  return sourceView(m_formatted, view)->busy();
}

void SourceEditorController::syncView(Flex& view) const {
  if (auto* formatted = formattedView(m_formatted, view)) {
    formatted->sync(m_saving, m_message, m_confirmDiscard);
  } else {
    sourceView(m_formatted, view)
        ->sync(m_saving, pendingChanges(), m_message, m_document.has_value(), m_confirmDiscard);
  }
}

void SourceEditorController::focus(InputArea* area) {
  if (m_popup && m_page.popupSurface()) {
    m_page.popupDispatcher().setFocus(area);
  } else if (m_dock) {
    m_page.dispatcher().setFocus(area);
  }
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
    m_page.dispatcher().setFocus(focusTarget(*m_dock));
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
  auto* focused = input.focusedArea();
  if (!view || !view->visible() || !ownsInput(*view, focused)) {
    return false;
  }
  // The formatted text takes Tab and Shift+Tab to indent list items; elsewhere they move the focus.
  if (m_formatted && focused == focusTarget(*view)) {
    focused->dispatchKey(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
    return true;
  }
  if (KeySymbol::isTab(event.sym)) {
    return false;
  }
  // While a save runs, keys go nowhere: not into text the save would drop, nor to the file list behind.
  if (!busy(*view)) {
    input.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
  }
  return true;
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
        m_page.actionError(i18n::tr(m_formatted ? "preview.format.saved" : "preview.edit.saved"));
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

std::optional<luciole::FileDropTarget> SourceEditorController::pictureDrop(float x, float y) {
#ifdef LUCIOLE_VISUAL_MARKDOWN
  if (!m_formatted || m_popupMode || !m_location || m_dock == nullptr || m_saving) {
    return std::nullopt;
  }
  auto* view = formattedView(true, *m_dock);
  const auto note = m_location->nativePath();
  if (!view->overText(x, y) || !note) {
    return std::nullopt;
  }
  return luciole::FileDropTarget{
      .receive =
          [this, ticket = std::weak_ptr(m_request), x, y, folder = std::filesystem::path(*note).parent_path()](
              const luciole::FilePayload& payload, const luciole::DropOptions&, const luciole::DropCompletion& finish
          ) {
            std::vector<std::filesystem::path> files;
            for (const auto& location : payload.locations) {
              if (const auto path = location.nativePath(); path && luciole::markdown::pictureFile(*path)) {
                files.emplace_back(*path);
              }
            }
            if (files.empty() || ticket.expired()) {
              finish(false);
              return;
            }
            luciole::runJob<std::vector<std::string>>(
                [folder, files = std::move(files)] { return luciole::markdown::pictureTargets(folder, files); },
                [this, ticket, x, y, finish](luciole::JobResult<std::vector<std::string>> targets) {
                  const bool placed = targets
                      && !targets->empty()
                      && !ticket.expired()
                      && m_dock != nullptr
                      && m_formatted
                      && !m_popupMode;
                  if (placed) {
                    formattedView(true, *m_dock)->dropPictures(x, y, *targets);
                    sync();
                  }
                  finish(placed);
                }
            );
          },
      .preferred = luciole::DragAction::Copy,
      .copyOnly = true,
  };
#else
  (void)x;
  (void)y;
  return std::nullopt;
#endif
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
  if (auto* view = m_popup ? m_popup : m_dock) {
    syncView(*view);
  }
  if (m_popup && m_page.popupSurface()) {
    if (std::exchange(m_focus, false)) {
      m_page.popupDispatcher().setFocus(focusTarget(*m_popup));
    }
    m_page.popupSurface()->requestLayout();
  }
  m_page.surface().requestLayout();
}

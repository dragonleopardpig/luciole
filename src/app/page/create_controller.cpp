#include "app/page/create_controller.h"

#include "app/operation_hub.h"
#include "app/page/active_popup.h"
#include "app/page/page_context.h"
#include "app/page/rename_controller.h"
#include "app/page/submenu_controller.h"
#include "browser/action_registry.h"
#include "browser/browser_controller.h"
#include "browser/location_presentation.h"
#include "clipboard/text_clipboard.h"
#include "core/ui_phase.h"
#include "fs/filename.h"
#include "i18n/i18n.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "ui/browser/action_shortcuts.h"
#include "ui/browser/file_error_text.h"
#include "ui/controls/context_menu.h"
#include "ui/controls/input.h"
#include "ui/dialogs/link_dialog.h"
#include "ui/dialogs/name_dialog.h"
#include "wayland/popup_surface.h"

#include <algorithm>
#include <exception>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
  std::string createErrorText(const std::optional<luciole::FileError>& error) {
    return error ? luciole::nameErrorText(*error, i18n::tr("create.error.destination-gone")) : std::string{};
  }
} // namespace

CreateController::CreateController(
    PageContext& page, luciole::TemplateCatalog& templates, SubmenuController& submenus, RenameController& rename
)
    : m_page(page), m_templates(templates), m_submenus(submenus), m_rename(rename) {}

bool CreateController::canCreateItem() const {
  return m_page.actionState(luciole::BrowserAction::CreateFolder, m_page.requestFor({})).enabled;
}

bool CreateController::openInline(const luciole::Location& parent, luciole::CreateKind kind) {
  auto& browser = m_page.browser();
  if ((kind != luciole::CreateKind::Folder && kind != luciole::CreateKind::EmptyFile)
      || !parent.isNative()
      || !m_page.active()
      || !browser.searchQuery().empty()
      || !m_page.canInlineRenameInCurrentFolder(nullptr)) {
    return false;
  }
  if (m_rename.editingFile() || m_inlineJob) {
    return true;
  }

  m_page.dismissPopup();
  m_inlineNaming = InlineNaming{&browser, browser.contextSerial()};
  m_inlineJob = m_page.jobs().create<luciole::CreateService>(JobScope::Page);
  auto& creator = m_inlineJob->service<luciole::CreateService>();
  const std::weak_ptr<int> lifetime = m_lifetime;
  auto base = i18n::tr(kind == luciole::CreateKind::Folder ? "create.menu.folder" : "create.menu.file");
  m_inlineJob->whenIdle([this, lifetime, base = std::move(base)](OperationJob& job) {
    if (lifetime.expired()) {
      return;
    }
    auto& creator = job.service<luciole::CreateService>();
    if (creator.snapshot().status == luciole::CreateStatus::Ready && creator.createAvailable(base)) {
      m_page.jobs().follow(job);
    }
  });
  if (!creator.prepare(parent, kind)) {
    m_inlineJob.reset();
    cancelInlineNaming();
    m_page.actionError(i18n::tr("create.error.busy"));
  }
  return true;
}

void CreateController::showDocumentMenu(
    const luciole::ActionRequest& request, luciole::TemplateListing listing, bool loading
) {
  if (!m_page.actionState(luciole::BrowserAction::NewDocument, request).enabled) {
    return;
  }
  auto items = std::make_shared<std::vector<luciole::DocumentTemplate>>(std::move(listing.items));
  const auto& emptyFile = luciole::ActionRegistry::definition(luciole::BrowserAction::CreateFile);
  const auto shortcut = luciole::actionShortcutLabel(luciole::BrowserAction::CreateFile);
  std::vector<ContextMenuControlEntry> entries{
      {.id = -1,
       .label = i18n::tr(emptyFile.labelKey),
       .glyph = std::string(emptyFile.glyph),
       .shortcut = shortcut.empty() ? std::nullopt : std::optional(shortcut)},
      {.label = "", .separator = true}
  };
  for (std::size_t index = 0; index < items->size(); ++index) {
    entries.push_back({.id = static_cast<int>(index), .label = (*items)[index].label, .glyph = "template"});
  }
  if (loading || items->empty() || listing.error) {
    entries.push_back(
        {.label = loading    ? i18n::tr("create.template.loading")
             : listing.error ? luciole::fileErrorText(*listing.error)
                             : i18n::tr("create.template.none"),
         .enabled = false}
    );
  }
  if (listing.truncated) {
    entries.push_back({.label = i18n::tr("create.template.limit-reached"), .enabled = false});
  }
  m_submenus.show(
      std::move(entries),
      [this, request, items](int id) {
        if (!m_page.actionState(luciole::BrowserAction::NewDocument, request).enabled) {
          return;
        }
        if (id == -1) {
          openCreateItem(*request.folder, luciole::CreateKind::EmptyFile);
        } else if (id >= 0 && static_cast<std::size_t>(id) < items->size()) {
          openCreateItem(*request.folder, luciole::CreateKind::Document, (*items)[static_cast<std::size_t>(id)]);
        }
      },
      300.0F
  );
}

void CreateController::openDocumentMenu(const luciole::ActionRequest& request) {
  if (!m_page.actionState(luciole::BrowserAction::NewDocument, request).enabled) {
    return;
  }
  showDocumentMenu(request, {}, true);
  const auto generation = m_submenus.generation();
  m_templates.load([this, request, generation](luciole::TemplateListing listing) {
    if (generation == m_submenus.generation()) {
      showDocumentMenu(request, std::move(listing));
    }
  });
}

void CreateController::openCreateItem(
    luciole::Location parent, luciole::CreateKind kind, std::optional<luciole::DocumentTemplate> source
) {
  if (!canCreateItem() || m_page.browser().model().snapshot().location != parent) {
    m_page.actionError(i18n::tr("create.error.no-writable-folder"));
    return;
  }
  if (!source && openInline(parent, kind)) {
    return;
  }
  const bool document = kind == luciole::CreateKind::Document;
  const auto display = source ? luciole::filenameDisplayText(source->name) : std::string{};
  auto editor = std::make_unique<NameDialog>(
      m_page.dialogWidth(DialogWidth::Small),
      kind == luciole::CreateKind::Folder ? i18n::tr("create.menu.folder")
          : document                      ? i18n::tr("create.menu.document")
                                          : i18n::tr("create.menu.file"),
      kind == luciole::CreateKind::Folder ? "folder-plus" : "file-plus",
      source                                    ? display
          : kind == luciole::CreateKind::Folder ? i18n::tr("create.menu.folder")
                                                : i18n::tr("create.menu.file"),
      source ? i18n::tr("create.template.from", "template", source->label) : "", luciole::filenameProblem,
      [this](std::string name) { submitCreateItem(std::move(name)); }, [this] { m_page.dismissPopup(); },
      i18n::tr("common.create"), i18n::tr("common.creating"), luciole::locationEditText(parent)
  );
  auto* control = editor.get();
  m_page.showDialog(std::move(editor), DialogWidth::Small);
  if (m_page.popupSurface() != nullptr) {
    m_page.activePopup().bind(ActivePopup::Kind::CreateItem, [this] { closeCreation(); });
    m_createEditor = control;
    m_createParent = std::move(parent);
    m_creationPreparing = true;
    control->setSaving(true);
    m_job = m_page.jobs().create<luciole::CreateService>(JobScope::Page);
    auto& creator = m_job->service<luciole::CreateService>();
    if (!(source ? creator.prepareTemplate(*m_createParent, std::move(*source))
                 : creator.prepare(*m_createParent, kind))) {
      control->showError(i18n::tr("create.error.busy"));
    }
  }
}

void CreateController::openImagePaste(luciole::ClipboardImage image, luciole::Location parent) {
  if (!canCreateItem() || m_page.browser().model().snapshot().location != parent) {
    m_page.actionError(i18n::tr("create.error.no-paste-folder"));
    return;
  }
  auto editor = std::make_unique<NameDialog>(
      m_page.dialogWidth(DialogWidth::Small), i18n::tr("create.paste.title"), "photo",
      i18n::tr("create.paste.default-name") + "." + image.extension, "", luciole::filenameProblem,
      [this](std::string name) { submitCreateItem(std::move(name)); }, [this] { m_page.dismissPopup(); },
      i18n::tr("create.dialog.save"), i18n::tr("common.saving"), luciole::locationEditText(parent)
  );
  auto* control = editor.get();
  m_page.showDialog(std::move(editor), DialogWidth::Small);
  if (m_page.popupSurface() != nullptr) {
    m_page.activePopup().bind(ActivePopup::Kind::CreateItem, [this] { closeCreation(); });
    m_createEditor = control;
    m_createParent = std::move(parent);
    m_creationPreparing = true;
    control->setSaving(true);
    m_job = m_page.jobs().create<luciole::CreateService>(JobScope::Page);
    auto& creator = m_job->service<luciole::CreateService>();
    if (!creator.prepareImage(*m_createParent, std::move(image.bytes))) {
      control->showError(i18n::tr("create.error.busy"));
    }
  }
}

void CreateController::submitCreateItem(std::string name) {
  if (m_createEditor == nullptr || !m_createParent || !m_job) {
    return;
  }
  auto& browser = m_page.browser();
  if (browser.model().snapshot().location != m_createParent || !browser.searchQuery().empty()) {
    m_createEditor->showError(i18n::tr("create.error.destination-changed"));
    return;
  }
  auto& creator = m_job->service<luciole::CreateService>();
  if (creator.create(std::move(name))) {
    m_page.jobs().follow(*m_job);
    m_createEditor->setSaving(true);
  } else {
    m_createEditor->showError(
        creator.snapshot().error ? createErrorText(creator.snapshot().error)
                                 : i18n::tr("create.error.destination-unavailable")
    );
  }
}

void CreateController::openLinkDialog(const luciole::DirectoryEntry& target) {
  if (!m_page.actionState(luciole::BrowserAction::CreateLink, m_page.requestFor({target})).enabled
      || !m_page.targetsCurrent({target})) {
    m_page.actionError(i18n::tr("create.error.not-linkable"));
    return;
  }
  const auto location = target.location();
  const auto parent = location.parent();
  if (!parent) {
    m_page.actionError(i18n::tr("create.error.source-no-parent"));
    return;
  }
  const auto& base = *parent;
  const float width = m_page.dialogWidth(DialogWidth::Medium);
  auto root = std::make_unique<LinkDialog>(
      width, luciole::locationEditText(location), i18n::tr("create.link.default-name", "name", target.displayName()),
      luciole::locationEditText(base), target.type == luciole::FileType::Regular && !target.symlink,
      [this, base](std::string name, const std::string& path, luciole::CreateKind kind) {
        if (!m_linkDialog || !m_job) {
          return;
        }
        try {
          const auto parent = luciole::resolveLocationText(path, base);
          auto& creator = m_job->service<luciole::CreateService>();
          if (creator.createLink(parent, std::move(name), kind)) {
            m_page.jobs().follow(*m_job);
            m_linkDialog->setSaving(true);
          } else {
            m_linkDialog->showError(
                creator.snapshot().error ? createErrorText(creator.snapshot().error)
                                         : i18n::tr("create.error.source-unavailable")
            );
          }
        } catch (const std::exception& error) {
          m_linkDialog->showError(error.what());
        }
        m_page.popupSurface()->requestLayout();
      },
      [this] { m_page.dismissPopup(); }
  );
  auto* dialog = root.get();
  m_page.showDialog(std::move(root), DialogWidth::Medium);
  if (m_page.popupSurface()) {
    m_page.activePopup().bind(ActivePopup::Kind::Link, [this] { closeCreation(); });
    m_linkDialog = dialog;
    m_linkPreparing = true;
    m_page.popupDispatcher().setFocusChangeCallback([this](InputArea*, InputArea* focused) {
      if (m_linkDialog) {
        m_linkDialog->reveal(focused);
        m_page.popupSurface()->requestLayout();
      }
    });
    dialog->setSaving(true);
    m_job = m_page.jobs().create<luciole::CreateService>(JobScope::Page);
    if (!m_job->service<luciole::CreateService>().prepareLink(target)) {
      dialog->setSaving(false);
      dialog->showError(i18n::tr("create.error.busy"));
    }
  }
}

void CreateController::changed(OperationJob& job) {
  if (&job == m_inlineJob.get()) {
    if (!job.running() && job.takeResult()) {
      const auto finished = std::move(m_inlineJob);
      finishInline(*finished);
    }
  } else if (&job == m_job.get()) {
    m_dirty = true;
  } else if (!job.running() && job.takeResult()) {
    // A job whose dialog closed.
    sync(job);
  }
}

void CreateController::onFrame() {
  if (std::exchange(m_dirty, false) && m_job) {
    sync(*m_job);
  }
  renameCreatedItem();
}

void CreateController::finishInline(const OperationJob& job) {
  const auto& snapshot = job.service<luciole::CreateService>().snapshot();
  if ((snapshot.status != luciole::CreateStatus::Succeeded && snapshot.status != luciole::CreateStatus::Partial)
      || m_page.browser().model().snapshot().location != snapshot.parent) {
    cancelInlineNaming();
    sync(job);
    return;
  }
  m_page.setActionMessage(createErrorText(snapshot.error));
  if (m_inlineNaming && snapshot.destination && snapshot.destinationIdentity) {
    m_inlineNaming->location = snapshot.destination;
    m_inlineNaming->identity = snapshot.destinationIdentity;
  } else {
    cancelInlineNaming();
  }
  m_page.browser().refresh();
}

void CreateController::renameCreatedItem() {
  if (!m_inlineNaming || !m_inlineNaming->location) {
    return;
  }
  auto& browser = m_page.browser();
  if (m_inlineNaming->browser != &browser
      || m_inlineNaming->context != browser.contextSerial()
      || !m_page.active()
      || m_page.overlay()
      || m_rename.editingFile()) {
    cancelInlineNaming();
    return;
  }
  const auto& model = browser.model();
  if (model.snapshot().status == luciole::DirectoryStatus::Loading || m_page.popupSurface()) {
    return;
  }
  const auto naming = std::exchange(m_inlineNaming, std::nullopt);
  for (const auto id : model.rows()) {
    const auto* entry = model.entry(id);
    if (entry && entry->location() == *naming->location && entry->identity() == naming->identity) {
      m_rename.openFileRename(*entry);
      break;
    }
  }
}

void CreateController::sync(const OperationJob& job) {
  const auto& creator = job.service<luciole::CreateService>();
  if (creator.busy()) {
    return;
  }
  const bool dialog = &job == m_job.get();
  auto* createEditor = dialog ? m_createEditor : nullptr;
  auto* linkDialog = dialog ? m_linkDialog : nullptr;
  const auto& snapshot = creator.snapshot();
  if (snapshot.status == luciole::CreateStatus::Succeeded || snapshot.status == luciole::CreateStatus::Partial) {
    auto message = createErrorText(snapshot.error);
    if (job.historyReplay() != HistoryReplay::None) {
      message = (snapshot.retireHistory                           ? i18n::tr("create.toast.reversal-attention")
                     : job.historyReplay() == HistoryReplay::Undo ? i18n::tr("create.toast.undone")
                                                                  : i18n::tr("create.toast.redone"))
          + (message.empty() ? std::string{} : " " + message);
    }
    if (linkDialog && !snapshot.error && snapshot.parent) {
      message = i18n::tr("create.toast.link-created", "location", luciole::locationEditText(*snapshot.parent));
    }
    m_page.setActionMessage(std::move(message));
    auto& browser = m_page.browser();
    if (browser.model().snapshot().location == snapshot.parent) {
      std::vector<luciole::Location> reveal;
      if (snapshot.destination && !snapshot.removed) {
        reveal.push_back(*snapshot.destination);
      }
      m_page.revealOnReload(std::move(reveal));
      browser.refresh();
    }
    if (createEditor != nullptr || linkDialog != nullptr) {
      m_createEditor = nullptr;
      m_page.dismissPopup();
    }
  } else if (linkDialog) {
    linkDialog->setSaving(false);
    linkDialog->showError(createErrorText(snapshot.error));
    if (std::exchange(m_linkPreparing, false)) {
      m_page.popupDispatcher().setFocus(linkDialog->nameInput()->inputArea());
      linkDialog->nameInput()->selectAll();
    }
    m_page.popupSurface()->requestLayout();
  } else if (createEditor == nullptr) {
    if (snapshot.status == luciole::CreateStatus::Error) {
      m_page.actionError(
          job.historyReplay() == HistoryReplay::Undo
              ? i18n::tr("create.error.undo-failed", "error", createErrorText(snapshot.error))
              : job.historyReplay() == HistoryReplay::Redo
              ? i18n::tr("create.error.redo-failed", "error", createErrorText(snapshot.error))
              : i18n::tr("create.error.failed", "error", createErrorText(snapshot.error))
      );
    }
  } else if (snapshot.status == luciole::CreateStatus::Ready || snapshot.status == luciole::CreateStatus::Error) {
    createEditor->setSaving(false);
    createEditor->showError(createErrorText(snapshot.error));
    if (std::exchange(m_creationPreparing, false)) {
      m_page.popupDispatcher().setFocus(createEditor->input()->inputArea());
      if (snapshot.kind == luciole::CreateKind::Document || snapshot.kind == luciole::CreateKind::Image) {
        const auto& value = createEditor->input()->value();
        createEditor->input()->selectRange(0, luciole::filenameStemLength(value, false));
      } else {
        createEditor->input()->selectAll();
      }
    }
    m_page.popupSurface()->requestLayout();
  }
}

void CreateController::closeCreation() {
  if (m_createParent || m_linkDialog) {
    // Creating goes on for the page that takes the job over once this page left its window.
    if (m_job && (m_page.jobs().attached() || !m_job->running())) {
      m_job->cancel();
    }
    m_page.focusFileList();
  }
  m_job.reset();
  m_createEditor = nullptr;
  m_linkDialog = nullptr;
  m_linkPreparing = false;
  m_createParent.reset();
  m_creationPreparing = false;
}

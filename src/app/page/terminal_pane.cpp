#include "app/page/terminal_pane.h"

#include "app/page/page_context.h"
#include "clipboard/text_clipboard.h"
#include "config/keybinds.h"
#include "core/deferred_call.h"
#include "cursor-shape-v1-client-protocol.h"
#include "fs/location.h"
#include "i18n/i18n.h"
#include "render/scene/input_dispatcher.h"
#include "ui/builders.h"
#include "ui/controls/terminal_view.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/style.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

namespace {
  constexpr std::size_t kMaxTabs = 12;
  constexpr float kMinimumHeight = 90.0F;
} // namespace

std::unique_ptr<Flex> luciole::TerminalPane::build() {
  return ui::column(
      {.out = &m_panel,
       .align = FlexAlign::Stretch,
       .fill = colorSpecFromRole(ColorRole::SurfaceContainerLow),
       .clipChildren = true,
       .visible = false,
       .participatesInLayout = false},
      ui::inputArea(
          {.configure =
               [this](InputArea& area) {
                 area.setFrameSize(1.0F, 5.0F);
                 area.setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ROW_RESIZE);
                 area.setOnPress([this](const InputArea::PointerData& event) {
                   if (event.pressed && event.button == BTN_LEFT) {
                     m_dragOrigin = event.sceneY;
                     m_dragHeight = m_panel->height();
                   }
                 });
                 area.setOnMotion([this, &area](const InputArea::PointerData& event) {
                   if (area.pressed()) {
                     float x = 0.0F, y = 0.0F;
                     Node::mapToScene(&area, event.localX, event.localY, x, y);
                     m_height = std::max(kMinimumHeight, m_dragHeight + m_dragOrigin - y);
                     setAvailableHeight(m_availableHeight);
                     m_page.requestSync();
                   }
                 });
               }}
      ),
      ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceXs, .paddingH = Style::spaceSm},
          ui::button(
              {.out = &m_previous,
               .glyph = "chevron-left",
               .controlHeight = Style::controlHeightSm,
               .variant = ButtonVariant::Ghost,
               .tooltip = i18n::tr("terminal.tab.previous"),
               .onClick = [this] { step(-1); }}
          ),
          ui::button(
              {.out = &m_next,
               .glyph = "chevron-right",
               .controlHeight = Style::controlHeightSm,
               .variant = ButtonVariant::Ghost,
               .tooltip = i18n::tr("terminal.tab.next"),
               .onClick = [this] { step(1); }}
          ),
          ui::label(
              {.out = &m_title,
               .fontSize = Style::fontSizeCaption,
               .maxLines = 1,
               .flexGrow = 1.0F,
               .configure = [](Label& label) { label.setUseMarkup(false); }}
          ),
          ui::button(
              {.out = &m_add,
               .glyph = "plus",
               .controlHeight = Style::controlHeightSm,
               .variant = ButtonVariant::Ghost,
               .tooltip = i18n::tr("terminal.tab.new"),
               .onClick =
                   [this] {
                     if (auto* active = current()) {
                       auto directory = active->currentDirectory();
                       add(directory.empty() ? m_tabs[m_index].directory : std::move(directory));
                     }
                   }}
          ),
          ui::button(
              {.glyph = "x",
               .controlHeight = Style::controlHeightSm,
               .variant = ButtonVariant::Ghost,
               .tooltip = i18n::tr("terminal.hide"),
               .onClick = [this] { hide(); }}
          )
      ),
      ui::column({.out = &m_content, .align = FlexAlign::Stretch, .clipChildren = true, .flexGrow = 1.0F})
  );
}

bool luciole::TerminalPane::open(const Location& location) {
  if (m_page.choosing() || !m_panel || std::filesystem::exists("/.flatpak-info")) {
    return false;
  }
  const auto directory = location.nativePath();
  if (!directory) {
    return false;
  }
  if (auto* tab = current(); tab && tab->inDirectory(*directory)) {
    show(true);
    select(m_index, true);
    return true;
  }
  for (std::size_t index = 0; index < m_tabs.size(); ++index) {
    if (m_tabs[index].view->inDirectory(*directory)) {
      show(true);
      select(index, true);
      return true;
    }
  }
  return add(*directory);
}

bool luciole::TerminalPane::add(std::string directory) {
  if (m_tabs.size() >= kMaxTabs) {
    // Show the shells, so one can be closed.
    show(true);
    select(m_index, true);
    m_page.actionError(i18n::tr("terminal.error.tab-limit"));
    return true;
  }
  const auto id = m_nextId++;
  const std::weak_ptr<int> lifetime = m_lifetime;
  auto view = std::make_unique<TerminalView>(
      m_page.clipboard(),
      TerminalView::Actions{
          .exited =
              [this, lifetime, id] {
                DeferredCall::callLater([this, lifetime, id] {
                  if (!lifetime.expired()) {
                    close(id);
                  }
                });
              },
          .error =
              [this, lifetime](std::string message) {
                if (!lifetime.expired()) {
                  m_page.actionError(std::move(message));
                }
              },
          .confirmPaste =
              [this, lifetime](auto paste) {
                if (!lifetime.expired()) {
                  confirmPaste(std::move(paste));
                }
              },
          .modifiers = [this, lifetime]() -> std::uint32_t { return lifetime.expired() ? 0 : m_modifiers(); },
      }
  );
  if (!view->start(directory)) {
    m_page.actionError(i18n::tr("terminal.error.start"));
    return true;
  }
  auto* tab = view.get();
  m_content->addChild(std::move(view));
  m_tabs.push_back({tab, std::move(directory), id});
  show(true);
  select(m_tabs.size() - 1, true);
  return true;
}

void luciole::TerminalPane::closeAll() {
  if (m_tabs.empty()) {
    return;
  }
  // Removing a view ends its shell.
  for (const auto& tab : m_tabs) {
    m_content->removeChild(tab.view);
  }
  m_tabs.clear();
  m_index = 0;
  m_panel->setVisible(false);
  m_panel->setParticipatesInLayout(false);
}

luciole::TerminalView* luciole::TerminalPane::current() const {
  return m_tabs.empty() ? nullptr : m_tabs[m_index].view;
}

void luciole::TerminalPane::show(bool visible) {
  m_panel->setVisible(visible);
  m_panel->setParticipatesInLayout(visible);
  m_page.requestSync();
}

bool luciole::TerminalPane::hide() {
  if (!m_panel || !m_panel->visible()) {
    return false;
  }
  show(false);
  m_page.focusFileList();
  return true;
}

void luciole::TerminalPane::close(unsigned id) {
  const auto found = std::ranges::find(m_tabs, id, &Tab::id);
  if (found == m_tabs.end()) {
    return;
  }
  const auto index = static_cast<std::size_t>(found - m_tabs.begin());
  const bool wasFocused = found->view->focused();
  m_content->removeChild(found->view);
  m_tabs.erase(found);
  if (m_tabs.empty()) {
    if (wasFocused) {
      hide();
    } else {
      show(false);
    }
    m_index = 0;
  } else {
    select(std::min(m_index - (index < m_index ? 1 : 0), m_tabs.size() - 1), wasFocused);
  }
}

void luciole::TerminalPane::select(std::size_t index, bool focus) {
  m_index = index;
  for (auto& tab : m_tabs) {
    tab.view->setVisible(tab.view == current());
    tab.view->setParticipatesInLayout(tab.view == current());
  }
  m_previous->setEnabled(m_tabs.size() > 1);
  m_next->setEnabled(m_tabs.size() > 1);
  m_add->setEnabled(m_tabs.size() < kMaxTabs);
  const auto path = std::filesystem::path(m_tabs[index].directory);
  const auto name = path.filename().empty() ? path.native() : path.filename().native();
  m_title->setText(std::format("{}  ·  {} / {}", name, index + 1, m_tabs.size()));
  if (focus && m_page.active() && m_panel->visible()) {
    m_page.dispatcher().setFocus(current());
  }
  m_page.requestSync();
}

void luciole::TerminalPane::step(int direction) {
  const auto count = static_cast<int>(m_tabs.size());
  if (count > 1) {
    select(static_cast<std::size_t>((static_cast<int>(m_index) + direction + count) % count), true);
  }
}

void luciole::TerminalPane::setAvailableHeight(float height) {
  m_availableHeight = height;
  if (!m_panel) {
    return;
  }
  const float panelHeight = std::clamp(m_height, kMinimumHeight, std::max(kMinimumHeight, height * 0.6F));
  m_panel->setMinHeight(panelHeight);
  m_panel->setMaxHeight(panelHeight);
}

bool luciole::TerminalPane::key(const KeyboardEvent& event) {
  auto* tab = current();
  if (!tab || !m_panel->visible() || !tab->focused() || m_page.popupSurface() || m_page.overlay()) {
    return false;
  }
  if (keybindMatches(KeybindCommand::Terminal, event.sym, event.modifiers)) {
    if (event.pressed && !event.repeat) {
      hide();
    }
    return true;
  }
  const auto sym = xkb_keysym_to_lower(event.sym);
  if (event.modifiers == (KeyMod::Ctrl | KeyMod::Shift) && (sym == XKB_KEY_t || sym == XKB_KEY_w)) {
    if (event.pressed && !event.repeat) {
      if (sym == XKB_KEY_t) {
        auto path = tab->currentDirectory();
        add(path.empty() ? m_tabs[m_index].directory : std::move(path));
      } else {
        close(m_tabs[m_index].id);
      }
    }
    return true;
  }
  if (event.modifiers == KeyMod::Ctrl && m_tabs.size() > 1 && (sym == XKB_KEY_Page_Up || sym == XKB_KEY_Page_Down)) {
    if (event.pressed && !event.repeat) {
      step(sym == XKB_KEY_Page_Up ? -1 : 1);
    }
    return true;
  }
  tab->key(event);
  return true;
}

void luciole::TerminalPane::confirmPaste(std::function<void()> paste) {
  if (!m_page.active() || m_page.popupSurface() || !m_page.popupAvailable()) {
    return;
  }
  auto dismiss = [this] { m_page.dismissPopup(); };
  auto body = ui::column(
      {.align = FlexAlign::Stretch, .gap = Style::spaceMd},
      dialogHeader(i18n::tr("terminal.paste.title"), "terminal", dismiss),
      ui::label({.text = i18n::tr("terminal.paste.description"), .maxLines = 0}),
      ui::row(
          {.justify = FlexJustify::End, .gap = Style::spaceSm},
          ui::button({.text = i18n::tr("common.cancel"), .onClick = dismiss}),
          ui::button(
              {.text = i18n::tr("terminal.paste.action"),
               .variant = ButtonVariant::Primary,
               .onClick = [dismiss, paste = std::move(paste)] {
                 dismiss();
                 paste();
               }}
          )
      )
  );
  applyDialogStyle(*body);
  m_page.showDialog(std::move(body), DialogWidth::Small);
}

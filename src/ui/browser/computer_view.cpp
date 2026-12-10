#include "ui/browser/computer_view.h"

#include "browser/location_presentation.h"
#include "config/keybinds.h"
#include "core/input/key_symbols.h"
#include "i18n/i18n.h"
#include "ui/browser/drive_glyph.h"
#include "ui/browser/places_sidebar.h"
#include "ui/builders.h"

#include <algorithm>
#include <glib.h>
#include <utility>

namespace {
  class DriveCard final : public Flex {
  public:
    DriveCard() {
      setDirection(FlexDirection::Vertical);
      setAlign(FlexAlign::Stretch);
      setJustify(FlexJustify::Center);
      setGap(Style::spaceXs);
      setPadding(Style::spaceMd);
      setStyleRadius(Style::radiusMd);
      const auto literal = [](Label& label) { label.setUseMarkup(false); };
      addChild(
          ui::row(
              {.align = FlexAlign::Center, .gap = Style::spaceSm},
              ui::glyph({.out = &icon, .glyphSize = 22.0F, .color = colorSpecFromRole(ColorRole::Primary)}),
              ui::label({.out = &name, .fontWeight = FontWeight::SemiBold, .flexGrow = 1, .configure = literal})
          )
      );
      addChild(
          ui::label(
              {.out = &path,
               .fontSize = Style::fontSizeCaption,
               .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
               .ellipsize = TextEllipsize::Middle,
               .configure = literal}
          )
      );
      addChild(
          ui::progressBar({.out = &capacity, .track = colorSpecFromRole(ColorRole::OutlineVariant), .height = 5.0F})
      );
      addChild(
          ui::label(
              {.out = &usage,
               .fontSize = Style::fontSizeCaption,
               .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
               .configure = literal}
          )
      );
    }

    Glyph* icon = nullptr;
    Label* name = nullptr;
    Label* path = nullptr;
    Label* usage = nullptr;
    ProgressBar* capacity = nullptr;
  };

  std::string drivePath(const luciole::Drive& drive) {
    if (drive.root || drive.activation) {
      return luciole::locationEditText(drive.root ? *drive.root : *drive.activation);
    }
    return drive.deviceSource;
  }
} // namespace

std::string luciole::driveStatusText(const Drive& drive) {
  if (drive.root) {
    return i18n::tr("computer.mounted");
  }
  if (drive.activation) {
    return i18n::tr("computer.automount");
  }
  return i18n::tr(drive.locked ? "computer.locked" : "computer.not-mounted");
}

luciole::ComputerView::ComputerView() {
  setAdapter(this);
  setFlexGrow(1);
  setColumnGap(Style::spaceSm);
  setRowGap(Style::spaceSm);
  setSquareCells(false);
  focusArea()->setRetainsFocusOnPointerRelease(true);
  focusArea()->setTabFocusKey("computer-drives");
}

luciole::ComputerView::~ComputerView() { setAdapter(nullptr); }

void luciole::ComputerView::sync(const std::vector<Drive>& drives, ViewMode mode, ActivationMode activationMode) {
  const bool rows = mode == ViewMode::List || mode == ViewMode::Miller;
  setColumns(rows ? 1 : 0);
  setMinCellWidth(mode == ViewMode::Compact ? 218.0F : 270.0F);
  setCellHeight(mode == ViewMode::Compact || rows ? 96.0F : 116.0F);
  m_singleClick = activationMode == ActivationMode::SingleClick;
  auto sorted = drives;
  // File System stays first; drives retain their device identity as their status or label changes.
  std::ranges::stable_sort(sorted, [](const Drive& a, const Drive& b) {
    if (a.key == "root" || b.key == "root") {
      return a.key == "root" && b.key != "root";
    }
    return g_utf8_collate(a.label.c_str(), b.label.c_str()) < 0;
  });
  if (sorted == m_drives) {
    return;
  }
  m_drives = std::move(sorted);
  std::erase_if(m_selected, [this](const auto& key) { return !indexOf(key); });
  if (!indexOf(m_cursor)) {
    m_cursor.clear();
  }
  if (!indexOf(m_anchor)) {
    m_anchor.clear();
  }
  setSelectedIndex(indexOf(m_cursor), false);
  notifyDataChanged();
}

std::unique_ptr<Node> luciole::ComputerView::createTile() { return std::make_unique<DriveCard>(); }

void luciole::ComputerView::bindTile(Node& tile, std::size_t index, bool, bool hovered) {
  auto& card = static_cast<DriveCard&>(tile);
  const auto& drive = m_drives[index];
  const bool selected = m_selected.contains(drive.key);
  card.setFill(colorSpecFromRole(
      selected      ? ColorRole::SecondaryContainer
          : hovered ? ColorRole::SurfaceContainerHigh
                    : ColorRole::SurfaceContainer
  ));
  card.setBorder(colorSpecFromRole(drive.key == m_cursor ? ColorRole::Primary : ColorRole::OutlineVariant), 1);
  const auto textColor = colorSpecFromRole(selected ? ColorRole::OnSecondaryContainer : ColorRole::OnSurface);
  card.icon->setGlyph(drive.locked ? "lock" : driveGlyph(drive));
  card.name->setColor(textColor);
  card.name->setText(drive.label);
  const auto path = drivePath(drive);
  card.path->setText(path);
  card.path->setParticipatesInLayout(!path.empty());
  card.path->setVisible(!path.empty());
  const bool hasCapacity = drive.usage && drive.usage->size > 0;
  card.capacity->setParticipatesInLayout(hasCapacity);
  card.capacity->setVisible(hasCapacity);
  if (hasCapacity) {
    const double used = static_cast<double>(drive.usage->used) / static_cast<double>(drive.usage->size);
    card.capacity->setProgress(static_cast<float>(used));
    if (used >= 0.9) {
      card.capacity->setFill(colorSpecFromRole(ColorRole::Error));
    } else if (used >= 0.75) {
      card.capacity->setFill(rgbHex(0xcd8c25));
    } else {
      card.capacity->setFill(colorSpecFromRole(ColorRole::Primary));
    }
  }
  card.usage->setText(
      hasCapacity      ? driveSpaceText(*drive.usage, false)
          : drive.root ? i18n::tr("computer.capacity-unavailable")
                       : driveStatusText(drive)
  );
}

std::string luciole::ComputerView::itemTooltip(std::size_t index) const {
  const auto& drive = m_drives[index];
  const auto path = drivePath(drive);
  auto tooltip = drive.label;
  if (!path.empty()) {
    tooltip += "\n" + path;
  }
  if (drive.usage && drive.usage->size > 0) {
    tooltip += "\n" + driveSpaceText(*drive.usage);
  }
  return tooltip;
}

std::optional<std::size_t> luciole::ComputerView::indexOf(const std::string& key) const {
  const auto found = std::ranges::find(m_drives, key, &Drive::key);
  return found == m_drives.end() ? std::nullopt : std::optional<std::size_t>(found - m_drives.begin());
}

void luciole::ComputerView::refreshSelection(bool reveal) {
  setSelectedIndex(indexOf(m_cursor), reveal);
  for (std::size_t i = 0; i < m_drives.size(); ++i) {
    notifyItemChanged(i);
  }
  if (selectionChanged) {
    selectionChanged();
  }
}

void luciole::ComputerView::select(std::size_t index, std::uint32_t mods, bool pointer) {
  const auto anchor = indexOf(m_anchor).value_or(indexOf(m_cursor).value_or(index));
  m_cursor = m_drives[index].key;
  if ((mods & KeyMod::Shift) != 0) {
    m_anchor = m_drives[anchor].key;
    if ((mods & KeyMod::Ctrl) == 0) {
      m_selected.clear();
    }
    const auto [first, last] = std::minmax(index, anchor);
    for (std::size_t i = first; i <= last; ++i) {
      m_selected.insert(m_drives[i].key);
    }
  } else {
    m_anchor = m_cursor;
    if ((mods & KeyMod::Ctrl) == 0) {
      m_selected = {m_cursor};
    } else if (pointer && !m_selected.erase(m_cursor)) {
      m_selected.insert(m_cursor);
    }
  }
  refreshSelection(!pointer);
}

bool luciole::ComputerView::onPointerPress(std::size_t index, float, float, float, float) {
  const auto mods = modifiers ? modifiers() : 0;
  m_pressed = mods == 0 ? m_drives[index].key : std::string{};
  if (mods) {
    m_lastClick.clear();
  }
  select(index, mods, true);
  return true;
}

bool luciole::ComputerView::onPointerDrag(std::optional<std::size_t>, float, float, float, float) {
  onPointerCancel();
  return false;
}

VirtualGridAdapter::PointerReleaseResult luciole::ComputerView::onPointerRelease(std::optional<std::size_t> index) {
  const auto pressed = std::exchange(m_pressed, std::string{});
  if (pressed.empty()
      || !index
      || *index >= m_drives.size()
      || m_drives[*index].key != pressed
      || (modifiers && modifiers() != 0)) {
    m_lastClick.clear();
    return {};
  }
  const auto now = std::chrono::steady_clock::now();
  const bool activate =
      m_singleClick || (m_lastClick == pressed && now - m_lastClickTime < std::chrono::milliseconds(400));
  m_lastClick = activate ? std::string{} : pressed;
  m_lastClickTime = now;
  return {.rebind = false, .activateIndex = activate ? index : std::nullopt};
}

void luciole::ComputerView::onPointerCancel() {
  m_pressed.clear();
  m_lastClick.clear();
}

bool luciole::ComputerView::onBackgroundPointerPress() {
  onPointerCancel();
  m_selected.clear();
  m_cursor.clear();
  m_anchor.clear();
  refreshSelection();
  return false;
}

void luciole::ComputerView::onActivate(std::size_t index) {
  if (open) {
    open(m_drives[index].key);
  }
}

void luciole::ComputerView::onSecondaryActivate(std::size_t index, float x, float y) {
  onPointerCancel();
  if (!m_selected.contains(m_drives[index].key)) {
    select(index, 0, true);
  } else {
    m_cursor = m_drives[index].key;
    refreshSelection();
  }
  if (menu) {
    menu(m_drives[index].key, x, y);
  }
}

bool luciole::ComputerView::key(std::uint32_t sym, std::uint32_t mods) {
  if (m_drives.empty()) {
    return false;
  }
  const auto current = indexOf(m_cursor);
  const auto index = current.value_or(0);
  if (mods == 0 && KeySymbol::isEscape(sym) && !m_selected.empty()) {
    onBackgroundPointerPress();
    return true;
  }
  if (keybindMatches(KeybindCommand::SelectAll, sym, mods)) {
    for (const auto& drive : m_drives) {
      m_selected.insert(drive.key);
    }
    m_cursor = m_anchor = m_drives[index].key;
    refreshSelection(true);
    return true;
  }
  if (keybindMatches(KeybindCommand::ContextMenu, sym, mods)) {
    float x = 0, y = 0;
    if (absoluteAnchorForIndex(index, x, y)) {
      onSecondaryActivate(index, x, y);
    }
    return true;
  }
  if (KeySymbol::isEnter(sym)) {
    const auto key = m_drives[index].key;
    if (keybindMatches(KeybindCommand::Properties, sym, mods) && properties) {
      properties(key);
    } else if (keybindMatches(KeybindCommand::OpenInOtherPane, sym, mods) && openBeside) {
      openBeside(key, true);
    } else if (keybindMatches(KeybindCommand::OpenInNewTab, sym, mods) && openBeside) {
      openBeside(key, false);
    } else if (mods == 0) {
      onActivate(index);
    } else {
      return false;
    }
    return true;
  }
  if ((mods & ~(KeyMod::Ctrl | KeyMod::Shift)) != 0) {
    return false;
  }
  auto next = index;
  switch (sym) {
  case XKB_KEY_Left:
    next = horizontalIndex(index, -1);
    break;
  case XKB_KEY_Right:
    next = horizontalIndex(index, 1);
    break;
  case XKB_KEY_Up:
    next = verticalIndex(index, -1);
    break;
  case XKB_KEY_Down:
    next = verticalIndex(index, 1);
    break;
  case XKB_KEY_Home:
    next = 0;
    break;
  case XKB_KEY_End:
    next = m_drives.size() - 1;
    break;
  case XKB_KEY_Page_Up:
    next = verticalIndex(index, -1, true);
    break;
  case XKB_KEY_Page_Down:
    next = verticalIndex(index, 1, true);
    break;
  case XKB_KEY_space:
    select(index, mods, true);
    return true;
  default:
    return false;
  }
  const bool endpoint = sym == XKB_KEY_Home || sym == XKB_KEY_End;
  select(current || endpoint ? next : 0, mods, false);
  return true;
}

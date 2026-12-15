#include "browser/miller_columns.h"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

void luciole::MillerColumns::notify() const {
  if (m_changed) {
    m_changed();
  }
}

std::unique_ptr<luciole::MillerColumns::Column>
luciole::MillerColumns::makeColumn(BrowserController& source, const Location& location, bool inheritHistory) {
  auto column = std::make_unique<Column>(Column{
      ++m_nextId,
      std::make_unique<BrowserController>(
          source.defaultSort(), source.model().filter().showHidden, source.model().filter().showBackups
      ),
      location, std::nullopt, defaultWidth
  });
  column->browser->setFolderViews(source.folderViews());
  column->browser->model().setGroupingEnabled(false);
  column->browser->setSearchRecursive(source.searchRecursive());
  column->browser->setSearchContents(source.searchContents());
  column->browser->setFolderSizeLimit(source.folderSizeLimit());
  column->browser->setFolderSizeEnabled(source.folderSizeEnabled());
  // File pickers limit what every column lists and selects.
  column->browser->model().setSingleSelection(source.model().singleSelection());
  if (const auto& filter = source.model().entryFilter()) {
    column->browser->model().setEntryFilter(filter);
  }
  if (inheritHistory) {
    column->browser->duplicateFrom(source);
  } else {
    column->browser->setRecentSort(source.recentSort());
  }
  column->browser->setViewDefaults(
      ViewMode::Miller, inheritHistory ? column->browser->viewport().iconSize : source.viewport().iconSize
  );
  column->browser->setChangedCallback([this] { notify(); });
  column->browser->setFileActivatedCallback([this](const Location& target) {
    if (m_activate) {
      m_activate(target);
    }
  });
  return column;
}

void luciole::MillerColumns::start(BrowserController& source, bool showParents) {
  const auto location = source.model().snapshot().location;
  if (!location) {
    return;
  }
  clear();
  m_showParents = showParents;
  m_history.clear();
  for (auto& visited : source.visitedLocations()) {
    if (m_history.empty() || m_history.back() != visited) {
      m_history.push_back(std::move(visited));
    }
  }
  m_historyIndex = m_history.empty() ? 0 : m_history.size() - 1;
  buildChain(makeColumn(source, *location));
}

// Keeps the columns up to the nearest one showing an ancestor; otherwise parents go up to a root folder.
void luciole::MillerColumns::buildChain(std::unique_ptr<Column> current) {
  std::vector<Location> parents;
  std::optional<std::size_t> kept;
  auto file = current->location;
  while (parents.size() + 1 < maxColumns && !(m_isRoot && m_isRoot(file))) {
    auto parent = file.parent();
    if (!parent || file == *parent) {
      break;
    }
    const auto found = std::ranges::find(m_columns, *parent, [](const auto& column) { return column->location; });
    if (found != m_columns.end()) {
      kept = static_cast<std::size_t>(found - m_columns.begin());
      break;
    }
    parents.push_back(*parent);
    file = std::move(*parent);
  }
  if (!kept && !m_showParents) {
    parents.clear();
  }
  trim(kept ? *kept + 1 : 0);
  if (kept) {
    auto& column = *m_columns.back();
    column.browser->model().clearSelection();
    column.seedPath = true;
    column.seedRevision = 0;
    column.pathEntry.reset();
  }
  for (const auto& parent : parents | std::views::reverse) {
    auto column = makeColumn(*current->browser, parent, false);
    column->seedPath = true;
    column->explicitPath = !m_columns.empty();
    m_columns.push_back(std::move(column));
  }
  current->identity.reset();
  current->explicitPath = !m_columns.empty();
  current->seedPath = false;
  current->seedRevision = 0;
  current->pathEntry.reset();
  m_columns.push_back(std::move(current));
  while (m_columns.size() > maxColumns) {
    dropFirst();
  }
  m_focused = m_current = m_columns.size() - 1;
  keepWindow();
  notify();
}

luciole::MillerColumns::Fractions luciole::MillerColumns::clampFractions(float parent, float current) {
  if (!std::isfinite(parent)) {
    parent = kDefaultParentFraction;
  }
  if (!std::isfinite(current)) {
    current = kDefaultCurrentFraction;
  }
  parent = std::clamp(parent, kMinFraction, 1.0F - 2 * kMinFraction);
  current = std::clamp(current, kMinFraction, 1.0F - kMinFraction - parent);
  return {.parent = parent, .current = current};
}

double luciole::MillerColumns::savedFraction(float fraction) {
  return std::round(static_cast<double>(fraction) * 10000.0) / 10000.0;
}

luciole::MillerColumns::Fractions
luciole::MillerColumns::dragFractions(Fractions start, bool parentDivider, float delta) {
  start = clampFractions(start.parent, start.current);
  if (!parentDivider) {
    return clampFractions(start.parent, start.current + delta);
  }
  const float pair = start.parent + start.current;
  const float parent = std::clamp(start.parent + delta, kMinFraction, pair - kMinFraction);
  return clampFractions(parent, pair - parent);
}

void luciole::MillerColumns::setWindowed(bool windowed) {
  if (m_windowed == windowed) {
    return;
  }
  m_current = m_focused;
  m_windowed = windowed;
  if (keepWindow()) {
    notify();
  }
}

bool luciole::MillerColumns::keepWindow() {
  if (!m_windowed || m_columns.empty()) {
    return false;
  }
  bool changed = false;
  while (m_current > 1) {
    dropFirst();
    changed = true;
  }
  if (m_columns.size() > m_current + 2) {
    trim(m_current + 2);
    changed = true;
  }
  if (m_current == 0 && m_showParents) {
    auto& first = *m_columns.front();
    auto parent = first.location.parent();
    if (parent && *parent != first.location) {
      auto column = makeColumn(*first.browser, *parent, false);
      column->seedPath = true;
      first.explicitPath = true;
      m_columns.insert(m_columns.begin(), std::move(column));
      ++m_focused;
      m_current = 1;
      changed = true;
    }
  }
  return changed;
}

void luciole::MillerColumns::retire(std::unique_ptr<Column> column) {
  column->browser->setChangedCallback({});
  column->browser->setFileActivatedCallback({});
  column->browser->stop();
  m_retired.push_back(std::move(column));
}

void luciole::MillerColumns::trim(std::size_t count) {
  while (m_columns.size() > count) {
    auto column = std::move(m_columns.back());
    m_columns.pop_back();
    retire(std::move(column));
  }
  m_focused = m_columns.empty() ? 0 : std::min(m_focused, m_columns.size() - 1);
  m_current = m_columns.empty() ? 0 : std::min(m_current, m_columns.size() - 1);
}

void luciole::MillerColumns::dropFirst() {
  auto first = std::move(m_columns.front());
  m_columns.erase(m_columns.begin());
  retire(std::move(first));
  m_focused = m_focused > 0 ? m_focused - 1 : 0;
  m_current = m_current > 0 ? m_current - 1 : 0;
}

void luciole::MillerColumns::clear() { trim(0); }
void luciole::MillerColumns::collectRetired() { m_retired.clear(); }

bool luciole::MillerColumns::focus(std::size_t index) {
  load(index);
  if (index >= m_columns.size() || (index == m_focused && index == current())) {
    return false;
  }
  if (m_windowed && index < m_current) {
    auto& parent = *m_columns[index];
    parent.browser->model().clearSelection();
    parent.seedPath = true;
    parent.seedRevision = 0;
    parent.pathEntry.reset();
  }
  m_focused = m_current = index;
  keepWindow();
  notify();
  return true;
}

bool luciole::MillerColumns::bring(std::size_t index) {
  if (index >= m_columns.size()) {
    return false;
  }
  auto& column = *m_columns[index];
  const auto selected = column.browser->model().selectedIds();
  if (!focus(index)) {
    return false;
  }
  if (!selected.empty()) {
    column.seedPath = false;
    auto& model = column.browser->model();
    for (std::size_t i = 0; i < selected.size(); ++i) {
      (void)model.select(selected[i], i == 0 ? SelectionMode::Replace : SelectionMode::Toggle);
    }
    notify();
  }
  return true;
}

bool luciole::MillerColumns::focusInPlace(std::size_t index) {
  if (!m_windowed) {
    return focus(index);
  }
  load(index);
  if (index >= m_columns.size() || index == m_focused) {
    return false;
  }
  m_focused = index;
  notify();
  return true;
}

void luciole::MillerColumns::load(std::size_t index) {
  if (index < m_columns.size() && m_columns[index]->browser->model().snapshot().status == DirectoryStatus::Idle) {
    m_columns[index]->browser->open(m_columns[index]->location);
  }
}

void luciole::MillerColumns::interact(std::size_t index) {
  if (index < m_columns.size() && m_columns[index]->seedPath) {
    m_columns[index]->seedPath = false;
    notify();
  }
}

void luciole::MillerColumns::synchronize() {
  if (!enabled()) {
    return;
  }
  // Address-bar, history, search-result and sidebar navigation can replace a
  // column's location. Reuse the controller carrying that visit's history.
  for (std::size_t i = 0; i < m_columns.size(); ++i) {
    const auto target = m_columns[i]->browser->model().snapshot().location;
    if (!target || *target == m_columns[i]->location) {
      continue;
    }
    std::optional<std::size_t> ancestor;
    for (std::size_t j = 0; j < i; ++j) {
      if (m_columns[j]->location == *target) {
        ancestor = j;
      }
    }
    auto moved = std::move(m_columns[i]);
    m_columns.erase(m_columns.begin() + static_cast<std::ptrdiff_t>(i));
    moved->location = *target;
    if (ancestor) {
      moved->identity = m_columns[*ancestor]->identity;
      moved->explicitPath = m_columns[*ancestor]->explicitPath;
      moved->seedPath = false;
      moved->pathEntry.reset();
      trim(*ancestor);
      m_columns.push_back(std::move(moved));
      m_focused = m_current = *ancestor;
      notify();
    } else {
      buildChain(std::move(moved));
    }
    break;
  }
  for (std::size_t i = 0; i < m_columns.size(); ++i) {
    auto& browser = *m_columns[i]->browser;
    const auto& model = browser.model();
    auto& parent = *m_columns[i];
    if (m_windowed && i < m_current) {
      // The parent lists entries independently. Its selection does not own the path to the current folder.
      findPathEntry(parent, *m_columns[i + 1]);
      if (parent.seedPath && parent.pathEntry && model.selection().selected.empty()) {
        (void)browser.model().select(*parent.pathEntry);
      }
      if (parent.pathEntry || !model.selection().selected.empty()) {
        parent.seedPath = false;
      }
      continue;
    }
    if (!browser.searchQuery().empty()) {
      if (i + 1 < m_columns.size()) {
        trim(i + 1);
        notify();
      }
      continue;
    }
    if (model.snapshot().status == DirectoryStatus::Loading || model.snapshot().status == DirectoryStatus::Idle) {
      continue;
    }
    if (parent.seedPath && i + 1 < m_columns.size()) {
      auto& child = *m_columns[i + 1];
      if (!model.selection().selected.empty()) {
        parent.seedPath = false;
      } else {
        findPathEntry(parent, child);
        if (parent.pathEntry && browser.model().select(*parent.pathEntry)) {
          parent.seedPath = false;
        }
        // Hidden or unreadable ancestors must not discard the requested folder.
        if (parent.seedPath) {
          continue;
        }
      }
    }
    const auto& selected = model.selection().selected;
    const auto* entry = selected.size() == 1 ? model.entry(*selected.begin()) : nullptr;
    if (entry && entry->metadataPending) {
      continue;
    }
    const bool folder = entry && entry->isFolderLink() && !entry->symlink && browser.searchQuery().empty();
    if (i + 1 < m_columns.size()) {
      auto& child = *m_columns[i + 1];
      const auto location = entry ? std::optional(entry->navigationLocation()) : std::nullopt;
      const auto identity = entry ? entry->identity() : std::nullopt;
      if (child.explicitPath && !child.identity && entry && location == child.location) {
        child.identity = identity;
      }
      const bool linkedPath = child.explicitPath && entry && entry->symlink;
      if ((!folder && !linkedPath) || location != child.location || identity != child.identity) {
        trim(i + 1);
        notify();
      }
    }
    if (i != current() || !folder || i + 1 < m_columns.size()) {
      continue;
    }
    const auto destination = entry->navigationLocation();
    const auto identity = entry->identity();
    const bool cycle = std::ranges::any_of(m_columns, [&](const auto& column) {
      return column->location == destination || (identity && column->identity == identity);
    });
    if (cycle) {
      continue;
    }
    auto child = makeColumn(browser, destination, false);
    child->identity = identity;
    child->width = m_columns[i]->width;
    child->fixedWidth = m_columns[i]->fixedWidth;
    child->browser->open(destination);
    if (m_columns.size() == maxColumns) {
      dropFirst();
    }
    m_columns.push_back(std::move(child));
    notify();
    break;
  }
  if (keepWindow()) {
    notify();
  }
  record();
}

void luciole::MillerColumns::findPathEntry(Column& parent, Column& child) {
  const auto& model = parent.browser->model();
  const auto& snapshot = model.snapshot();
  if (snapshot.status == DirectoryStatus::Loading
      || snapshot.status == DirectoryStatus::Idle
      || (parent.seedRevision == snapshot.generation && parent.pathLocation == child.location)) {
    return;
  }
  parent.seedRevision = snapshot.generation;
  parent.pathLocation = child.location;
  parent.pathEntry.reset();
  const auto& entries = snapshot.entries;
  for (std::size_t source = 0; source < entries.size(); ++source) {
    if (entries.location(source) != child.location) {
      continue;
    }
    const auto& entry = *model.entry(entries.brief(source).id);
    if (entry.metadataPending) {
      parent.seedRevision = 0;
      return;
    }
    auto identity = entry.identity();
    if (child.identity && child.identity != identity) {
      parent.seedPath = false;
      return;
    }
    child.identity = std::move(identity);
    if (entry.type == FileType::Directory || entry.symlink) {
      parent.pathEntry = entry.id;
    }
    return;
  }
}

void luciole::MillerColumns::record() {
  const auto& target = m_windowed ? m_columns[m_current]->location : m_columns.back()->location;
  if (!m_history.empty() && m_history[m_historyIndex] == target) {
    return;
  }
  if (!m_history.empty()) {
    m_history.erase(m_history.begin() + static_cast<std::ptrdiff_t>(m_historyIndex + 1), m_history.end());
  }
  m_history.push_back(target);
  if (m_history.size() > maxHistory) {
    m_history.erase(m_history.begin());
  }
  m_historyIndex = m_history.size() - 1;
}

void luciole::MillerColumns::show(const Location& target) {
  const auto found = std::ranges::find(m_columns, target, [](const auto& column) { return column->location; });
  if (found != m_columns.end()) {
    const auto index = static_cast<std::size_t>(found - m_columns.begin());
    trim(index + 1);
    m_columns[index]->browser->model().clearSelection();
    m_focused = m_current = index;
    keepWindow();
    notify();
    return;
  }
  auto column = makeColumn(active(), target, false);
  column->browser->open(target);
  buildChain(std::move(column));
}

bool luciole::MillerColumns::back() {
  if (!enabled() || !canBack()) {
    return false;
  }
  show(m_history[--m_historyIndex]);
  return true;
}

bool luciole::MillerColumns::forward() {
  if (!enabled() || !canForward()) {
    return false;
  }
  show(m_history[++m_historyIndex]);
  return true;
}

bool luciole::MillerColumns::up() {
  if (!enabled() || current() != 0) {
    return false;
  }
  auto parent = m_columns.front()->location.parent();
  if (!parent || *parent == m_columns.front()->location) {
    return false;
  }
  if (m_columns.size() == maxColumns) {
    trim(maxColumns - 1);
  }
  auto column = makeColumn(*m_columns.front()->browser, *parent, false);
  column->seedPath = true;
  m_columns.front()->explicitPath = true;
  m_columns.insert(m_columns.begin(), std::move(column));
  m_focused = m_current = 0;
  keepWindow();
  notify();
  return true;
}

bool luciole::MillerColumns::enter() {
  synchronize();
  return focus(current() + 1);
}

void luciole::MillerColumns::reroot() {
  if (!m_isRoot || m_windowed) {
    return;
  }
  const auto root = std::ranges::find_if(m_columns | std::views::reverse, [this](const auto& column) {
    return m_isRoot(column->location);
  });
  if (root == m_columns.rend()) {
    return;
  }
  const auto count = m_columns.size() - 1 - static_cast<std::size_t>(std::distance(m_columns.rbegin(), root));
  for (std::size_t i = 0; i < count; ++i) {
    dropFirst();
  }
  if (count > 0) {
    notify();
  }
}

void luciole::SideColumnClick::press(const MillerColumns& columns, std::size_t index) {
  const auto& list = columns.columns();
  const auto current = columns.current();
  if (index >= list.size() || current >= list.size() || index == current) {
    m_pending.reset();
    return;
  }
  m_pending = Pending{
      .column = list[index]->id,
      .location = list[index]->location,
      .current = list[current]->id,
      .currentLocation = list[current]->location,
  };
}

bool luciole::SideColumnClick::release(bool dragging) noexcept {
  if (!m_pending || !m_pending->held) {
    return false;
  }
  if (dragging) {
    m_pending.reset();
    return false;
  }
  m_pending->held = false;
  return true;
}

std::optional<std::size_t> luciole::SideColumnClick::take(const MillerColumns& columns) {
  const auto pending = std::exchange(m_pending, std::nullopt);
  const auto& list = columns.columns();
  const auto current = columns.current();
  if (!pending
      || pending->held
      || current >= list.size()
      || list[current]->id != pending->current
      || !(list[current]->location == pending->currentLocation)) {
    return std::nullopt;
  }
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (list[i]->id == pending->column) {
      return i != current && list[i]->location == pending->location ? std::optional{i} : std::nullopt;
    }
  }
  return std::nullopt;
}

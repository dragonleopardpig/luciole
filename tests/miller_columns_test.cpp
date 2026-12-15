#include "browser/miller_columns.h"
#include "event_loop/glib_poll_source.h"
#include "fs/gio_interop.h"
#include "test_check.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <print>
#include <stdexcept>
#include <unistd.h>

namespace {
  namespace fs = std::filesystem;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::Location;
  using luciole::MillerColumns;

  class Fixture {
  public:
    Fixture() {
      const luciole::GString name(g_dir_make_tmp("luciole-miller-XXXXXX", nullptr));
      TEST_CHECK(name != nullptr);
      path = name.get();
      fs::create_directories(path / "a" / "nested");
      fs::create_directory(path / "b");
      std::ofstream(path / "a" / "file.txt") << "column fixture";
      std::ofstream(path / "a" / "nested" / "kept.txt") << "selected fixture";
      fs::create_directory_symlink("..", path / "a" / "cycle");
    }
    ~Fixture() {
      std::error_code ignored;
      fs::permissions(path / "locked", fs::perms::owner_all, ignored);
      fs::remove_all(path, ignored);
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    fs::path path;
  };
  class Pump {
  public:
    void until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        std::vector<pollfd> fds;
        const auto start = m_source.addPollFds(fds);
        const int requested = m_source.pollTimeoutMs();
        TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 20 : std::min(requested, 20)) >= 0);
        m_source.dispatch(fds, start);
      }
    }
    void ready(const BrowserController& browser) {
      until([&] { return browser.model().snapshot().status != DirectoryStatus::Loading; });
      TEST_CHECK(browser.model().snapshot().status == DirectoryStatus::Ready);
    }
    void loaded(MillerColumns& columns) {
      const auto count = columns.columns().size();
      for (auto i = count > 3 ? count - 3 : 0; i < count; ++i) {
        columns.load(i);
      }
      until([&] {
        columns.synchronize();
        return std::ranges::all_of(columns.columns(), [](const auto& column) {
          return column->browser->model().snapshot().status != DirectoryStatus::Loading;
        });
      });
      columns.synchronize();
    }

  private:
    GlibPollSource m_source;
  };
  luciole::EntryId entry(const BrowserController& browser, const std::string& name) {
    for (const auto& item : browser.model().snapshot().entries) {
      if (item.name == name) {
        return item.id;
      }
    }
    throw std::runtime_error("missing entry: " + name);
  }

  std::size_t columnAt(const MillerColumns& columns, const fs::path& path) {
    const auto location = Location::fromPath(path.native());
    for (std::size_t i = 0; i < columns.columns().size(); ++i) {
      if (columns.columns()[i]->location == location) {
        return i;
      }
    }
    throw std::runtime_error("missing ancestor: " + path.native());
  }

  void providerShortcutColumns() {
    Fixture fixture;
    Pump pump;
    BrowserController source({}, false);
    source.open(Location::fromPath(fixture.path.native()));
    pump.ready(source);
    MillerColumns columns;
    columns.start(source, false);
    pump.loaded(columns);
    auto& parent = columns.active();
    // A late metadata publication would replace the injected listing and drop its selection.
    pump.until([&] { return !parent.model().snapshot().metadataLoading; });
    auto snapshot = parent.model().snapshot();
    luciole::DirectoryEntry shortcut{
        .id = 10000,
        .place = Location::network().child("server"),
        .name = "server",
        .type = luciole::FileType::Shortcut,
        .size = {},
        .modifiedSeconds = {}
    };
    const auto first = Location::fromPath((fixture.path / "a").native());
    shortcut.setShortcutTarget(first);
    snapshot.entries = {shortcut};
    parent.model().applySnapshot(snapshot);
    TEST_CHECK(parent.model().select(shortcut.id));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 2 && columns.columns().back()->location == first);
    pump.loaded(columns);
    const auto replacement = Location::fromPath((fixture.path / "b").native());
    shortcut.setShortcutTarget(replacement);
    snapshot.entries = {shortcut};
    parent.model().applySnapshot(snapshot);
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 2 && columns.columns().back()->location == replacement);
    pump.loaded(columns);
    TEST_CHECK(columns.columns().back()->browser->model().rows().empty());
  }

  void parentChainAndHistory() {
    Fixture fixture;
    std::ofstream(fixture.path / "a" / "nested" / "kept.txt~") << "backup";
    Pump pump;
    BrowserController source({}, false);
    source.setShowBackups(false);
    source.setSearchRecursive(false);
    const auto current = Location::fromPath((fixture.path / "a" / "nested").native());
    source.open(Location::fromPath(fixture.path.native()));
    pump.ready(source);
    source.open(current);
    pump.ready(source);
    source.model().select(entry(source, "kept.txt"));
    source.setCaptureViewport([] {
      return luciole::BrowseViewport{.mode = luciole::ViewMode::List, .iconSize = 160, .vertical = 45};
    });
    MillerColumns columns;
    columns.start(source);
    TEST_CHECK(std::ranges::all_of(columns.columns(), [](const auto& column) {
      return !column->browser->model().filter().showBackups && !column->browser->searchRecursive();
    }));
    TEST_CHECK(columns.columns().front()->browser->model().snapshot().status == DirectoryStatus::Idle);
    pump.loaded(columns);
    TEST_CHECK(
        columns.focused() + 1 == columns.columns().size() && columns.active().model().snapshot().location == current
    );
    TEST_CHECK(columns.columns().front()->location == Location::fromPath("/"));
    TEST_CHECK(columns.active().model().rows().size() == 1);
    TEST_CHECK(columns.active().model().selection().selected.contains(entry(columns.active(), "kept.txt")));
    const auto viewport = columns.active().takeRestoredViewport();
    TEST_CHECK(viewport && viewport->vertical == 45 && viewport->iconSize == 160);
    const auto parentIndex = columnAt(columns, fixture.path / "a");
    const auto& parent = *columns.columns()[parentIndex]->browser;
    TEST_CHECK(parent.model().selection().selected.contains(entry(parent, "nested")));
    TEST_CHECK(!parent.canBack());
    const auto* ancestor = columns.columns()[columnAt(columns, fixture.path)]->browser.get();
    TEST_CHECK(columns.back());
    pump.loaded(columns);
    TEST_CHECK(
        columns.columns().back()->location == Location::fromPath(fixture.path.native())
        && columns.active().model().selection().selected.empty()
    );
    TEST_CHECK(columns.forward());
    pump.loaded(columns);
    TEST_CHECK(columns.active().model().snapshot().location == current);
    const auto& reused = *columns.columns()[columnAt(columns, fixture.path)]->browser;
    TEST_CHECK(&reused == ancestor && reused.model().selection().selected.contains(entry(reused, "a")));
    columns.active().open(Location::fromPath((fixture.path / "b").native()));
    pump.loaded(columns);
    TEST_CHECK(
        columns.columns().front()->location == Location::fromPath("/")
        && columns.active().model().snapshot().location == Location::fromPath((fixture.path / "b").native())
    );
  }

  void hiddenLinksAndFailedParents() {
    Fixture fixture;
    Pump pump;
    fs::create_directories(fixture.path / ".hidden" / "leaf");
    fs::create_directory_symlink("a", fixture.path / "link");
    BrowserController source({}, false);
    source.open(Location::fromPath((fixture.path / ".hidden" / "leaf").native()));
    pump.ready(source);
    MillerColumns columns;
    columns.start(source);
    pump.loaded(columns);
    TEST_CHECK(columns.active().model().snapshot().location == source.model().snapshot().location);
    const auto hiddenParent = columnAt(columns, fixture.path);
    TEST_CHECK(columns.columns()[hiddenParent]->browser->model().selection().selected.empty());
    columns.focus(hiddenParent);
    columns.interact(hiddenParent);
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == hiddenParent + 1);
    source.open(Location::fromPath((fixture.path / "link" / "nested").native()));
    pump.ready(source);
    columns.start(source);
    pump.loaded(columns);
    TEST_CHECK(columns.active().model().snapshot().location == source.model().snapshot().location);
    const auto linkParent = columnAt(columns, fixture.path);
    const auto& parent = *columns.columns()[linkParent]->browser;
    TEST_CHECK(parent.model().selection().selected.contains(entry(parent, "link")));
    source.open(Location::fromPath((fixture.path / "missing" / "leaf").native()));
    pump.until([&] { return source.model().snapshot().status == DirectoryStatus::Error; });
    columns.start(source);
    pump.loaded(columns);
    TEST_CHECK(
        columns.active().model().snapshot().status == DirectoryStatus::Error
        && columns.active().model().snapshot().location == source.model().snapshot().location
    );
    if (::getuid() != 0) {
      fs::create_directories(fixture.path / "locked" / "leaf");
      fs::permissions(fixture.path / "locked", fs::perms::owner_exec);
      source.open(Location::fromPath((fixture.path / "locked" / "leaf").native()));
      pump.ready(source);
      columns.start(source);
      pump.loaded(columns);
      TEST_CHECK(
          columns.active().model().snapshot().status == DirectoryStatus::Ready
          && columns.columns()[columnAt(columns, fixture.path / "locked")]->browser->model().snapshot().status
              == DirectoryStatus::Error
      );
    }
  }

  void boundedEntryAndEarlyInteraction() {
    Fixture fixture;
    auto path = fixture.path;
    for (std::size_t i = 0; i < MillerColumns::maxColumns + 2; ++i) {
      path /= "deep";
      fs::create_directory(path);
    }
    Pump pump;
    BrowserController source({}, false);
    source.open(Location::fromPath(path.native()));
    pump.ready(source);
    MillerColumns columns;
    columns.start(source);
    TEST_CHECK(columns.columns().size() == MillerColumns::maxColumns);
    pump.loaded(columns);
    TEST_CHECK(columns.active().model().snapshot().location == source.model().snapshot().location);
    source.open(Location::fromPath((fixture.path / "a" / "nested").native()));
    pump.ready(source);
    columns.start(source);
    const auto index = columnAt(columns, fixture.path);
    columns.load(index);
    pump.ready(*columns.columns()[index]->browser);
    columns.focus(index);
    columns.interact(index);
    auto& parent = *columns.columns()[index]->browser;
    parent.model().select(entry(parent, "b"));
    pump.loaded(columns);
    TEST_CHECK(columns.columns().back()->location == Location::fromPath((fixture.path / "b").native()));
    columns.start(source, false);
    pump.loaded(columns);
    TEST_CHECK(
        columns.columns().size() == 1
        && columns.active().model().snapshot().location == source.model().snapshot().location
    );
  }

  void branchesAndSelection() {
    Fixture fixture;
    Pump pump;
    BrowserController source({}, false);
    source.open(Location::fromPath(fixture.path.native()));
    pump.ready(source);
    source.setCaptureViewport([] {
      return luciole::BrowseViewport{.mode = luciole::ViewMode::Miller, .iconSize = 192};
    });
    MillerColumns columns;
    columns.start(source, false);
    pump.ready(columns.active());
    TEST_CHECK(columns.active().contextSerial() != source.contextSerial());
    auto& parent = columns.active();
    parent.model().select(entry(parent, "a"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 2 && columns.focused() == 0);
    TEST_CHECK(columns.enter());
    pump.ready(columns.active());
    TEST_CHECK(columns.active().model().snapshot().location == Location::fromPath((fixture.path / "a").native()));
    TEST_CHECK(columns.active().viewport().iconSize == 192);
    columns.columns()[0]->width = 345;
    columns.active().model().select(entry(columns.active(), "nested"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3);
    auto* old = columns.columns()[2]->browser.get();
    TEST_CHECK(columns.focus(0));
    parent.model().select(entry(parent, "b"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 2);
    TEST_CHECK(columns.columns()[1]->location == Location::fromPath((fixture.path / "b").native()));
    TEST_CHECK(columns.columns()[0]->width == 345);
    TEST_CHECK(old->model().snapshot().status == DirectoryStatus::Cancelled);
    parent.model().select(entry(parent, "a"), luciole::SelectionMode::Toggle);
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 1);
    columns.collectRetired();
    parent.model().clearSelection();
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 1 && !columns.enter());
  }

  void historySearchAndReplacement() {
    Fixture fixture;
    Pump pump;
    BrowserController source({}, false);
    source.open(Location::fromPath(fixture.path.native()));
    pump.ready(source);
    MillerColumns columns;
    columns.start(source, false);
    pump.ready(columns.active());
    columns.active().model().select(entry(columns.active(), "a"));
    TEST_CHECK(columns.enter());
    pump.ready(columns.active());
    const auto context = columns.active().contextSerial();
    columns.active().model().select(entry(columns.active(), "cycle"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 2);
    columns.active().model().select(entry(columns.active(), "nested"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3);
    columns.active().setSearchQuery("file");
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 2);
    pump.ready(columns.active());
    columns.active().setSearchQuery("");
    while (columns.back()) {
    }
    columns.synchronize();
    pump.ready(columns.active());
    TEST_CHECK(
        columns.columns().size() == 1
        && columns.active().model().snapshot().location == source.model().snapshot().location
    );
    TEST_CHECK(columns.active().contextSerial() != context);
    TEST_CHECK(columns.forward());
    columns.synchronize();
    pump.ready(columns.active());
    TEST_CHECK(columns.active().model().snapshot().location == Location::fromPath((fixture.path / "a").native()));
    columns.active().model().select(entry(columns.active(), "nested"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3);
    const auto oldId = columns.columns().back()->id;
    fs::rename(fixture.path / "a" / "nested", fixture.path / "a" / "retired");
    fs::create_directory(fixture.path / "a" / "nested");
    columns.active().refresh();
    pump.ready(columns.active());
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 1 || columns.columns().back()->id != oldId);
    columns.clear();
    columns.collectRetired();
  }

  void resourceBoundAndIndependentPanes() {
    Fixture fixture;
    auto path = fixture.path;
    for (std::size_t i = 0; i < MillerColumns::maxColumns + 2; ++i) {
      path /= "deep";
      fs::create_directory(path);
    }
    Pump pump;
    BrowserController source({}, false);
    source.open(Location::fromPath(fixture.path.native()));
    pump.ready(source);
    MillerColumns first, other;
    first.start(source, false);
    other.start(source, false);
    pump.ready(other.active());
    const auto otherContext = other.active().contextSerial();
    for (std::size_t i = 0; i < MillerColumns::maxColumns + 2; ++i) {
      pump.ready(first.active());
      first.active().model().select(entry(first.active(), "deep"));
      TEST_CHECK(first.enter());
      TEST_CHECK(first.columns().size() <= MillerColumns::maxColumns);
    }
    TEST_CHECK(first.columns().size() == MillerColumns::maxColumns);
    TEST_CHECK(
        other.columns().size() == 1
        && other.active().contextSerial() == otherContext
        && other.active().model().selection().selected.empty()
    );
    first.clear();
    first.collectRetired();
  }

  void rootsAndUp() {
    Fixture fixture;
    Pump pump;
    BrowserController source({}, false);
    source.open(Location::fromPath((fixture.path / "a" / "nested").native()));
    pump.ready(source);
    MillerColumns columns;
    std::optional<Location> root;
    columns.setRootCallback([&](const Location& location) { return location == root; });
    columns.start(source);
    pump.loaded(columns);
    TEST_CHECK(columns.columns().front()->location == Location::fromPath("/"));
    // Places that load after the chain was built still become its root.
    root = Location::fromPath(fixture.path.native());
    columns.reroot();
    TEST_CHECK(columns.columns().size() == 3 && columns.columns().front()->location == root);
    columns.focus(0);
    TEST_CHECK(columns.up());
    columns.load(0);
    pump.loaded(columns);
    TEST_CHECK(
        columns.columns().size() == 4
        && columns.focused() == 0
        && columns.columns().back()->location == source.model().snapshot().location
    );
    const auto& parent = columns.active();
    TEST_CHECK(parent.model().selection().selected.contains(entry(parent, fixture.path.filename().string())));
  }
  // HyprFM's Column view: only parent | current | next stay open. The upstream chain kept every ancestor up to a
  // root and every folder entered, up to 16 columns scrolling sideways.
  void windowedThreeColumns() {
    Fixture fixture;
    Pump pump;
    const auto top = Location::fromPath(fixture.path.native());
    const auto a = Location::fromPath((fixture.path / "a").native());
    const auto nested = Location::fromPath((fixture.path / "a" / "nested").native());
    BrowserController source({}, false);
    source.open(a);
    pump.ready(source);
    MillerColumns columns;
    columns.setWindowed(true);
    // "a" is a root (a Place); the window still shows its parent, as HyprFM does above Home.
    columns.setRootCallback([&](const Location& location) { return location == a; });
    columns.start(source);
    pump.loaded(columns);
    TEST_CHECK(columns.columns().size() == 2 && columns.focused() == 1);
    TEST_CHECK(columns.columns()[0]->location == top && columns.active().model().snapshot().location == a);
    const auto& parent = *columns.columns()[0]->browser;
    TEST_CHECK(parent.model().selection().selected.contains(entry(parent, "a")));
    // Places loading later do not take the parent away.
    columns.reroot();
    TEST_CHECK(columns.columns().size() == 2 && columns.columns()[0]->location == top);

    // A folder selected in the current column opens as the next column.
    columns.active().model().select(entry(columns.active(), "nested"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3 && columns.columns()[2]->location == nested && columns.focused() == 1);

    pump.loaded(columns);
    auto& left = *columns.columns()[0]->browser;
    const auto selectedFolder = entry(left, "a");
    const auto sibling = entry(left, "b");
    auto& right = *columns.columns()[2]->browser;
    TEST_CHECK(!columns.canBack() && !columns.canForward());
    TEST_CHECK(columns.focusInPlace(0));
    columns.interact(0);
    left.model().select(sibling);
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3 && columns.current() == 1 && columns.focused() == 0);
    TEST_CHECK(columns.columns()[0]->pathEntry == selectedFolder);
    TEST_CHECK(left.model().selectedIds() == std::vector{sibling});
    TEST_CHECK(columns.columns()[1]->location == a && columns.columns()[2]->location == nested);

    // An empty-space click clears its column's selection without breaking the path to the middle folder.
    left.model().clearSelection();
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3 && columns.current() == 1);
    TEST_CHECK(columns.columns()[0]->pathEntry == selectedFolder);

    TEST_CHECK(columns.focusInPlace(2));
    columns.interact(2);
    const auto file = entry(right, "kept.txt");
    right.model().select(file);
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3 && columns.current() == 1 && columns.focused() == 2);
    TEST_CHECK(&columns.active() == &right && right.model().selectedIds() == std::vector{file});
    TEST_CHECK(columns.columns()[1]->location == a && columns.columns()[2]->location == nested);
    right.model().clearSelection();
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 3 && columns.current() == 1);
    TEST_CHECK(!columns.canBack() && !columns.canForward());

    // An explicit navigation moves the whole window one column right.
    TEST_CHECK(columns.enter());
    pump.loaded(columns);
    TEST_CHECK(columns.columns().size() == 2 && columns.focused() == 1);
    TEST_CHECK(columns.columns()[0]->location == a && columns.active().model().snapshot().location == nested);
    columns.active().model().select(entry(columns.active(), "kept.txt"));
    columns.synchronize();
    TEST_CHECK(columns.columns().size() == 2);

    // Navigate up to the parent column: its parent is added in front, and the folder just left
    // stays as the next column, selected in the new current one.
    TEST_CHECK(columns.focus(0));
    pump.loaded(columns);
    TEST_CHECK(columns.columns().size() == 3 && columns.focused() == 1);
    TEST_CHECK(columns.columns()[0]->location == top && columns.columns()[2]->location == nested);
    TEST_CHECK(columns.active().model().snapshot().location == a);
    TEST_CHECK(columns.active().model().selection().selected.contains(entry(columns.active(), "nested")));

    // Up from the top-level folder of the filesystem: no parent to add, the slot stays empty.
    columns.focus(0);
    for (int step = 0; step < 64 && columns.focused() > 0; ++step) {
      columns.focus(0);
    }
    TEST_CHECK(
        columns.columns().size() <= 3 && columns.columns()[columns.focused()]->location == Location::fromPath("/")
    );
    TEST_CHECK(columns.focused() == 0);
  }

  // A click on a side column's row moves the window only once it is over: a held press, a drag or the second press of
  // a double-click keep the columns where the pointer found them.
  void sideColumnClicks() {
    Fixture fixture;
    Pump pump;
    const auto top = Location::fromPath(fixture.path.native());
    const auto a = Location::fromPath((fixture.path / "a").native());
    BrowserController source({}, false);
    source.open(a);
    pump.ready(source);
    MillerColumns columns;
    columns.setWindowed(true);
    columns.setRootCallback([&](const Location& location) { return location == a; });
    columns.start(source);
    pump.loaded(columns);
    TEST_CHECK(columns.columns().size() == 2 && columns.current() == 1 && columns.columns()[0]->location == top);
    luciole::SideColumnClick click;

    // Nothing pressed, or the current column pressed: a release moves nothing.
    TEST_CHECK(!click.release(false));
    click.press(columns, columns.current());
    TEST_CHECK(!click.release(false) && !click.take(columns));

    // Held, the press moves nothing; after the release and the wait, the parent column comes into the middle.
    click.press(columns, 0);
    TEST_CHECK(!click.take(columns));
    click.press(columns, 0);
    TEST_CHECK(click.release(false) && click.take(columns) == std::optional<std::size_t>(0));
    TEST_CHECK(!click.take(columns));

    // A release that ends a drag, or a press elsewhere, moves nothing.
    click.press(columns, 0);
    TEST_CHECK(!click.release(true) && !click.take(columns));
    click.press(columns, 0);
    click.cancel();
    TEST_CHECK(!click.release(false) && !click.take(columns));

    // A double-click on a file opens it from where it was; the column still comes into the middle after.
    click.press(columns, 0);
    TEST_CHECK(click.release(false));
    click.press(columns, 0);
    TEST_CHECK(click.release(false) && click.take(columns) == std::optional<std::size_t>(0));

    // Once the current folder changed (a double-clicked folder opened, Back), the wait ends without a move.
    click.press(columns, 0);
    TEST_CHECK(click.release(false));
    TEST_CHECK(columns.enter() || columns.focus(0));
    pump.loaded(columns);
    TEST_CHECK(!click.take(columns));
  }

  // The parent column brought into the middle by a click keeps the row the click selected, not the folder just left.
  void bringKeepsClickedRow() {
    Fixture fixture;
    Pump pump;
    const auto top = Location::fromPath(fixture.path.native());
    const auto a = Location::fromPath((fixture.path / "a").native());
    BrowserController source({}, false);
    source.open(a);
    pump.ready(source);
    MillerColumns columns;
    columns.setWindowed(true);
    columns.setRootCallback([&](const Location& location) { return location == a; });
    columns.start(source);
    pump.loaded(columns);
    auto& parent = *columns.columns()[0]->browser;
    const auto sibling = entry(parent, "b");
    // The press selects the row where it is; the release's move brings that column into the middle.
    TEST_CHECK(columns.focusInPlace(0));
    columns.interact(0);
    parent.model().select(sibling);
    columns.synchronize();
    TEST_CHECK(columns.bring(0));
    pump.loaded(columns);
    TEST_CHECK(columns.columns()[columns.current()]->location == top && &columns.active() == &parent);
    TEST_CHECK(parent.model().selectedIds() == std::vector{sibling});
    // Moving the window by the keyboard still re-seeds the path to the folder just left.
    BrowserController again({}, false);
    again.open(a);
    pump.ready(again);
    MillerColumns keys;
    keys.setWindowed(true);
    keys.setRootCallback([&](const Location& location) { return location == a; });
    keys.start(again);
    pump.loaded(keys);
    auto& keyParent = *keys.columns()[0]->browser;
    TEST_CHECK(keys.focus(0));
    pump.loaded(keys);
    TEST_CHECK(keyParent.model().selection().selected.contains(entry(keyParent, "a")));
  }

  // Columns count folders for a Size or Items sort like the other views, so the order holds when switching views.
  // HyprFM sizes Column view's three columns as shares of the view, and each divider moves only itself. A shared
  // side width used to move both dividers when either was dragged, so the columns seemed to resize on their own.
  void windowFractions() {
    using M = luciole::MillerColumns;
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-5F; };
    const M::Fractions defaults;
    TEST_CHECK(near(defaults.parent, 0.2F) && near(defaults.current, 0.5F));

    // The current|next line: the parent keeps its share, the third column takes the difference.
    auto moved = M::dragFractions(defaults, false, 0.1F);
    TEST_CHECK(near(moved.parent, 0.2F) && near(moved.current, 0.6F));
    // The parent|current line: the third column keeps its share.
    moved = M::dragFractions(defaults, true, 0.1F);
    TEST_CHECK(near(moved.parent, 0.3F) && near(moved.current, 0.4F));
    TEST_CHECK(near(1.0F - moved.parent - moved.current, 0.3F));

    // Every column stays at least kMinFraction wide however far a line is dragged.
    for (const float delta : {-2.0F, -0.5F, 0.5F, 2.0F}) {
      for (const bool parentLine : {true, false}) {
        const auto f = M::dragFractions(defaults, parentLine, delta);
        TEST_CHECK(f.parent >= M::kMinFraction - 1e-6F && f.current >= M::kMinFraction - 1e-6F);
        TEST_CHECK(1.0F - f.parent - f.current >= M::kMinFraction - 1e-5F);
      }
    }
    moved = M::dragFractions(defaults, true, -1.0F);
    TEST_CHECK(near(moved.parent, M::kMinFraction) && near(moved.parent + moved.current, 0.7F));
    // A divider dragged to the end saves the minimum itself: the float 0.12F as a double is below the settings' 0.12.
    TEST_CHECK(static_cast<double>(moved.parent) < 0.12 && M::savedFraction(moved.parent) == 0.12);
    TEST_CHECK(M::savedFraction(1.0F - 2 * M::kMinFraction) <= 0.76 && M::savedFraction(0.2F) == 0.2);

    // Saved shares out of range or not numbers clamp as HyprFM's do.
    auto clamped = M::clampFractions(0.9F, 0.9F);
    TEST_CHECK(near(clamped.parent, 1.0F - 2 * M::kMinFraction) && near(clamped.current, M::kMinFraction));
    clamped = M::clampFractions(std::nanf(""), 0.5F);
    TEST_CHECK(near(clamped.parent, 0.2F) && near(clamped.current, 0.5F));
  }

  void columnsSortByFolderTotals() {
    for (const auto field : {luciole::SortField::Size, luciole::SortField::Items}) {
      Fixture fixture;
      Pump pump;
      BrowserController source({.field = field}, false);
      source.setFolderSizeEnabled(true);
      source.open(Location::fromPath((fixture.path / "a").native()));
      pump.ready(source);
      MillerColumns columns;
      columns.start(source, false);
      pump.loaded(columns);
      const auto& column = columns.active();
      const auto nested = entry(column, "nested");
      pump.until([&] {
        return field == luciole::SortField::Size ? column.folderSize(nested) != nullptr
                                                 : column.folderItems(nested) != nullptr;
      });
    }
  }
} // namespace

int main() {
  try {
    branchesAndSelection();
    providerShortcutColumns();
    parentChainAndHistory();
    hiddenLinksAndFailedParents();
    boundedEntryAndEarlyInteraction();
    historySearchAndReplacement();
    resourceBoundAndIndependentPanes();
    rootsAndUp();
    windowedThreeColumns();
    sideColumnClicks();
    bringKeepsClickedRow();
    windowFractions();
    columnsSortByFolderTotals();
    std::println("Miller column checks passed");
    return 0;
  } catch (const std::exception& error) {
    std::println(stderr, "{}", error.what());
    return 1;
  }
}

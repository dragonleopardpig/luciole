#pragma once

#include "browser/browser_controller.h"

#include <chrono>

namespace luciole {
  // Column controllers remain alive until the view has detached their adapters.
  class MillerColumns {
  public:
    struct Column {
      std::uint64_t id;
      std::unique_ptr<BrowserController> browser;
      Location location;
      std::optional<FileIdentity> identity;
      float width = 260;
      bool seedPath = false;
      bool explicitPath = false;
      std::uint64_t seedRevision = 0;
      std::optional<EntryId> pathEntry = std::nullopt;
      std::optional<Location> pathLocation = std::nullopt;
      bool fixedWidth = false;
    };
    static constexpr std::size_t maxColumns = 16;
    static constexpr std::size_t maxHistory = 128;
    float defaultWidth = 260;
    // HyprFM's window widths as shares of the view: parent and current; the next column takes the rest.
    static constexpr float kDefaultParentFraction = 0.2F;
    static constexpr float kDefaultCurrentFraction = 0.5F;
    static constexpr float kMinFraction = 0.12F;
    struct Fractions {
      float parent = kDefaultParentFraction;
      float current = kDefaultCurrentFraction;
      bool operator==(const Fractions&) const = default;
    };
    // Keeps every column at least kMinFraction wide: parent first, then current, and the rest for the next one.
    [[nodiscard]] static Fractions clampFractions(float parent, float current);
    // A divider moved by `delta` (a share of the view). The parent|current line keeps the next column's width; the
    // current|next line keeps the parent's.
    [[nodiscard]] static Fractions dragFractions(Fractions start, bool parentDivider, float delta);
    // A share as settings keep it: rounded to four places, so a column at its float minimum saves as 0.12 and the
    // settings' [0.12, 0.76] rule accepts it.
    [[nodiscard]] static double savedFraction(float fraction);
    Fractions fractions;
    // Starts from `source`'s folder and its history.
    void start(BrowserController& source, bool showParents = true);
    void clear();
    void collectRetired();
    void synchronize();
    // Explicit navigation makes this column the current folder.
    bool focus(std::size_t index);
    // A click's move: like focus, but a parent column keeps the rows the click selected instead of its path.
    bool bring(std::size_t index);
    // Focus for selection and file actions in the three-column window.
    bool focusInPlace(std::size_t index);
    void load(std::size_t index);
    void interact(std::size_t index);
    bool enter();
    // History of the current folder in the window, or the deepest open folder in the scrolling view.
    bool back();
    bool forward();
    [[nodiscard]] bool canBack() const { return m_historyIndex > 0; }
    [[nodiscard]] bool canForward() const { return m_historyIndex + 1 < m_history.size(); }
    // Adds the first column's parent in front of it and opens it as the current folder.
    bool up();
    // Drops the columns above the nearest root folder, for roots that became known after the chain was built.
    // Windowed columns keep their one parent instead.
    void reroot();
    // The three-column window keeps the current folder, its parent and a preview of its selection.
    // Explicit navigation can shift the window. Focusing a side column leaves the current folder in place.
    void setWindowed(bool windowed);
    [[nodiscard]] bool windowed() const { return m_windowed; }
    [[nodiscard]] bool enabled() const { return !m_columns.empty(); }
    [[nodiscard]] std::size_t focused() const { return m_focused; }
    [[nodiscard]] std::size_t current() const { return m_windowed ? m_current : m_focused; }
    [[nodiscard]] BrowserController& active() const { return *m_columns[m_focused]->browser; }
    [[nodiscard]] const std::vector<std::unique_ptr<Column>>& columns() const { return m_columns; }
    void setChangedCallback(std::function<void()> callback) { m_changed = std::move(callback); }
    void setFileActivatedCallback(std::function<void(const Location&)> callback) { m_activate = std::move(callback); }
    // Folders that new parent chains stop at, like Places in the sidebar.
    void setRootCallback(std::function<bool(const Location&)> callback) { m_isRoot = std::move(callback); }

  private:
    std::unique_ptr<Column> makeColumn(BrowserController& source, const Location& location, bool inheritHistory = true);
    void buildChain(std::unique_ptr<Column> current);
    void show(const Location& target);
    void record();
    void trim(std::size_t count);
    void retire(std::unique_ptr<Column> column);
    void dropFirst();
    void notify() const;
    void findPathEntry(Column& parent, Column& child);
    // Applies the windowed limits after navigation; true when it changed the columns.
    bool keepWindow();
    std::vector<std::unique_ptr<Column>> m_columns, m_retired;
    std::size_t m_focused = 0;
    std::size_t m_current = 0;
    std::uint64_t m_nextId = 0;
    bool m_showParents = true;
    bool m_windowed = false;
    std::vector<Location> m_history;
    std::size_t m_historyIndex = 0;
    std::function<void()> m_changed;
    std::function<void(const Location&)> m_activate;
    std::function<bool(const Location&)> m_isRoot;
  };

  // A click on a row in a side column of the three-column window brings that column into the middle once the click
  // is over. Moving the columns under a held button would let pointer jitter drag the item onto whatever folder slid
  // under the pointer, and would send a double-click's second press to a different item.
  class SideColumnClick {
  public:
    // How long a release waits for a second click before the columns move: a row's double-click time.
    static constexpr std::chrono::milliseconds kWait{400};
    // A plain left press on a row of column `index`; the current column moves nothing.
    void press(const MillerColumns& columns, std::size_t index);
    // Any other press keeps the columns where they are.
    void cancel() noexcept { m_pending.reset(); }
    // The button's release: true when a move now waits kWait. A release that ends a drag moves nothing.
    bool release(bool dragging) noexcept;
    // After the wait: the column to bring into the middle, unless the folders changed meanwhile (a double-click
    // opened a folder, or Back was pressed).
    [[nodiscard]] std::optional<std::size_t> take(const MillerColumns& columns);

  private:
    struct Pending {
      std::uint64_t column;
      Location location;
      std::uint64_t current;
      Location currentLocation;
      bool held = true;
    };
    std::optional<Pending> m_pending;
  };
} // namespace luciole

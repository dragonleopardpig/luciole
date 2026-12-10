#pragma once

#include "fs/drive_monitor.h"
#include "model/directory_options.h"
#include "ui/controls/virtual_grid_view.h"

#include <chrono>
#include <functional>
#include <set>

namespace luciole {
  std::string driveStatusText(const Drive& drive);

  class ComputerView final : private VirtualGridAdapter, public VirtualGridView {
  public:
    ComputerView();
    ~ComputerView() override;

    void sync(const std::vector<Drive>& drives, ViewMode mode, ActivationMode activationMode);
    bool key(std::uint32_t sym, std::uint32_t modifiers);
    std::size_t driveCount() const { return m_drives.size(); }
    std::size_t selectionCount() const { return m_selected.size(); }

    std::function<std::uint32_t()> modifiers;
    std::function<void(const std::string&)> open;
    std::function<void(const std::string&)> properties;
    std::function<void(const std::string&, bool)> openBeside;
    std::function<void(const std::string&, float, float)> menu;
    std::function<void()> selectionChanged;

  private:
    std::size_t itemCount() const override { return m_drives.size(); }
    std::unique_ptr<Node> createTile() override;
    void bindTile(Node& tile, std::size_t index, bool selected, bool hovered) override;
    std::string itemTooltip(std::size_t index) const override;
    bool onPointerPress(std::size_t index, float, float, float, float) override;
    bool onPointerDrag(std::optional<std::size_t>, float, float, float, float) override;
    PointerReleaseResult onPointerRelease(std::optional<std::size_t> index) override;
    void onPointerCancel() override;
    bool onBackgroundPointerPress() override;
    void onActivate(std::size_t index) override;
    void onSecondaryActivate(std::size_t index, float x, float y) override;

    std::optional<std::size_t> indexOf(const std::string& key) const;
    void select(std::size_t index, std::uint32_t mods, bool pointer);
    void refreshSelection(bool reveal = false);

    std::vector<Drive> m_drives;
    std::set<std::string> m_selected;
    std::string m_cursor;
    std::string m_anchor;
    std::string m_pressed;
    std::string m_lastClick;
    std::chrono::steady_clock::time_point m_lastClickTime;
    bool m_singleClick = false;
  };
} // namespace luciole

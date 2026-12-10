#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class Button;
class Flex;
class Label;
class PageContext;
struct KeyboardEvent;

namespace luciole {
  class Location;
  class TerminalView;

  class TerminalPane {
  public:
    TerminalPane(PageContext& page, std::function<std::uint32_t()> modifiers)
        : m_page(page), m_modifiers(std::move(modifiers)) {}
    std::unique_ptr<Flex> build();
    bool open(const Location& location);
    bool hide();
    // Ends every shell, for a page that left its window.
    void closeAll();
    bool key(const KeyboardEvent& event);
    void setAvailableHeight(float height);

  private:
    struct Tab {
      TerminalView* view;
      std::string directory;
      unsigned id;
    };

    TerminalView* current() const;
    bool add(std::string directory);
    void close(unsigned id);
    void select(std::size_t index, bool focus);
    void step(int direction);
    void show(bool visible);
    void confirmPaste(std::function<void()> paste);

    PageContext& m_page;
    std::function<std::uint32_t()> m_modifiers;
    Flex *m_panel = nullptr, *m_content = nullptr;
    Button *m_previous = nullptr, *m_next = nullptr, *m_add = nullptr;
    Label* m_title = nullptr;
    std::vector<Tab> m_tabs;
    unsigned m_nextId = 0;
    std::size_t m_index = 0;
    float m_height = 250.0F, m_availableHeight = 0.0F, m_dragOrigin = 0.0F, m_dragHeight = 0.0F;
    std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
  };
} // namespace luciole

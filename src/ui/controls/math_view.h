#pragma once

#include "render/scene/node.h"
#include "ui/palette.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

class Label;
class RectNode;
class Renderer;

// A formula set out as TeX sets it: fractions stacked over their bar, roots under theirs, limits over and under big
// operators, delimiters as tall as what they hold, matrices and cases. What stands on one line between these is
// drawn as texText draws it.
class MathView final : public Node {
public:
  // Width, and height above and below the baseline.
  struct Extent {
    float width = 0.0F;
    float ascent = 0.0F;
    float descent = 0.0F;
    bool operator==(const Extent&) const = default;
  };

  MathView();

  // The formula, as $$ ... $$ when `display`, `fontSize` big in `color`; layout() sets it out.
  void show(std::string_view tex, bool display, float fontSize, ColorRole color);
  // Sets the formula out with its baseline `ascent` below the view's top, and sizes the view to it.
  Extent layout(Renderer& renderer);
  [[nodiscard]] const Extent& extent() const { return m_extent; }
  // The pieces drawn: text and lines. For tests.
  [[nodiscard]] std::size_t lines() const;
  [[nodiscard]] std::size_t texts() const;

private:
  std::string m_tex;
  bool m_display = false;
  float m_fontSize = 0.0F;
  ColorRole m_color = ColorRole::OnSurface;
  float m_scale = 0.0F;
  std::uint64_t m_generation = 0;
  bool m_dirty = true;
  Extent m_extent;
  std::vector<Label*> m_labels;
  std::vector<RectNode*> m_rules;
  std::size_t m_usedLabels = 0;
  std::size_t m_usedRules = 0;
};

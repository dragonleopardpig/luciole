#include "ui/controls/file_preview_view.h"

#include "browser/location_presentation.h"
#include "browser/time_format.h"
#include "config/keybinds.h"
#include "cursor-shape-v1-client-protocol.h"
#include "fs/file_metadata.h"
#include "fs/gio_ptr.h"
#include "i18n/i18n.h"
#include "ui/browser/preview_layout.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/card_style.h"
#include "ui/controls/file_metadata_view.h"
#include "ui/controls/folder_totals_view.h"
#include "ui/controls/label.h"
#include "ui/controls/selectable_label.h"
#include "ui/controls/structured_preview_view.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <linux/input-event-codes.h>

namespace {
  // Type icon shown on the stage when the file has neither an image nor a text preview, also while one loads.
  constexpr float kFallbackIconSize = 128.0F;
  constexpr float kToolSize = 24.0F;
  constexpr float kPercentWidth = 40.0F;
  constexpr float kStatusPillHeight = 20.0F;
  constexpr int kMinZoom = 25, kMaxZoom = 400, kZoomStep = 25;

  // One compact contents line for a selected folder; Properties keeps the detailed inspection notes.
  std::string folderContentsLine(const luciole::FolderTotalsSnapshot& totals) {
    const auto line = std::format("{} · {}", folderTotalsSizeText(totals), folderTotalsCountsText(totals));
    return totals.phase == luciole::FolderTotalsPhase::Running ? i18n::tr("preview.panel.calculating") + " · " + line
        : totals.partial()                                     ? i18n::tr("preview.panel.partial") + " · " + line
                                                               : line;
  }
} // namespace

class FilePreviewView::ImageArea final : public InputArea {
public:
  explicit ImageArea(std::unique_ptr<luciole::FileIcon> image) : m_image(image.get()) {
    setFocusable(true);
    setRetainsFocusOnPointerRelease(true);
    addChild(std::move(image));
    setOnPress([this](const PointerData& event) {
      if (event.button == BTN_LEFT && event.pressed) {
        m_pointerX = event.localX;
        m_pointerY = event.localY;
      }
    });
    setOnMotion([this](const PointerData& event) {
      if (!pressed() || m_zoom <= 1.0F) {
        return;
      }
      m_pan.x += event.localX - m_pointerX;
      m_pan.y += event.localY - m_pointerY;
      m_pointerX = event.localX;
      m_pointerY = event.localY;
      markLayoutDirty();
    });
  }

  void setImage(int width, int height, int zoom) {
    const float factor = static_cast<float>(zoom) / 100.0F;
    if (width != m_sourceWidth || height != m_sourceHeight || factor != m_zoom) {
      m_sourceWidth = width;
      m_sourceHeight = height;
      m_zoom = factor;
      setClipChildren(factor > 1.0F);
      setCursorShape(factor > 1.0F ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
      markLayoutDirty();
    }
  }

  struct Pan {
    float x = 0.0F, y = 0.0F;
  };

  Pan pan() const { return m_pan; }

  void setPan(Pan pan) {
    m_pan = pan;
    markLayoutDirty();
  }

  void setZoom(int zoom) { setImage(m_sourceWidth, m_sourceHeight, m_sourceWidth > 0 ? zoom : 100); }

private:
  LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override {
    return m_image->measure(renderer, constraints);
  }

  void doArrange(Renderer& renderer, const LayoutRect& rect) override {
    setPosition(rect.x, rect.y);
    setSize(rect.width, rect.height);
    const auto sourceWidth = static_cast<float>(std::max(1, m_sourceWidth));
    const auto sourceHeight = static_cast<float>(std::max(1, m_sourceHeight));
    const auto fit = std::min(rect.width / sourceWidth, rect.height / sourceHeight) * m_zoom;
    const auto overflowX = std::max(0.0F, sourceWidth * fit - rect.width) / 2.0F;
    const auto overflowY = std::max(0.0F, sourceHeight * fit - rect.height) / 2.0F;
    m_pan.x = std::clamp(m_pan.x, -overflowX, overflowX);
    m_pan.y = std::clamp(m_pan.y, -overflowY, overflowY);
    const auto zoomWidth = rect.width * m_zoom;
    const auto zoomHeight = rect.height * m_zoom;
    m_image->arrange(
        renderer,
        {m_pan.x + (rect.width - zoomWidth) / 2.0F, m_pan.y + (rect.height - zoomHeight) / 2.0F, zoomWidth, zoomHeight}
    );
  }

  luciole::FileIcon* m_image;
  int m_sourceWidth = 0, m_sourceHeight = 0;
  Pan m_pan;
  float m_pointerX = 0.0F, m_pointerY = 0.0F, m_zoom = 1.0F;
};

FilePreviewView::FilePreviewView(
    luciole::FileIconCache& icons, bool quick, int& textZoom, int& imageZoom, Actions actions
)
    : m_quick(quick), m_textZoom(textZoom), m_imageZoom(imageZoom),
      m_imageZoomChanged(std::move(actions.imageZoomChanged)),
      m_presentationChanged(std::move(actions.presentationChanged)),
      m_showDocumentPage(std::move(actions.showDocumentPage)), m_showTextPage(std::move(actions.showTextPage)) {
  setDirection(FlexDirection::Vertical);
  setAlign(FlexAlign::Stretch);
  buildHeader(actions);
  buildPageControls();
  auto body = ui::scrollView({.viewportPaddingH = 0, .viewportPaddingV = 0, .fillWidth = true, .flexGrow = 1});
  m_scroll = body.get();
  body->content()->setAlign(FlexAlign::Stretch);
  body->content()->setGap(Style::spaceMd);
  auto image = std::make_unique<luciole::FileIcon>(icons, 192);
  m_image = image.get();
  auto document = std::make_unique<ImageArea>(std::move(image));
  m_imageArea = document.get();
  const auto literal = [](Label& label) { label.setUseMarkup(false); };
  // Text previews read as a page on the stage, scrolling inside it so the facts below stay put.
  auto text = ui::scrollView(
      {.out = &m_textScroll,
       .viewportPaddingH = Style::spaceSm,
       .viewportPaddingV = 0.0F,
       .fillWidth = true,
       .flexGrow = 1}
  );
  // Caption size, like the Details values: more lines fit on the page.
  text->content()->addChild(
      ui::selectableLabel({.out = &m_text, .label = {.fontSize = Style::fontSizeCaption, .fontFamily = "monospace"}})
  );
  auto rendered = std::make_unique<StructuredPreviewView>(icons);
  m_rendered = rendered.get();
  text->content()->addChild(std::move(rendered));
  text->content()->setAlign(FlexAlign::Stretch);
  m_paletteConn = paletteChanged().connect([this] {
    if (m_highlights) {
      updateTextHighlights();
    }
  });
  // Full content width, styled like the Details card below so their edges line up.
  auto page = ui::column(
      {.out = &m_page,
       .align = FlexAlign::Stretch,
       .fillWidth = true,
       .clipChildren = true,
       .configure =
           [](Flex& page) {
             page.setCardStyle();
             page.setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow));
             // The page holds the vertical inset; the viewport clips at its own edge, so lines stop short of the
             // border.
             page.setPadding(Style::spaceSm, 0.0F);
           }},
      std::move(text)
  );
  // Every file shows in the same fixed stage, so stepping through files never moves the name or Details.
  body->content()->addChild(
      ui::column(
          {.out = &m_stage, .align = FlexAlign::Center, .justify = FlexJustify::Center}, std::move(document),
          std::move(page)
      )
  );
  body->content()->addChild(
      ui::label({.out = &m_name, .fontWeight = FontWeight::SemiBold, .maxLines = 3, .configure = literal})
  );
  auto details = std::make_unique<FileMetadataView>();
  m_metadata = details.get();
  Flex* card = nullptr;
  // A short preview status ("Truncated", "File changed") rides in the Details heading, taking no row of its own.
  auto detailsCard = luciole::card(
      i18n::tr("common.details"), &card,
      ui::row(
          {.out = &m_statusPill,
           .align = FlexAlign::Center,
           .paddingH = Style::spaceSm,
           .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh),
           .radius = kStatusPillHeight / 2.0F,
           .height = kStatusPillHeight},
          ui::label({.out = &m_status, .fontSize = Style::fontSizeCaption, .maxLines = 1, .configure = literal})
      )
  );
  m_details = detailsCard.get();
  card->addChild(std::move(details));
  body->content()->addChild(std::move(detailsCard));
  addChild(std::move(body));
  m_text->label().setFontSize(Style::fontSizeCaption * static_cast<float>(m_textZoom) / 100.0F);
  updateZoomControls();
}

void FilePreviewView::buildHeader(Actions& actions) {
  const float size = m_quick ? Style::controlHeightSm : kToolSize;
  const auto tool = [size](Button** out, std::string glyph, std::string tooltip, std::function<void()> click) {
    return ui::button(
        {.out = out,
         .glyph = std::move(glyph),
         .glyphSize = Style::baseGlyphSize,
         .controlHeight = size,
         .variant = ButtonVariant::Ghost,
         .tooltip = std::move(tooltip),
         .minWidth = size,
         .padding = 0.0F,
         .onClick = std::move(click),
         .configure = [](Button& button) { button.inputArea()->setRetainsFocusOnPointerRelease(true); }}
    );
  };
  auto controls = ui::row(
      {.align = FlexAlign::Center,
       .justify = FlexJustify::End,
       .gap = m_quick ? Style::spaceXs : 0.0F,
       .minHeight = size}
  );
  if (!m_quick) {
    m_dockHeader = controls.get();
    controls->addChild(
        ui::row(
            {.out = &m_dockTitle, .align = FlexAlign::Center, .gap = Style::spaceXs, .flexGrow = 1},
            ui::glyph({.glyph = "eye", .color = colorSpecFromRole(ColorRole::Primary)}),
            ui::label(
                {.out = &m_heading,
                 .text = i18n::tr("preview.panel.title"),
                 .fontWeight = FontWeight::SemiBold,
                 .maxLines = 1,
                 .flexGrow = 1}
            )
        )
    );
  }
  controls->addChild(
      ui::row(
          {.out = &m_zoomControls, .align = FlexAlign::Center, .justify = FlexJustify::Center, .gap = 0.0F},
          tool(&m_zoomOut, "minus", i18n::tr("shortcuts.command.zoom-out"), [this] { setZoom(zoom() - kZoomStep); }),
          ui::button(
              {.out = &m_zoomReset,
               .fontSize = Style::fontSizeCaption,
               .controlHeight = size,
               .variant = ButtonVariant::Ghost,
               .tooltip = i18n::tr("preview.controls.reset-zoom"),
               .minWidth = kPercentWidth,
               .maxWidth = kPercentWidth,
               .padding = 0.0F,
               .onClick = [this] { setZoom(100); },
               .configure = [](Button& button) { button.inputArea()->setRetainsFocusOnPointerRelease(true); }}
          ),
          tool(&m_zoomIn, "plus", i18n::tr("shortcuts.command.zoom-in"), [this] { setZoom(zoom() + kZoomStep); })
      )
  );
  controls->addChild(tool(&m_sourceToggle, "code", i18n::tr("preview.controls.show-source"), [this] {
    m_showSource = !m_showSource;
    m_text->clearSelection();
    m_textScroll->requestScrollToOffset(0);
    m_imageArea->setPan({});
    if (m_presentationChanged) {
      m_presentationChanged();
    }
  }));
  controls->addChild(tool(&m_fullText, "file-text", i18n::tr("preview.controls.view-full-text"), [this] {
    m_showTextPage(m_textPage ? 0 : 1);
  }));
  controls->addChild(tool(&m_open, "folder-open", i18n::tr("common.open"), std::move(actions.open)));
  controls->addChild(
      tool(&m_openWith, "external-link", i18n::tr("preview.panel.open-with"), std::move(actions.openWith))
  );
  if (m_quick && actions.scratchpad) {
    controls->addChild(tool(nullptr, "notes", i18n::tr("scratchpad.editor.title"), std::move(actions.scratchpad)));
  }
  // Markdown has three editors: Edit formatted edits the document as it reads here, with a toolbar for its styles;
  // the external one (the system's default Markdown app) edits it in its own window, which the preview follows as it
  // saves; Edit
  // Source edits the text here.
  if (actions.editFormatted) {
    controls->addChild(
        tool(&m_editFormatted, "typography", i18n::tr("preview.format.title"), std::move(actions.editFormatted))
    );
    m_editFormatted->setVisible(false);
    m_editFormatted->setParticipatesInLayout(false);
  }
  if (actions.editVisually) {
    controls->addChild(tool(&m_editVisually, "writing", {}, std::move(actions.editVisually)));
    m_editVisually->setVisible(false);
    m_editVisually->setParticipatesInLayout(false);
  }
  if (actions.edit) {
    controls->addChild(tool(&m_edit, "pencil-code", i18n::tr("preview.edit.title"), std::move(actions.edit)));
  }
  if (m_quick) {
    luciole::applyDialogStyle(*this);
    controls->addChild(tool(
        &m_expandPreview, "arrows-maximize", i18n::tr("preview.panel.expand-text-preview"),
        std::move(actions.toggleExpanded)
    ));
    addChild(
        luciole::dialogHeader(
            i18n::tr("preview.panel.title"), "eye", std::move(actions.close), &m_heading, std::move(controls)
        )
    );
    return;
  }

  setPadding(Style::spaceMd);
  setGap(Style::spaceMd);
  setFill(colorSpecFromRole(ColorRole::Surface));
  controls->addChild(
      ui::button(
          {.out = &m_close,
           .glyph = "x",
           .glyphSize = Style::baseGlyphSize,
           .controlHeight = kToolSize,
           .variant = ButtonVariant::Ghost,
           .tooltip = i18n::tr("preview.panel.close"),
           .followsCloseButtons = true,
           .padding = 0.0F,
           .onClick = std::move(actions.close)}
      )
  );
  addChild(std::move(controls));
}

void FilePreviewView::fitDockHeader(float width) {
  const bool zoomable = m_zoomControls->visible();
  const std::array tools{
      zoomable ? m_zoomOut : nullptr,
      zoomable ? m_zoomIn : nullptr,
      m_sourceToggle,
      m_fullText,
      m_open,
      m_openWith,
      m_editFormatted,
      m_editVisually,
      m_edit,
      m_close
  };
  const auto count = static_cast<float>(std::ranges::count_if(tools, [](const Button* button) {
    return button && button->visible();
  }));
  const float inner = width - Style::spaceMd * 2;
  const float available = inner - (zoomable ? kPercentWidth : 0.0F);
  // The last column in Columns view can be narrower than the side pane's minimum width.
  const bool wrap = zoomable && available < count * Style::baseGlyphSize;
  m_dockHeader->setWrap(wrap);
  m_zoomControls->setMinWidth(wrap ? inner : 0.0F);
  const float perTool = wrap ? std::min((inner - kPercentWidth) / 2, inner / (count - 2)) : available / count;
  const float size = std::clamp(std::floor(perTool), Style::baseGlyphSize, kToolSize);
  // Glyph buttons measure as squares, so reducing width alone cannot fit a narrow pane.
  for (auto* button : tools) {
    if (button) {
      button->setMinWidth(size);
      button->setControlHeight(size);
      button->setGlyphSize(std::clamp(size - Style::spaceXs, Style::fontSizeBody, Style::baseGlyphSize));
    }
  }
  // Keep the actions in reach when the pane is narrow, dropping the title first and then the eye.
  const float remaining = available - count * size;
  m_dockTitle->setVisible(remaining >= kToolSize);
  m_dockTitle->setParticipatesInLayout(m_dockTitle->visible());
  m_heading->setVisible(remaining >= 84.0F);
  m_heading->setParticipatesInLayout(m_heading->visible());
  m_heading->setMaxWidth(std::max(1.0F, remaining - Style::baseGlyphSize - Style::spaceXs));
}

void FilePreviewView::buildPageControls() {
  const auto toolProps = [](Button** out, std::string glyph, std::string tooltip, std::function<void()> click) {
    return ui::ButtonProps{
        .out = out,
        .glyph = std::move(glyph),
        .controlHeight = Style::controlHeightSm,
        .variant = ButtonVariant::Ghost,
        .tooltip = std::move(tooltip),
        .onClick = std::move(click),
        .configure = [](Button& button) { button.inputArea()->setRetainsFocusOnPointerRelease(true); }
    };
  };
  addChild(
      ui::row(
          {.out = &m_documentControls,
           .align = FlexAlign::Center,
           .justify = FlexJustify::Center,
           .gap = Style::spaceXs},
          ui::button(toolProps(
              &m_firstPage, "chevrons-left", i18n::tr("preview.controls.first-page"), [this] { m_showTextPage(1); }
          )),
          ui::button(toolProps(
              &m_previousPage, "chevron-left", i18n::tr("preview.controls.previous-page"), [this] { stepDocument(-1); }
          )),
          ui::label(
              {.out = &m_pageNumber,
               .fontSize = Style::fontSizeCaption,
               .minWidth = 52.0F,
               .maxLines = 1,
               .textAlign = TextAlign::Center}
          ),
          ui::button(toolProps(
              &m_nextPage, "chevron-right", i18n::tr("preview.controls.next-page"), [this] { stepDocument(1); }
          )),
          ui::button(toolProps(&m_lastPage, "chevrons-right", i18n::tr("preview.controls.last-page"), [this] {
            m_showTextPage(m_textPages);
          }))
      )
  );
  m_documentControls->setVisible(false);
  m_documentControls->setParticipatesInLayout(false);
}

void FilePreviewView::setStageHeight(float height) {
  m_stage->setMinHeight(height);
  m_stage->setMaxHeight(height);
  m_page->setMinHeight(height);
  m_page->setMaxHeight(height);
  if (m_stageImage) {
    m_image->setPreviewHeight(std::max(1.0F, height - luciole::kPreviewImageInset * 2));
  }
}

void FilePreviewView::arrangeFilling(Renderer& renderer, const LayoutRect& rect) {
  // The first pass clamps the pan to the smaller stage. If the stage grows, clamp the original
  // drag against the final bounds instead, including any axis that only overflows at the larger size.
  const auto pan = m_imageArea->pan();
  arrange(renderer, rect);
  if (m_quick || !m_stage->visible()) {
    return;
  }
  // The stage stopped at 4:3 or half the pane, leaving the pane empty below Details. Grow it by what is left over;
  // when the facts are taller than the pane, it keeps the size sync() gave it and the body scrolls as before.
  const float slack = m_scroll->contentViewportHeight() - m_scroll->content()->height();
  const float target = std::max(m_baseStageHeight, m_stage->height() + slack);
  if (std::abs(target - m_stage->height()) < 0.5F) {
    return;
  }
  m_imageArea->setPan(pan);
  setStageHeight(target);
  arrange(renderer, rect);
}

void FilePreviewView::setClosable(bool closable) {
  if (m_close && m_close->visible() != closable) {
    m_close->setVisible(closable);
    m_close->setParticipatesInLayout(closable);
  }
}

void FilePreviewView::setVisualEditor(const std::string& tooltip) {
  m_visualEditor = tooltip;
  if (m_editVisually && !tooltip.empty()) {
    m_editVisually->setTooltip(tooltip);
  }
}

void FilePreviewView::sync(
    const luciole::PreviewSnapshot& snapshot, float width, float height, std::string_view typeLabel,
    luciole::TimeFormat timeFormat, bool expanded
) {
  const float budget = std::max(40.0F, width - Style::spaceMd * 2 - Style::scrollbarWidth - Style::scrollbarGap);
  m_name->setMaxWidth(budget);
  // Half the card: the "Details" heading keeps its room beside the badge.
  m_status->setMaxWidth(std::max(40.0F, budget / 2.0F - Style::spaceSm * 2));
  const auto& entry = snapshot.entry;
  const std::string location = entry ? entry->location().uri() : "";
  const auto& full = snapshot.fullText;
  const auto textPage = full ? full->number : 0;
  if (location != m_location || m_textPage != textPage) {
    if (location != m_location) {
      m_showSource = false;
      m_location = location;
    }
    m_textPage = textPage;
    m_zoomWheelSteps = m_pageWheelSteps = 0.0F;
    m_text->clearSelection();
    m_scroll->requestScrollToOffset(0);
    m_imageArea->setPan({});
    m_textScroll->requestScrollToOffset(0);
  }
  const auto* image = snapshot.image && snapshot.image->pixels ? &*snapshot.image->pixels : nullptr;
  const bool modeAvailable = !full
      && !snapshot.text.empty()
      && (snapshot.rendered || (image && snapshot.source == luciole::PreviewSource::Svg));
  const bool showRendered = full || (!m_showSource && snapshot.rendered);
  const auto* pixels = full || (m_showSource && !snapshot.text.empty()) ? nullptr : image;
  const bool page = showRendered || (!pixels && !snapshot.text.empty());
  m_textPages = full ? full->count : 0;
  const bool paginate = full ? m_textPages > 1 : snapshot.documentPages > 1;
  const bool reading = snapshot.requestedTextPage != 0;
  const bool canExpand = snapshot.truncated && m_showTextPage;
  m_fullText->setVisible(canExpand);
  m_fullText->setParticipatesInLayout(canExpand);
  m_fullText->setEnabled(!reading);
  m_fullText->setGlyph(reading ? "loader-2" : full ? "arrow-back-up" : "file-text");
  m_fullText->setTooltip(
      i18n::tr(
          reading    ? "preview.edit.loading"
              : full ? "preview.controls.back-to-preview"
                     : "preview.controls.view-full-text"
      )
  );
  m_sourceToggle->setVisible(modeAvailable);
  m_sourceToggle->setParticipatesInLayout(modeAvailable);
  m_sourceToggle->setGlyph(m_showSource ? "eye" : "code");
  m_sourceToggle->setTooltip(
      i18n::tr(m_showSource ? "preview.controls.show-rendered" : "preview.controls.show-source")
  );
  m_zoomImage = entry
      && entry->contentType
      && !page
      && (snapshot.documentPage > 0 || (entry->contentType->starts_with("image/") && pixels));
  const bool zoomable = page || m_zoomImage;
  const float controlsHeight = paginate ? Style::controlHeightSm + Style::spaceMd : 0.0F;
  const auto stage = luciole::previewStage(width, height - controlsHeight, m_quick, expanded);
  // The stage holds the image box plus room for its shadow; the text page fills all of it.
  const float stageHeight = stage.height + luciole::kPreviewImageInset * 2;
  m_baseStageHeight = stageHeight;
  m_stageImage = pixels != nullptr;
  m_stage->setMinHeight(stageHeight);
  m_stage->setMaxHeight(stageHeight);
  m_page->setMinHeight(stageHeight);
  m_page->setMaxHeight(stageHeight);
  const float textWidth = std::max(40.0F, budget - Style::spaceSm * 2 - Style::scrollbarWidth - Style::scrollbarGap);
  m_text->label().setMaxWidth(textWidth);
  m_text->setVisible(!showRendered);
  m_text->setParticipatesInLayout(!showRendered);
  m_rendered->setVisible(showRendered);
  m_rendered->setParticipatesInLayout(showRendered);
  m_rendered->setDocument(snapshot.rendered, full);
  m_rendered->setPresentation(textWidth, m_textZoom);
  const bool editable = entry
      && entry->type == luciole::FileType::Regular
      && !entry->symlink
      && entry->location().isNative()
      && (!snapshot.text.empty() || (entry->contentType && luciole::contentTypeIsText(*entry->contentType)));
  if (m_edit) {
    m_edit->setVisible(editable);
    m_edit->setParticipatesInLayout(editable);
  }
  if (m_editFormatted) {
    const bool formatted = editable && snapshot.source == luciole::PreviewSource::Markdown;
    m_editFormatted->setVisible(formatted);
    m_editFormatted->setParticipatesInLayout(formatted);
  }
  if (m_editVisually) {
    const bool visual = editable && !m_visualEditor.empty() && snapshot.source == luciole::PreviewSource::Markdown;
    m_editVisually->setVisible(visual);
    m_editVisually->setParticipatesInLayout(visual);
  }
  // The quick preview titles itself with the file name; the docked pane names it in the body. The empty-state hint
  // reads as plain secondary text.
  if (m_quick) {
    m_heading->setText(entry ? entry->displayName() : i18n::tr("preview.panel.title"));
  }
  const bool showName = !m_quick || !entry;
  m_name->setVisible(showName);
  m_name->setParticipatesInLayout(showName);
  m_name->setText(entry ? entry->displayName() : i18n::tr("preview.panel.empty"));
  m_name->setFontWeight(entry ? FontWeight::SemiBold : FontWeight::Normal);
  m_name->setColor(colorSpecFromRole(entry ? ColorRole::OnSurface : ColorRole::OnSurfaceVariant));
  luciole::MetadataFields metadata;
  luciole::MetadataFields fileFacts;
  if (entry) {
    const auto type = !typeLabel.empty()
        ? std::string(typeLabel)
        : luciole::fileTypeDescription(entry->type, entry->symlink, entry->contentType);
    metadata.push_back({i18n::tr("common.type"), type});
    if (entry->size && entry->type != luciole::FileType::Directory) {
      const luciole::GString size(g_format_size_full(*entry->size, G_FORMAT_SIZE_IEC_UNITS));
      metadata.push_back({i18n::tr("preview.panel.file-size"), size.get()});
    }
    if (snapshot.totals.phase != luciole::FolderTotalsPhase::Idle) {
      metadata.push_back({i18n::tr("preview.panel.contents"), folderContentsLine(snapshot.totals)});
    }
    if (entry->modifiedSeconds && *entry->modifiedSeconds <= G_MAXINT64) {
      fileFacts.push_back(
          {i18n::tr("common.modified"), luciole::formatExactTimestamp(entry->modifiedSeconds, timeFormat)}
      );
    }
    fileFacts.push_back(
        {.label = i18n::tr("common.location"),
         .value = luciole::locationEditText(entry->location()),
         .singleLine = true}
    );
    m_image->bindFile(*entry, colorSpecFromRole(ColorRole::OnSurface));
  }
  if (pixels) {
    // The image box is the whole stage; FileIcon contains the picture in it and rounds the fitted rect.
    m_image->setIconSize(stage.width);
    m_image->setPreviewHeight(stage.height);
    m_image->setPreparedImage(snapshot.image);
  } else {
    // Shrinks with a short stage, like the image and text page, instead of overflowing it.
    const float iconSize = std::min(kFallbackIconSize, std::max(16.0F, stage.height));
    m_image->setIconSize(iconSize);
    m_image->setPreviewHeight(0);
    m_image->setPreparedImage(nullptr);
  }
  if (m_documentPage != snapshot.documentPage) {
    m_scroll->requestScrollToOffset(0);
    m_imageArea->setPan({});
  }
  m_documentPage = snapshot.documentPage;
  m_documentPages = snapshot.documentPages;
  const auto current = full ? m_textPage : static_cast<std::uint64_t>(m_documentPage);
  const auto total = full ? m_textPages : static_cast<std::uint64_t>(m_documentPages);
  m_pageNumber->setText(
      i18n::tr("preview.controls.page-number", "page", std::to_string(current), "pages", std::to_string(total))
  );
  for (auto* jump : {m_firstPage, m_lastPage}) {
    jump->setVisible(m_textPages > 2);
    jump->setParticipatesInLayout(m_textPages > 2);
  }
  m_firstPage->setEnabled(!reading && current > 1);
  m_lastPage->setEnabled(!reading && current < total);
  m_previousPage->setEnabled(!reading && current > 1);
  m_nextPage->setEnabled(!reading && current < total);
  m_documentControls->setVisible(paginate);
  m_documentControls->setParticipatesInLayout(paginate);
  m_imageArea->setEnabled(paginate || m_zoomImage);
  m_imageArea->setImage(
      pixels ? pixels->width : 0, pixels ? pixels->height : 0, m_zoomImage && pixels ? m_imageZoom : 100
  );
  m_zoomControls->setVisible(zoomable);
  m_zoomControls->setParticipatesInLayout(zoomable);
  if (zoomable) {
    updateZoomControls();
  }
  if (m_expandPreview) {
    m_expandPreview->setVisible(page);
    m_expandPreview->setParticipatesInLayout(page);
    if (m_expanded != expanded) {
      m_expanded = expanded;
      m_expandPreview->setGlyph(expanded ? "arrows-minimize" : "arrows-maximize");
      m_expandPreview->setTooltip(
          expanded ? i18n::tr("preview.panel.collapse-text-preview") : i18n::tr("preview.panel.expand-text-preview")
      );
    }
  }
  m_stage->setVisible(entry.has_value());
  m_stage->setParticipatesInLayout(entry.has_value());
  m_imageArea->setVisible(!page);
  m_imageArea->setParticipatesInLayout(!page);
  m_page->setVisible(page);
  m_page->setParticipatesInLayout(page);
  m_details->setVisible(entry.has_value());
  m_details->setParticipatesInLayout(entry.has_value());
  metadata.insert(metadata.end(), snapshot.metadata.begin(), snapshot.metadata.end());
  metadata.insert(metadata.end(), fileFacts.begin(), fileFacts.end());
  // The table sits inside the Details card, which pads it on both sides.
  m_metadata->sync(metadata, std::max(40.0F, budget - Style::spaceMd * 2), true);
  m_status->setText(snapshot.message);
  m_status->setColor(colorSpecFromRole(
      snapshot.status == luciole::PreviewStatus::Error ? ColorRole::Error : ColorRole::OnSurfaceVariant
  ));
  const bool status = entry.has_value() && !snapshot.message.empty();
  m_statusPill->setVisible(status);
  m_statusPill->setParticipatesInLayout(status);
  if (m_sourceText != snapshot.text || m_highlights != snapshot.highlights) {
    m_sourceText = snapshot.text;
    m_highlights = snapshot.highlights;
    updateTextHighlights();
  }
  if (!m_quick) {
    fitDockHeader(width);
  }
  m_open->setEnabled(entry.has_value());
  m_openWith->setEnabled(
      entry
      && (entry->type == luciole::FileType::Regular || entry->type == luciole::FileType::Directory)
      && !entry->symlink
  );
}

bool FilePreviewView::selectionKey(std::uint32_t sym, std::uint32_t modifiers) {
  if (!visible()) {
    return false;
  }
  using Key = luciole::KeybindCommand;
  const auto matches = [&](Key key) { return luciole::keybindMatches(key, sym, modifiers); };
  const bool zoomFocus =
      m_zoomOut->inputArea()->focused() || m_zoomReset->inputArea()->focused() || m_zoomIn->inputArea()->focused();
  const bool documentFocus = m_previousPage->inputArea()->focused()
      || m_nextPage->inputArea()->focused()
      || m_firstPage->inputArea()->focused()
      || m_lastPage->inputArea()->focused();
  const bool previewFocus = m_quick || m_imageArea->focused() || documentFocus || zoomFocus;
  if (!m_textPage && m_documentControls->visible() && previewFocus) {
    if (matches(Key::MoveUp) || matches(Key::MovePageUp)) {
      stepDocument(-1);
      return true;
    }
    if (matches(Key::MoveDown) || matches(Key::MovePageDown)) {
      stepDocument(1);
      return true;
    }
    if (matches(Key::MoveFirst)) {
      m_showDocumentPage(1);
      return true;
    }
    if (matches(Key::MoveLast)) {
      m_showDocumentPage(m_documentPages);
      return true;
    }
  }
  const bool text = m_page->visible();
  const bool rendered = text && m_rendered->visible();
  if (text && (rendered ? m_rendered->selectionKey(sym, modifiers) : m_text->selectionKey(sym, modifiers))) {
    return true;
  }
  const bool textFocus = rendered ? m_rendered->hasTextFocus() : m_text->focused();
  if (!m_zoomControls->visible() || !(previewFocus || (text && (textFocus || m_fullText->inputArea()->focused())))) {
    return false;
  }
  if (matches(Key::ZoomIn)) {
    setZoom(zoom() + kZoomStep);
    return true;
  }
  if (matches(Key::ZoomOut)) {
    setZoom(zoom() - kZoomStep);
    return true;
  }
  if (matches(Key::ZoomReset)) {
    setZoom(100);
    return true;
  }
  if (!text || !m_textScroll->scrollable()) {
    return false;
  }
  if (matches(Key::MoveFirst)) {
    m_textScroll->requestScrollToOffset(0);
  } else if (matches(Key::MoveLast)) {
    m_textScroll->requestScrollToBottom();
  } else if (matches(Key::MoveUp)) {
    m_textScroll->scrollBy(-Style::scrollWheelStep);
  } else if (matches(Key::MoveDown)) {
    m_textScroll->scrollBy(Style::scrollWheelStep);
  } else if (matches(Key::MovePageUp)) {
    m_textScroll->scrollBy(-m_textScroll->contentViewportHeight());
  } else if (matches(Key::MovePageDown)) {
    m_textScroll->scrollBy(m_textScroll->contentViewportHeight());
  } else {
    return false;
  }
  return true;
}

int FilePreviewView::zoom() const { return m_zoomImage ? m_imageZoom : m_textZoom; }

void FilePreviewView::updateZoomControls() {
  const int percent = zoom();
  m_zoomReset->setText(i18n::tr("preview.controls.zoom-value", "percent", std::to_string(percent)));
  m_zoomReset->setVariant(percent == 100 ? ButtonVariant::Ghost : ButtonVariant::Primary);
  m_zoomOut->setEnabled(percent > kMinZoom);
  m_zoomIn->setEnabled(percent < kMaxZoom);
}

void FilePreviewView::setZoom(int requested) {
  const int percent = std::clamp(requested, kMinZoom, kMaxZoom);
  if (percent == zoom()) {
    return;
  }
  if (m_zoomImage) {
    m_imageZoom = percent;
    m_imageArea->setZoom(percent);
    m_imageZoomChanged();
  } else {
    m_textZoom = percent;
    m_text->label().setFontSize(Style::fontSizeCaption * static_cast<float>(percent) / 100.0F);
    m_rendered->setPresentation(m_text->label().maxWidth(), percent);
  }
  updateZoomControls();
}

void FilePreviewView::stepDocument(int direction) {
  if (m_textPage) {
    if (direction > 0 || m_textPage > 1) {
      m_showTextPage(direction > 0 ? m_textPage + 1 : m_textPage - 1);
    }
  } else if (m_documentPages > 1) {
    const auto target =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(m_documentPage) + direction, 1, m_documentPages);
    m_showDocumentPage(static_cast<int>(target));
  }
}

bool FilePreviewView::adjustmentWheel(float x, float y, float steps, bool zoom) {
  const bool handled = visible()
      && (zoom ? (m_zoomImage && m_imageArea->containsScenePoint(x, y))
                  || (m_page->visible() && m_page->containsScenePoint(x, y))
               : !m_textPage && m_documentControls->visible() && m_imageArea->containsScenePoint(x, y));
  if (!handled) {
    m_zoomWheelSteps = m_pageWheelSteps = 0.0F;
    return false;
  }
  if (std::isfinite(steps)) {
    auto& wheel = zoom ? m_zoomWheelSteps : m_pageWheelSteps;
    wheel = std::clamp(wheel + steps, -4.0F, 4.0F);
    const auto delta = static_cast<int>(wheel);
    wheel -= static_cast<float>(delta);
    if (delta != 0) {
      if (zoom) {
        setZoom(this->zoom() - delta * kZoomStep);
      } else {
        stepDocument(delta);
      }
    }
  }
  return true;
}

void FilePreviewView::updateTextHighlights() {
  if (!m_highlights) {
    m_text->setText(m_sourceText);
    return;
  }

  constexpr std::array roles{
      ColorRole::OnSurfaceVariant, ColorRole::Error,   ColorRole::Tertiary, ColorRole::Secondary,
      ColorRole::Primary,          ColorRole::Primary, ColorRole::Tertiary, ColorRole::OnSurface,
  };
  std::array<std::string, roles.size()> colors;
  std::ranges::transform(roles, colors.begin(), [](ColorRole role) { return formatRgbHex(colorForRole(role)); });

  const std::string_view text = m_sourceText;
  std::string markup;
  const auto appendEscaped = [&markup](std::string_view part) {
    const luciole::GString escaped(g_markup_escape_text(part.data(), static_cast<gssize>(part.size())));
    markup += escaped.get();
  };
  std::size_t offset = 0;
  for (const auto& span : *m_highlights) {
    appendEscaped(text.substr(offset, span.begin - offset));
    markup += "<span foreground=\"";
    markup += colors[span.color];
    markup += "\">";
    appendEscaped(text.substr(span.begin, span.end - span.begin));
    markup += "</span>";
    offset = span.end;
  }
  appendEscaped(text.substr(offset));
  m_text->setText(markup, true);
}

bool FilePreviewView::showsImage() const { return m_stage->visible() && m_imageArea->visible(); }
void FilePreviewView::clear(Renderer& renderer) {
  m_image->releaseFile(renderer);
  if (!visible()) {
    m_rendered->setDocument({});
  }
}

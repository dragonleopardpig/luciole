#include "ui/controls/file_preview_view.h"

#include "browser/location_presentation.h"
#include "browser/time_format.h"
#include "config/keybinds.h"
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
#include "ui/dialogs/dialog_chrome.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace {
  // Type icon shown on the stage when the file has neither an image nor a text preview, also while one loads.
  constexpr float kFallbackIconSize = 128.0F;
  constexpr float kStatusPillHeight = 20.0F;
  constexpr int kMinTextZoom = 25, kMaxTextZoom = 400, kTextZoomStep = 25;

  class PreviewImageArea final : public InputArea {
  public:
    explicit PreviewImageArea(std::unique_ptr<luciole::FileIcon> image) : m_image(image.get()) {
      setFocusable(true);
      setRetainsFocusOnPointerRelease(true);
      addChild(std::move(image));
    }

  private:
    LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override {
      return m_image->measure(renderer, constraints);
    }

    void doArrange(Renderer& renderer, const LayoutRect& rect) override {
      setPosition(rect.x, rect.y);
      setSize(rect.width, rect.height);
      m_image->arrange(renderer, {.width = rect.width, .height = rect.height});
    }

    luciole::FileIcon* m_image;
  };

  // One compact contents line for a selected folder; Properties keeps the detailed inspection notes.
  std::string folderContentsLine(const luciole::FolderTotalsSnapshot& totals) {
    const auto line = std::format("{} · {}", folderTotalsSizeText(totals), folderTotalsCountsText(totals));
    return totals.phase == luciole::FolderTotalsPhase::Running ? i18n::tr("preview.panel.calculating") + " · " + line
        : totals.partial()                                     ? i18n::tr("preview.panel.partial") + " · " + line
                                                               : line;
  }
} // namespace

FilePreviewView::FilePreviewView(luciole::FileIconCache& icons, bool quick, int& textZoom, Actions actions)
    : m_quick(quick), m_textZoom(textZoom), m_showDocumentPage(std::move(actions.showDocumentPage)) {
  setDirection(FlexDirection::Vertical);
  setAlign(FlexAlign::Stretch);
  std::unique_ptr<Button> editButton;
  if (actions.edit) {
    editButton = ui::button(
        {.out = &m_edit,
         .glyph = "pencil",
         .controlHeight = quick ? Style::controlHeight : 24.0F,
         .variant = ButtonVariant::Ghost,
         .tooltip = i18n::tr("preview.edit.title"),
         .visible = false,
         .participatesInLayout = false,
         .onClick = std::move(actions.edit)}
    );
  }
  if (quick) {
    // The quick preview is a dialog: same chrome, header, and footer as the others.
    luciole::applyDialogStyle(*this);
    auto expand = ui::button(
        {.out = &m_expandPreview,
         .glyph = "arrows-maximize",
         .variant = ButtonVariant::Ghost,
         .tooltip = i18n::tr("preview.panel.expand-text-preview"),
         .visible = false,
         .participatesInLayout = false,
         .onClick = std::move(actions.toggleExpanded)}
    );
    auto controls = ui::row({.align = FlexAlign::Center, .gap = Style::spaceXs});
    if (actions.scratchpad) {
      controls->addChild(
          ui::button(
              {.glyph = "notes",
               .variant = ButtonVariant::Ghost,
               .tooltip = i18n::tr("scratchpad.editor.title"),
               .onClick = std::move(actions.scratchpad)}
          )
      );
    }
    if (editButton) {
      controls->addChild(std::move(editButton));
    }
    controls->addChild(std::move(expand));
    addChild(
        luciole::dialogHeader(
            i18n::tr("preview.panel.title"), "eye", std::move(actions.close), &m_heading, std::move(controls)
        )
    );
  } else {
    // Docked, the preview is part of the flush content plane.
    setPadding(Style::spaceMd);
    setGap(Style::spaceMd);
    setFill(colorSpecFromRole(ColorRole::Surface));
    auto heading = ui::row(
        {.align = FlexAlign::Center, .gap = Style::spaceSm, .minHeight = 24.0F},
        ui::glyph({.glyph = "eye", .color = colorSpecFromRole(ColorRole::Primary)}),
        ui::label(
            {.out = &m_heading,
             .text = i18n::tr("preview.panel.title"),
             .fontWeight = FontWeight::SemiBold,
             .maxLines = 1,
             .flexGrow = 1}
        )
    );
    if (editButton) {
      heading->addChild(std::move(editButton));
    }
    heading->addChild(
        ui::button(
            {.glyph = "x",
             .glyphSize = Style::baseGlyphSize,
             .controlHeight = 24.0F,
             .variant = ButtonVariant::Ghost,
             .tooltip = i18n::tr("preview.panel.close"),
             .followsCloseButtons = true,
             .padding = Style::spaceXs,
             .width = 24.0F,
             .onClick = std::move(actions.close)}
        )
    );
    addChild(std::move(heading));
  }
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
              &m_previousPage, "chevron-left", i18n::tr("preview.controls.previous-page"), [this] { stepDocument(-1); }
          )),
          ui::label(
              {.out = &m_pageNumber,
               .fontSize = Style::fontSizeCaption,
               .minWidth = 52.0F,
               .maxLines = 1,
               .textAlign = TextAlign::Center}
          ),
          ui::button(toolProps(&m_nextPage, "chevron-right", i18n::tr("preview.controls.next-page"), [this] {
            stepDocument(1);
          }))
      )
  );
  addChild(
      ui::row(
          {.out = &m_zoomControls, .align = FlexAlign::Center, .justify = FlexJustify::Center, .gap = Style::spaceXs},
          ui::button(toolProps(
              &m_zoomOut, "minus", i18n::tr("shortcuts.command.zoom-out"),
              [this] { setTextZoom(m_textZoom - kTextZoomStep); }
          )),
          ui::button(
              {.out = &m_zoomReset,
               .controlHeight = Style::controlHeightSm,
               .variant = ButtonVariant::Outline,
               .tooltip = i18n::tr("preview.controls.reset-zoom"),
               .minWidth = 52.0F,
               .onClick = [this] { setTextZoom(100); },
               .configure = [](Button& button) { button.inputArea()->setRetainsFocusOnPointerRelease(true); }}
          ),
          ui::button(toolProps(&m_zoomIn, "plus", i18n::tr("shortcuts.command.zoom-in"), [this] {
            setTextZoom(m_textZoom + kTextZoomStep);
          }))
      )
  );
  for (auto* controls : {m_documentControls, m_zoomControls}) {
    controls->setVisible(false);
    controls->setParticipatesInLayout(false);
  }
  auto body = ui::scrollView({.viewportPaddingH = 0, .viewportPaddingV = 0, .fillWidth = true, .flexGrow = 1});
  m_scroll = body.get();
  body->content()->setAlign(FlexAlign::Stretch);
  body->content()->setGap(Style::spaceMd);
  auto image = std::make_unique<luciole::FileIcon>(icons, 192);
  m_image = image.get();
  auto document = std::make_unique<PreviewImageArea>(std::move(image));
  m_documentFocus = document.get();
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
  setTextZoom(m_textZoom);
  if (quick) {
    addChild(
        ui::row(
            {.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm},
            ui::button(
                {.out = &m_openWith,
                 .text = i18n::tr("preview.panel.open-with"),
                 .variant = ButtonVariant::Default,
                 .onClick = std::move(actions.openWith)}
            ),
            ui::button(
                {.out = &m_open,
                 .text = i18n::tr("common.open"),
                 .variant = ButtonVariant::Primary,
                 .minWidth = 88.0F,
                 .onClick = std::move(actions.open)}
            )
        )
    );
    return;
  }
  // The pane is narrow: both actions share its width rather than huddling at one edge.
  addChild(
      ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceSm},
          ui::button(
              {.out = &m_open,
               .text = i18n::tr("common.open"),
               .controlHeight = Style::controlHeightSm,
               .variant = ButtonVariant::Default,
               .paddingH = Style::spaceSm,
               .flexGrow = 1.0F,
               .onClick = std::move(actions.open)}
          ),
          ui::button(
              {.out = &m_openWith,
               .text = i18n::tr("preview.panel.open-with"),
               .controlHeight = Style::controlHeightSm,
               .variant = ButtonVariant::Outline,
               .tooltip = i18n::tr("preview.panel.open-with"),
               .paddingH = Style::spaceSm,
               .flexGrow = 1.0F,
               .onClick = std::move(actions.openWith)}
          )
      )
  );
}
void FilePreviewView::sync(
    const luciole::PreviewSnapshot& snapshot, float width, float height, std::string_view typeLabel,
    luciole::TimeFormat timeFormat, bool expanded
) {
  const float budget = std::max(40.0F, width - Style::spaceMd * 2 - Style::scrollbarWidth - Style::scrollbarGap);
  // Both headers hold a glyph ahead of the title.
  m_heading->setMaxWidth(
      std::max(1.0F, width - Style::spaceMd * 2 - Style::controlHeightSm - Style::spaceSm * 2 - Style::baseGlyphSize)
  );
  for (auto* button : {m_open, m_openWith}) {
    button->setMaxWidth(std::max(40.0F, width - Style::spaceMd * 2));
  }
  m_name->setMaxWidth(budget);
  // Half the card: the "Details" heading keeps its room beside the badge.
  m_status->setMaxWidth(std::max(40.0F, budget / 2.0F - Style::spaceSm * 2));
  const auto* pixels = snapshot.image && snapshot.image->pixels ? &*snapshot.image->pixels : nullptr;
  const bool page = !pixels && !snapshot.text.empty();
  const bool paginate = snapshot.documentPages > 1;
  const float controlsHeight = page || paginate ? Style::controlHeightSm + Style::spaceSm : 0.0F;
  const auto stage = luciole::previewStage(width, height - controlsHeight, m_quick, expanded);
  // The stage holds the image box plus room for its shadow; the text page fills all of it.
  const float stageHeight = stage.height + luciole::kPreviewImageInset * 2;
  m_stage->setMinHeight(stageHeight);
  m_stage->setMaxHeight(stageHeight);
  m_page->setMinHeight(stageHeight);
  m_page->setMaxHeight(stageHeight);
  m_text->label().setMaxWidth(
      std::max(40.0F, budget - Style::spaceSm * 2 - Style::scrollbarWidth - Style::scrollbarGap)
  );
  const auto& entry = snapshot.entry;
  if (m_edit) {
    const bool editable = entry
        && entry->type == luciole::FileType::Regular
        && !entry->symlink
        && entry->location().isNative()
        && (!snapshot.text.empty() || (entry->contentType && luciole::contentTypeIsText(*entry->contentType)));
    m_edit->setVisible(editable);
    m_edit->setParticipatesInLayout(editable);
  }
  const std::string location = entry ? entry->location().uri() : "";
  if (location != m_location) {
    m_location = location;
    m_wheelSteps = 0;
    m_text->clearSelection();
    m_scroll->requestScrollToOffset(0);
    m_textScroll->requestScrollToOffset(0);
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
    m_image->bind(luciole::iconSource(entry->icon), colorSpecFromRole(ColorRole::OnSurface));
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
  }
  m_documentPage = snapshot.documentPage;
  m_documentPages = snapshot.documentPages;
  m_pageNumber->setText(
      i18n::tr(
          "preview.controls.page-number", "page", std::to_string(m_documentPage), "pages",
          std::to_string(m_documentPages)
      )
  );
  m_previousPage->setEnabled(m_documentPage > 1);
  m_nextPage->setEnabled(m_documentPage < m_documentPages);
  m_documentControls->setVisible(paginate);
  m_documentControls->setParticipatesInLayout(paginate);
  m_documentFocus->setEnabled(paginate);
  m_zoomControls->setVisible(page);
  m_zoomControls->setParticipatesInLayout(page);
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
  m_documentFocus->setVisible(!page);
  m_documentFocus->setParticipatesInLayout(!page);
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
  if (m_documentControls->visible()
      && (m_quick
          || m_documentFocus->focused()
          || m_previousPage->inputArea()->focused()
          || m_nextPage->inputArea()->focused())) {
    if (matches(Key::MoveUp) || matches(Key::MovePageUp)) {
      stepDocument(-1);
    } else if (matches(Key::MoveDown) || matches(Key::MovePageDown)) {
      stepDocument(1);
    } else if (matches(Key::MoveFirst)) {
      m_showDocumentPage(1);
    } else if (matches(Key::MoveLast)) {
      m_showDocumentPage(m_documentPages);
    } else {
      return false;
    }
    return true;
  }
  if (!m_page->visible()) {
    return false;
  }
  if (m_text->selectionKey(sym, modifiers)) {
    return true;
  }
  if (!m_quick
      && !m_text->focused()
      && !m_zoomOut->inputArea()->focused()
      && !m_zoomReset->inputArea()->focused()
      && !m_zoomIn->inputArea()->focused()) {
    return false;
  }
  if (matches(Key::ZoomIn)) {
    setTextZoom(m_textZoom + kTextZoomStep);
    return true;
  }
  if (matches(Key::ZoomOut)) {
    setTextZoom(m_textZoom - kTextZoomStep);
    return true;
  }
  if (matches(Key::ZoomReset)) {
    setTextZoom(100);
    return true;
  }
  if (!m_textScroll->scrollable()) {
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

void FilePreviewView::setTextZoom(int zoom) {
  m_textZoom = std::clamp(zoom, kMinTextZoom, kMaxTextZoom);
  m_text->label().setFontSize(Style::fontSizeCaption * static_cast<float>(m_textZoom) / 100.0F);
  m_zoomReset->setText(i18n::tr("preview.controls.zoom-value", "percent", std::to_string(m_textZoom)));
  m_zoomReset->setVariant(m_textZoom == 100 ? ButtonVariant::Outline : ButtonVariant::Primary);
  m_zoomOut->setEnabled(m_textZoom > kMinTextZoom);
  m_zoomIn->setEnabled(m_textZoom < kMaxTextZoom);
}

void FilePreviewView::stepDocument(int direction) {
  if (m_documentPages > 1) {
    const auto target =
        std::clamp<std::int64_t>(static_cast<std::int64_t>(m_documentPage) + direction, 1, m_documentPages);
    m_showDocumentPage(static_cast<int>(target));
  }
}

bool FilePreviewView::adjustmentWheel(float x, float y, float steps, bool zoom) {
  const bool handled = visible()
      && (zoom ? m_page->visible() && m_page->containsScenePoint(x, y)
               : m_documentControls->visible() && m_documentFocus->containsScenePoint(x, y));
  if (!handled) {
    m_wheelSteps = 0;
    return false;
  }
  if (std::isfinite(steps)) {
    m_wheelSteps = std::clamp(m_wheelSteps + steps, -4.0F, 4.0F);
    const auto delta = static_cast<int>(m_wheelSteps);
    m_wheelSteps -= static_cast<float>(delta);
    if (delta != 0) {
      if (zoom) {
        setTextZoom(m_textZoom - delta * kTextZoomStep);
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

bool FilePreviewView::showsImage() const { return m_stage->visible() && m_documentFocus->visible(); }
void FilePreviewView::clear(Renderer& renderer) { m_image->releaseFile(renderer); }

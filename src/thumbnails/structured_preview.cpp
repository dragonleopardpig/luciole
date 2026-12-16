#include "thumbnails/structured_preview.h"

#include "fs/gio_ptr.h"
#include "fs/posix_fd.h"
#include "thumbnails/provider_process.h"
#include "thumbnails/thumbnail_provider.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <fcntl.h>
#include <filesystem>
#include <libxml/HTMLparser.h>
#include <libxml/tree.h>
#include <linux/openat2.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace {
  using namespace luciole;
  using namespace std::string_view_literals;
  constexpr std::size_t kMaxMarkupBytes = 256U * 1024U;
  // pandoc's HTML is several times the size of its Markdown, and over 40 times for dense inline math. Output beyond
  // this is cut off and rendered as a truncated preview.
  constexpr std::size_t kMaxMarkdownHtmlBytes = 16U * kMaxMarkupBytes;
  constexpr std::size_t kMaxTableRows = 150;
  constexpr std::size_t kMaxTableColumns = 20;
  constexpr std::size_t kMaxCellBytes = 512;
  constexpr std::size_t kMaxAssetBytes = 2U * 1024U * 1024U;
  constexpr std::size_t kMaxAssets = 12;
  // Every list item is a block of its own.
  constexpr std::size_t kMaxBlocks = 1000;
  // Between a heading and what follows it: an empty line half the height of a text line.
  constexpr std::string_view kHalfLine = "<span size=\"50%\">\n</span>";
  // A text label shows at most 500 lines, wrapped lines included. Long code is laid out over several labels, each
  // ending after this many lines or bytes of markup; a longer line is split into pieces of at most kMaxPieceBytes.
  constexpr std::size_t kMaxLabelLines = 120;
  constexpr std::size_t kMaxLabelBytes = 4096;
  constexpr std::size_t kMaxPieceBytes = 1024;

  std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == text.npos ? std::string_view{} : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
  }

  std::string_view utf8Prefix(std::string_view text, std::size_t length) {
    if (length >= text.size()) {
      return text;
    }
    while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0U) == 0x80U) {
      --length;
    }
    return text.substr(0, length);
  }

  std::string escape(std::string_view text) {
    if (text.empty()) {
      return {};
    }
    const luciole::GString escaped(g_markup_escape_text(text.data(), static_cast<gssize>(text.size())));
    return escaped.get();
  }

  struct MarkdownHtml {
    std::string html;
    bool truncated = false;
  };

  MarkdownHtml markdownHtml(std::string_view source, GCancellable* cancel) {
    const luciole::GString sandbox(g_find_program_in_path("bwrap"));
    const luciole::GString program(g_find_program_in_path("pandoc"));
    const Fd input(::memfd_create("luciole-markdown", MFD_CLOEXEC));
    const Fd output(::memfd_create("luciole-html", MFD_CLOEXEC));
    if (!sandbox
        || !program
        || !input.valid()
        || !output.valid()
        || ::pwrite(input.get(), source.data(), source.size(), 0) != static_cast<ssize_t>(source.size())) {
      return {};
    }
    const std::string path = "/input/preview.md";
    std::vector<std::string> command{
        program.get(),    "--sandbox", "--from=gfm-yaml_metadata_block+tex_math_dollars+tex_math_gfm",
        "--to=html5",     "--mathml",  "--wrap=none",
        "--no-highlight", path
    };
    const auto converted = runProviderProcess(
        sandboxProviderCommand(sandbox.get(), command, {}, {"--ro-bind-data", "3", path}), input.get(), cancel,
        kMaxMarkdownHtmlBytes, 1, output.get(), std::chrono::seconds(4)
    );
    struct stat result{};
    if (g_cancellable_is_cancelled(cancel)
        || ::fstat(output.get(), &result) < 0
        || result.st_size <= 0
        || result.st_size > static_cast<off_t>(kMaxMarkdownHtmlBytes)) {
      return {};
    }
    // The file size limit stops pandoc once its output fills the cap; that prefix still renders, as a truncated view.
    const bool full = static_cast<std::size_t>(result.st_size) == kMaxMarkdownHtmlBytes;
    if (!converted && !full) {
      return {};
    }
    std::string html(static_cast<std::size_t>(result.st_size), '\0');
    if (::pread(output.get(), html.data(), html.size(), 0) != result.st_size) {
      return {};
    }
    if (full) {
      const char* end = nullptr;
      (void)g_utf8_validate(html.data(), static_cast<gssize>(html.size()), &end);
      html.resize(static_cast<std::size_t>(end - html.data()));
    }
    return {std::move(html), full};
  }

  std::string_view takeLine(std::string_view& text) {
    const auto end = text.find('\n');
    const auto line = text.substr(0, end);
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
    return line;
  }

  // Recognize the scalar and list forms used by documentation front matter. Preserve ordinary horizontal rules.
  PreviewTable frontMatter(std::string_view& input) {
    auto rest = input;
    if (trim(takeLine(rest)) != "---") {
      return {};
    }
    PreviewTable table;
    for (std::size_t i = 0; !rest.empty() && i < 100; ++i) {
      const auto line = takeLine(rest);
      auto value = trim(line);
      if (value == "---" || value == "...") {
        if (!table.rows.empty()) {
          input = rest;
        }
        return table;
      }
      if (value.empty() || value.starts_with('#')) {
        continue;
      }
      if (!table.rows.empty() && (line.starts_with(' ') || line.starts_with('\t') || value.starts_with("- "))) {
        auto& cell = table.rows.back().back();
        if (cell.size() < kMaxCellBytes) {
          if (!cell.empty() && cell.size() + 2 < kMaxCellBytes) {
            cell += ", ";
          }
          cell += utf8Prefix(value.starts_with("- ") ? trim(value.substr(2)) : value, kMaxCellBytes - cell.size());
        }
        continue;
      }
      const auto colon = value.find(':');
      const auto key = trim(value.substr(0, colon));
      if (colon == value.npos
          || key.empty()
          || (!g_ascii_isalnum(key.front()) && key.front() != '_')
          || (value.size() > colon + 1 && !g_ascii_isspace(value[colon + 1]))) {
        return {};
      }
      value = trim(value.substr(colon + 1));
      if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.front() == value.back()) {
        value.remove_prefix(1);
        value.remove_suffix(1);
      }
      table.rows.push_back(
          {std::string(utf8Prefix(key, kMaxCellBytes)),
           value == "|" || value == ">" ? "" : std::string(utf8Prefix(value, kMaxCellBytes))}
      );
    }
    return {};
  }

  char delimiterFor(std::string_view input, PreviewSource format) {
    if (format == PreviewSource::Tsv) {
      return '\t';
    }
    constexpr std::array delimiters{',', ';', '\t', '|'};
    std::array<unsigned, delimiters.size()> hits{};
    bool quoted = false;
    for (char ch : input) {
      if (ch == '"') {
        quoted = !quoted;
      } else if (!quoted) {
        if (ch == '\r' || ch == '\n') {
          break;
        }
        if (const auto* const found = std::ranges::find(delimiters, ch); found != delimiters.end()) {
          ++hits[static_cast<std::size_t>(found - delimiters.begin())];
        }
      }
    }
    return delimiters[static_cast<std::size_t>(std::ranges::max_element(hits) - hits.begin())];
  }

  StructuredPreview delimited(std::string_view input, PreviewSource format, bool truncated) {
    const auto delimiter = delimiterFor(input, format);
    PreviewTable table;
    std::vector<std::string> row;
    std::string cell;
    bool clipped = false;
    const auto pushCell = [&] {
      if (row.size() < kMaxTableColumns) {
        const auto excerpt = utf8Prefix(cell, kMaxCellBytes);
        clipped |= excerpt.size() != cell.size();
        row.emplace_back(excerpt);
      } else {
        clipped = true;
      }
      cell.clear();
    };
    const auto pushRow = [&] {
      pushCell();
      table.rows.push_back(std::move(row));
      row.clear();
    };
    bool quoted = false;
    std::size_t i = 0;
    for (; i < input.size() && table.rows.size() < kMaxTableRows; ++i) {
      const char ch = input[i];
      if (quoted && ch == '"') {
        if (i + 1 < input.size() && input[i + 1] == '"') {
          cell += '"';
          ++i;
        } else {
          quoted = false;
        }
      } else if (!quoted && ch == delimiter) {
        pushCell();
      } else if (!quoted && (ch == '\r' || ch == '\n')) {
        pushRow();
        if (ch == '\r' && i + 1 < input.size() && input[i + 1] == '\n') {
          ++i;
        }
      } else if (!quoted && cell.empty() && ch == '"') {
        quoted = true;
      } else {
        cell += ch;
      }
    }
    if (!truncated && !quoted && i == input.size() && (!row.empty() || !cell.empty())) {
      pushRow();
    }
    StructuredPreview result;
    result.truncated = truncated || i < input.size() || quoted || clipped;
    if (!table.rows.empty()) {
      result.blocks.emplace_back(std::move(table));
    }
    return result;
  }

  StructuredPreview prettyJson(std::string_view source, bool truncated) {
    if (truncated) {
      return {};
    }
    using Json = nlohmann::ordered_json;
    bool tooDeep = false;
    const auto parsed = Json::parse(
        source,
        [&](int nesting, Json::parse_event_t, Json&) {
          tooDeep |= nesting > 48;
          return !tooDeep;
        },
        false
    );
    if (parsed.is_discarded() || tooDeep) {
      return {};
    }
    const auto formatted = parsed.dump(2);
    StructuredPreview result;
    result.monospace = true;
    // Keep each native text layout small while making complete short documents copyable.
    std::string_view remaining = formatted;
    std::string chunk;
    while (!remaining.empty() && result.blocks.size() < 16) {
      const auto line = takeLine(remaining);
      chunk += escape(utf8Prefix(line, 4096));
      result.truncated |= line.size() > 4096;
      if (!remaining.empty()) {
        chunk += '\n';
      }
      if (chunk.size() >= 3200 || remaining.empty()) {
        result.blocks.emplace_back(std::move(chunk));
        chunk.clear();
      }
    }
    result.truncated |= !remaining.empty();
    return result;
  }

  std::string_view nodeName(const xmlNode* node) {
    return node && node->name ? reinterpret_cast<const char*>(node->name) : "";
  }

  struct XmlFree {
    void operator()(xmlChar* value) const { xmlFree(value); }
  };
  using XmlString = std::unique_ptr<xmlChar, XmlFree>;
  std::string attribute(xmlNode* node, const char* name) {
    const XmlString text(xmlGetProp(node, BAD_CAST name));
    return text ? reinterpret_cast<const char*>(text.get()) : "";
  }

  bool ignored(std::string_view tag) {
    constexpr std::array discarded{
        "head"sv,   "script"sv, "style"sv,  "link"sv,  "noscript"sv, "template"sv,   "iframe"sv,         "frame"sv,
        "object"sv, "embed"sv,  "canvas"sv, "audio"sv, "video"sv,    "annotation"sv, "annotation-xml"sv,
    };
    return std::ranges::contains(discarded, tag);
  }

  void collectText(std::string& out, const xmlNode* node, unsigned depth = 0) {
    if (depth > 48 || node == nullptr || out.size() >= kMaxMarkupBytes || ignored(nodeName(node))) {
      return;
    }
    if (node->type == XML_TEXT_NODE && node->content) {
      out += reinterpret_cast<const char*>(node->content);
      return;
    }
    if (nodeName(node) == "br") {
      out += '\n';
    }
    for (const auto* child = node->children; child; child = child->next) {
      collectText(out, child, depth + 1);
    }
  }

  std::vector<std::uint8_t> relativeImage(int folder, std::string_view uri) {
    uri = uri.substr(0, uri.find_first_of("?#"));
    if (folder < 0 || uri.empty() || uri.size() > 4096 || uri.front() == '/' || uri.contains(':')) {
      return {};
    }
    const luciole::GString path(g_uri_unescape_segment(uri.data(), uri.data() + uri.size(), nullptr));
    if (!path || path.get()[0] == '/') {
      return {};
    }
    const struct open_how how{
        .flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK,
        .mode = 0,
        .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV,
    };
    const Fd fd(static_cast<int>(::syscall(SYS_openat2, folder, path.get(), &how, sizeof(how))));
    struct stat info{};
    if (!fd.valid()
        || ::fstat(fd.get(), &info) != 0
        || !S_ISREG(info.st_mode)
        || info.st_size <= 0
        || info.st_size > static_cast<off_t>(kMaxAssetBytes)) {
      return {};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(info.st_size));
    return ::pread(fd.get(), bytes.data(), bytes.size(), 0) == info.st_size ? std::move(bytes)
                                                                            : std::vector<std::uint8_t>{};
  }

  std::vector<std::uint8_t> embeddedImage(std::string_view uri) {
    const auto comma = uri.find(',');
    if (!uri.starts_with("data:image/")
        || comma == uri.npos
        || !uri.substr(0, comma).ends_with(";base64")
        || uri.size() - comma > kMaxAssetBytes * 4 / 3) {
      return {};
    }
    gsize size = 0;
    const std::string base64(uri.substr(comma + 1));
    const std::unique_ptr<guchar, decltype(&g_free)> bytes(g_base64_decode(base64.c_str(), &size), &g_free);
    return size ? std::vector<std::uint8_t>(bytes.get(), bytes.get() + size) : std::vector<std::uint8_t>{};
  }

  std::optional<LoadedImageFile> imagePixels(std::span<const std::uint8_t> bytes, GCancellable* cancel) {
    if (bytes.empty() || g_cancellable_is_cancelled(cancel)) {
      return std::nullopt;
    }
    const Fd input(::memfd_create("luciole-preview-illustration", MFD_CLOEXEC));
    if (!input.valid() || ::pwrite(input.get(), bytes.data(), bytes.size(), 0) != static_cast<ssize_t>(bytes.size())) {
      return std::nullopt;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const luciole::GString guessed(g_content_type_guess(nullptr, bytes.data(), bytes.size(), nullptr));
    const std::string mime = trim(text).starts_with('<') || text.starts_with("\xEF\xBB\xBF") ? "image/svg+xml"
        : guessed                                                                            ? guessed.get()
                                                                                             : "";
    if (!mime.starts_with("image/")) {
      return std::nullopt;
    }
    ThumbnailOptions options;
    options.maxFileMiB = static_cast<int>(kMaxAssetBytes / (1024U * 1024U));
    auto pixels = renderThumbnailProvider(input.get(), mime, 768, options, cancel);
    return pixels ? std::optional(std::move(*pixels)) : std::nullopt;
  }

  void restoreSvgNames(xmlNode* node, unsigned depth = 0) {
    if (node->type != XML_ELEMENT_NODE || depth > 48) {
      return;
    }
    constexpr std::pair<std::string_view, const char*> names[]{
        {"viewbox", "viewBox"},
        {"preserveaspectratio", "preserveAspectRatio"},
        {"lineargradient", "linearGradient"},
        {"radialgradient", "radialGradient"},
        {"clippath", "clipPath"},
        {"gradientunits", "gradientUnits"},
        {"gradienttransform", "gradientTransform"},
        {"patternunits", "patternUnits"},
        {"patterntransform", "patternTransform"},
        {"markerwidth", "markerWidth"},
        {"markerheight", "markerHeight"},
        {"refx", "refX"},
        {"refy", "refY"}
    };
    const auto restore = [&](auto* item) {
      const auto name = std::string_view(reinterpret_cast<const char*>(item->name));
      for (const auto& [lower, actual] : names) {
        if (name == lower) {
          xmlNodeSetName(reinterpret_cast<xmlNode*>(item), BAD_CAST actual);
          break;
        }
      }
    };
    restore(node);
    for (auto* attr = node->properties; attr; attr = attr->next) {
      restore(attr);
    }
    for (auto* child = node->children; child; child = child->next) {
      restoreSvgNames(child, depth + 1);
    }
  }

  std::string inlineSvg(xmlNode* node) {
    restoreSvgNames(node);
    if (!xmlHasProp(node, BAD_CAST "xmlns")) {
      xmlSetProp(node, BAD_CAST "xmlns", BAD_CAST "http://www.w3.org/2000/svg");
    }
    const std::unique_ptr<xmlBuffer, decltype(&xmlBufferFree)> buffer(xmlBufferCreate(), &xmlBufferFree);
    if (!buffer
        || xmlNodeDump(buffer.get(), node->doc, node, 0, 0) < 0
        || static_cast<std::size_t>(xmlBufferLength(buffer.get())) > kMaxAssetBytes) {
      return {};
    }
    return reinterpret_cast<const char*>(xmlBufferContent(buffer.get()));
  }

  std::string_view inlineStyle(std::string_view tag) {
    if (tag == "b" || tag == "strong") {
      return "b";
    }
    if (tag == "i" || tag == "em" || tag == "mi" || tag == "cite") {
      return "i";
    }
    if (tag == "code" || tag == "kbd" || tag == "samp" || tag == "tt" || tag == "pre") {
      return "tt";
    }
    if (tag == "s" || tag == "del" || tag == "strike") {
      return "s";
    }
    if (tag == "u" || tag == "a") {
      return "u";
    }
    if (tag == "sub" || tag == "sup" || tag == "small") {
      return tag;
    }
    if (tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6') {
      // Bold, at the sizes Edit formatted draws headings.
      static constexpr std::array<std::string_view, 6> kHeadings{
          R"(span weight="bold" size="175%")", R"(span weight="bold" size="150%")", R"(span weight="bold" size="130%")",
          R"(span weight="bold" size="115%")", R"(span weight="bold" size="105%")", "b"
      };
      return kHeadings[static_cast<std::size_t>(tag[1] - '1')];
    }
    if (tag == "th" || tag == "dt") {
      return "b";
    }
    return {};
  }

  class HtmlPreview {
  public:
    HtmlPreview(StructuredPreview& preview, const std::string& nativePath, GCancellable* cancel)
        : m_result(preview),
          m_directory(
              ::open(std::filesystem::path(nativePath).parent_path().c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC)
          ),
          m_cancel(cancel) {}

    void render(std::string_view html) {
      if (html.empty()) {
        return;
      }
      // Parse inert HTML. Only text and explicitly supported tags are translated into Pango markup.
      const std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> document(
          htmlReadMemory(
              html.data(), static_cast<int>(html.size()), nullptr, "UTF-8",
              HTML_PARSE_NONET | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING
          ),
          &xmlFreeDoc
      );
      if (document) {
        walk(xmlDocGetRootElement(document.get()), 0);
        flush();
      }
    }

  private:
    void flush() {
      if (m_markup.ends_with(kHalfLine)) {
        m_markup.resize(m_markup.size() - kHalfLine.size());
      }
      if (!trim(m_markup).empty()) {
        while (!m_markup.empty() && g_ascii_isspace(m_markup.back())) {
          m_markup.pop_back();
        }
        m_total += m_markup.size();
        if (m_within.empty()) {
          m_result.blocks.emplace_back(std::move(m_markup));
        } else {
          std::string within;
          for (const auto& container : m_within) {
            within += container.list ? 'l' : 'q';
          }
          m_result.blocks.emplace_back(
              PreviewItem{
                  .markup = std::move(m_markup),
                  .marker = std::exchange(m_item.marker, {}),
                  .within = std::move(within),
                  .tight = std::exchange(m_item.tight, false)
              }
          );
        }
        m_markup.clear();
      }
      m_lines = 0;
    }

    // A list's items, each a block that hangs its marker: a bullet by how many lists enclose it, as Edit formatted
    // draws them, a number, or a task's box.
    void list(xmlNode* node, bool ordered, unsigned depth) {
      flush();
      std::int64_t number = 1;
      if (const auto start = attribute(node, "start"); ordered && !start.empty()) {
        int value = 1;
        std::from_chars(start.data(), start.data() + start.size(), value);
        number = value;
      }
      // pandoc puts the items of a loose list, one with blank lines between its items, in paragraphs.
      bool tight = true;
      for (auto* item = xmlFirstElementChild(node); item; item = xmlNextElementSibling(item)) {
        for (auto* child = xmlFirstElementChild(item); child && tight; child = xmlNextElementSibling(child)) {
          tight = nodeName(child) != "p";
        }
      }
      static constexpr std::array<std::string_view, 3> kBullets{"•", "◦", "▪"};
      const auto lists = std::ranges::count_if(m_within, &Container::list);
      const auto bullet = kBullets[static_cast<std::size_t>(lists) % kBullets.size()];
      // A list's first item follows the paragraph it is in as closely as that paragraph's list holds its items.
      bool close = !m_within.empty() && m_within.back().list && m_within.back().tight;
      m_within.push_back({.list = true, .tight = tight});
      for (auto* child = node->children; child; child = child->next) {
        if (nodeName(child) != "li") {
          walk(child, depth + 1);
          continue;
        }
        flush();
        const auto box = taskBox(child);
        m_item = {
            .marker = box ? std::string(*box ? "☑" : "☐")
                : ordered ? std::to_string(number++) + "."
                          : std::string(bullet),
            .tight = close,
        };
        m_skipBox = box.has_value();
        close = tight;
        children(child, depth + 1);
        flush();
        if (!m_item.marker.empty()) {
          // An empty item still shows its marker.
          m_markup = " ";
          flush();
        }
        m_skipBox = false;
      }
      m_within.pop_back();
      m_item = {};
    }

    // A quote's blocks, each beside the quote's bar.
    void quote(xmlNode* node, unsigned depth) {
      flush();
      m_within.push_back({.list = false, .tight = false});
      children(node, depth);
      flush();
      m_within.pop_back();
    }

    // Whether the next text starts a line.
    bool lineStart() const { return m_markup.empty() || m_markup.back() == '\n' || m_markup.ends_with(kHalfLine); }

    // A task item's box: an input checkbox first in the item, alone or in the label or paragraph pandoc puts it in.
    static std::optional<bool> taskBox(xmlNode* item) {
      auto* first = xmlFirstElementChild(item);
      if (first && (nodeName(first) == "label" || nodeName(first) == "p")) {
        first = xmlFirstElementChild(first);
      }
      if (first == nullptr || nodeName(first) != "input" || attribute(first, "type") != "checkbox") {
        return std::nullopt;
      }
      return xmlHasProp(first, BAD_CAST "checked") != nullptr;
    }

    void openTag(std::string_view tag) {
      m_markup += '<';
      m_markup += tag;
      m_markup += '>';
      m_open.push_back(tag);
    }

    void closeTag() {
      m_markup += "</";
      m_markup += m_open.back().substr(0, m_open.back().find(' '));
      m_markup += '>';
      m_open.pop_back();
    }

    // Ends the label inside a block: its open tags close here and reopen at the start of the next label.
    bool splitLabel() {
      if (m_result.blocks.size() >= kMaxBlocks) {
        m_result.truncated = true;
        return false;
      }
      if (m_markup.ends_with('\n')) {
        m_markup.pop_back();
      }
      const auto open = m_open;
      while (!m_open.empty()) {
        closeTag();
      }
      flush();
      for (const auto tag : open) {
        openTag(tag);
      }
      return true;
    }

    void appendPreformatted(std::string_view text) {
      while (!text.empty()) {
        if (m_total + m_markup.size() >= kMaxMarkupBytes) {
          m_result.truncated = true;
          return;
        }
        if ((m_lines >= kMaxLabelLines || m_markup.size() >= kMaxLabelBytes) && !splitLabel()) {
          return;
        }
        const auto end = text.find('\n');
        const auto piece = utf8Prefix(text.substr(0, end == text.npos ? end : end + 1), kMaxPieceBytes);
        m_markup += escape(piece);
        m_lines += piece.ends_with('\n') ? 1 : 0;
        text.remove_prefix(piece.size());
      }
    }

    void newline() {
      while (!m_markup.empty() && m_markup.back() == ' ') {
        m_markup.pop_back();
      }
      if (!lineStart()) {
        m_markup += '\n';
      }
    }

    void appendText(std::string_view text) {
      if (m_preformatted) {
        appendPreformatted(text);
        return;
      }
      for (std::size_t i = 0; i < text.size();) {
        if (g_ascii_isspace(text[i])) {
          if (!lineStart() && m_markup.back() != ' ') {
            m_markup += ' ';
          }
          ++i;
        } else {
          std::size_t end = i + 1;
          while (end < text.size() && !g_ascii_isspace(text[end])) {
            ++end;
          }
          m_markup += escape(text.substr(i, end - i));
          i = end;
        }
      }
    }

    void children(xmlNode* node, unsigned depth) {
      const bool ordered = nodeName(node) == "ol";
      std::int64_t index = 1;
      if (ordered) {
        const auto start = attribute(node, "start");
        if (!start.empty()) {
          int value = 1;
          std::from_chars(start.data(), start.data() + start.size(), value);
          index = value;
        }
      }
      for (auto* child = node->children; child; child = child->next) {
        if (nodeName(child) == "li" && ordered) {
          walk(child, depth + 1, index++);
        } else {
          walk(child, depth + 1);
        }
      }
    }

    void illustration(std::span<const std::uint8_t> bytes, std::string_view alt) {
      if (m_assets < kMaxAssets) {
        ++m_assets;
        if (auto pixels = imagePixels(bytes, m_cancel)) {
          if (m_styles == 0) {
            flush();
            m_result.blocks.emplace_back(std::make_shared<const LoadedImageFile>(std::move(*pixels)));
            return;
          }
        }
      } else {
        m_result.truncated = true;
      }
      if (!alt.empty()) {
        m_markup += "<i>" + escape(alt) + "</i>";
      }
    }

    void table(xmlNode* node, PreviewTable& tableData, unsigned depth) {
      if (depth > 48 || tableData.rows.size() >= kMaxTableRows) {
        m_result.truncated = true;
        return;
      }
      for (auto* child = node->children; child; child = child->next) {
        const auto tag = nodeName(child);
        if (tag == "tbody" || tag == "thead" || tag == "tfoot") {
          table(child, tableData, depth + 1);
        } else if (tag == "tr") {
          if (tableData.rows.size() >= kMaxTableRows) {
            m_result.truncated = true;
            return;
          }
          auto& row = tableData.rows.emplace_back();
          for (auto* cell = child->children; cell; cell = cell->next) {
            if (nodeName(cell) != "td" && nodeName(cell) != "th") {
              continue;
            }
            if (row.size() >= kMaxTableColumns) {
              m_result.truncated = true;
              break;
            }
            std::string content;
            collectText(content, cell);
            const auto trimmed = trim(content);
            m_result.truncated |= trimmed.size() > kMaxCellBytes;
            row.emplace_back(utf8Prefix(trimmed, kMaxCellBytes));
          }
          if (row.empty()) {
            tableData.rows.pop_back();
          }
        }
      }
    }

    void math(xmlNode* node, std::string_view tag, unsigned depth) {
      auto* first = xmlFirstElementChild(node);
      auto* second = first ? xmlNextElementSibling(first) : nullptr;
      auto* third = second ? xmlNextElementSibling(second) : nullptr;
      if (tag == "mfrac" && second) {
        m_markup += '(';
        walk(first, depth + 1);
        m_markup += ")⁄(";
        walk(second, depth + 1);
        m_markup += ')';
      } else if (tag == "msqrt" || tag == "mroot") {
        if (tag == "mroot" && second) {
          openTag("sup");
          walk(second, depth + 1);
          closeTag();
        }
        m_markup += "√(";
        if (tag == "mroot") {
          walk(first, depth + 1);
        } else {
          children(node, depth);
        }
        m_markup += ')';
      } else if (second) {
        walk(first, depth + 1);
        const bool lower = tag != "msup" && tag != "mover";
        openTag(lower ? "sub" : "sup");
        walk(second, depth + 1);
        closeTag();
        if (third) {
          openTag("sup");
          walk(third, depth + 1);
          closeTag();
        }
      } else {
        children(node, depth);
      }
    }

    void walk(xmlNode* node, unsigned depth, std::optional<std::int64_t> listNumber = std::nullopt) {
      if (node == nullptr || g_cancellable_is_cancelled(m_cancel)) {
        return;
      }
      if (depth > 48 || m_total + m_markup.size() >= kMaxMarkupBytes || m_result.blocks.size() >= kMaxBlocks) {
        m_result.truncated = true;
        return;
      }
      if (node->type == XML_TEXT_NODE && node->content) {
        appendText(reinterpret_cast<const char*>(node->content));
        return;
      }
      const auto tag = nodeName(node);
      if (node->type != XML_ELEMENT_NODE || ignored(tag)) {
        return;
      }
      if (tag == "img" && m_styles == 0) {
        const auto uri = attribute(node, "src");
        const auto alt = attribute(node, "alt");
        const auto bytes = m_assets >= kMaxAssets ? std::vector<std::uint8_t>{}
            : uri.starts_with("data:")            ? embeddedImage(uri)
                                                  : relativeImage(m_directory.get(), uri);
        illustration(bytes, alt);
        return;
      }
      if (tag == "svg" && m_styles == 0) {
        const auto svg = inlineSvg(node);
        illustration({reinterpret_cast<const std::uint8_t*>(svg.data()), svg.size()}, {});
        return;
      }
      if (tag == "pre"
          && m_styles == 0
          && (attribute(node, "class") == "svg"
              || (xmlFirstElementChild(node) && attribute(xmlFirstElementChild(node), "class") == "language-svg"))) {
        std::string svg;
        collectText(svg, node);
        illustration({reinterpret_cast<const std::uint8_t*>(svg.data()), svg.size()}, svg);
        return;
      }
      if (tag == "table" && m_styles == 0) {
        flush();
        PreviewTable rows;
        table(node, rows, depth);
        if (!rows.rows.empty()) {
          m_result.blocks.emplace_back(std::move(rows));
        }
        return;
      }
      if (tag == "img") {
        appendText(attribute(node, "alt"));
        return;
      }
      if (inlineStyle(tag) == "u" && attribute(node, "class") == "footnote-back") {
        return;
      }
      if (tag == "br" || tag == "hr") {
        newline();
        if (tag == "hr") {
          m_markup += "────────\n";
        }
        return;
      }
      if ((tag == "ul" || tag == "ol") && m_styles == 0) {
        list(node, tag == "ol", depth);
        return;
      }
      if (tag == "blockquote" && m_styles == 0) {
        quote(node, depth);
        return;
      }
      if (tag == "input") {
        if (std::exchange(m_skipBox, false)) {
          return;
        }
        if (attribute(node, "type") == "checkbox") {
          m_markup += xmlHasProp(node, BAD_CAST "checked") ? "☑ " : "☐ ";
        }
        return;
      }
      if (tag == "div" && attribute(node, "class") == "title") {
        std::string title;
        collectText(title, node);
        newline();
        m_markup += "<b>" + escape(trim(title)) + "</b>\n";
        return;
      }
      constexpr std::array mathTags{"mfrac"sv, "msup"sv,   "msub"sv,  "msubsup"sv,   "msqrt"sv,
                                    "mroot"sv, "munder"sv, "mover"sv, "munderover"sv};
      if (std::ranges::contains(mathTags, tag)) {
        math(node, tag, depth);
        return;
      }
      const bool heading = tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
      const bool block = heading
          || tag == "p"
          || tag == "div"
          || tag == "section"
          || tag == "li"
          || tag == "pre"
          || tag == "blockquote"
          || tag == "figcaption"
          || tag == "dd"
          || tag == "dt";
      // In a list or quote every block is a block of the preview, so it can stand beside the item's marker or the
      // quote's bar.
      const bool apart = block && m_styles == 0 && !m_within.empty();
      if (apart) {
        flush();
      } else if (block) {
        newline();
        if (m_styles == 0 && m_markup.size() >= 2800) {
          flush();
        }
        // A heading starting a block after a list or quote keeps the room above it that a paragraph's blank line gives.
        if (heading && m_styles == 0 && m_markup.empty() && !m_result.blocks.empty()) {
          m_markup += kHalfLine;
        }
      }
      if (tag == "li") {
        m_markup += listNumber ? std::to_string(*listNumber) + ". " : "• ";
      }
      const auto style = inlineStyle(tag);
      if (!style.empty()) {
        ++m_styles;
        openTag(style);
      }
      const bool preformatted = m_preformatted;
      m_preformatted |= tag == "pre";
      children(node, depth);
      m_preformatted = preformatted;
      if (!style.empty()) {
        closeTag();
        --m_styles;
      }
      if (apart) {
        flush();
      } else if (block) {
        newline();
        if (m_styles == 0 && heading) {
          m_markup += kHalfLine;
        } else if (m_styles == 0 && (tag == "pre" || tag == "blockquote" || tag == "p")) {
          m_markup += '\n';
        }
      }
    }

    StructuredPreview& m_result;
    Fd m_directory;
    GCancellable* m_cancel;
    std::string m_markup;
    // Inline tags open at the end of m_markup, outermost first. Names point into the document or static strings.
    std::vector<std::string_view> m_open;
    // Preformatted lines in the current label.
    std::size_t m_lines = 0;
    std::size_t m_total = 0;
    std::size_t m_assets = 0;
    unsigned m_styles = 0;
    bool m_preformatted = false;
    // The lists and quotes the walk is in, outermost first; a list is tight without blank lines between its items.
    struct Container {
      bool list = true;
      bool tight = false;
    };
    std::vector<Container> m_within;
    // What the next block of the current item hangs: its marker, until its first block takes it.
    struct Item {
      std::string marker;
      bool tight = false;
    } m_item;
    // The current item is a task whose box is its marker, not an input in its text.
    bool m_skipBox = false;
  };
} // namespace

luciole::PreviewSource luciole::previewSource(std::string_view name, std::string_view mime) {
  using enum PreviewSource;
  const auto dot = name.rfind('.');
  std::string extension(dot == name.npos ? "" : name.substr(dot + 1));
  std::ranges::transform(extension, extension.begin(), [](char value) { return g_ascii_tolower(value); });
  if (extension == "md"
      || extension == "markdown"
      || extension == "mdown"
      || extension == "mkd"
      || mime == "text/markdown") {
    return Markdown;
  }
  if (extension == "svg" || mime == "image/svg+xml") {
    return Svg;
  }
  if (extension == "csv" || mime == "text/csv") {
    return Csv;
  }
  if (extension == "tsv" || mime == "text/tab-separated-values") {
    return Tsv;
  }
  if (extension == "json" || mime == "application/json") {
    return Json;
  }
  if (extension == "html"
      || extension == "htm"
      || extension == "xhtml"
      || extension == "shtml"
      || extension == "xht"
      || mime == "text/html"
      || mime == "application/xhtml+xml") {
    return Html;
  }
  return Plain;
}

luciole::StructuredPreview luciole::renderStructuredPreview(
    PreviewSource format, std::string_view input, const std::string& nativePath, bool truncated, GCancellable* cancel
) {
  switch (format) {
  case PreviewSource::Csv:
  case PreviewSource::Tsv:
    return delimited(input, format, truncated);
  case PreviewSource::Json:
    return prettyJson(input, truncated);
  case PreviewSource::Markdown:
  case PreviewSource::Html: {
    StructuredPreview result;
    result.truncated = truncated;
    if (format == PreviewSource::Markdown) {
      auto header = frontMatter(input);
      const auto html = markdownHtml(input, cancel);
      if (html.html.empty() && !trim(input).empty()) {
        return {};
      }
      result.truncated |= html.truncated;
      if (!header.rows.empty()) {
        result.blocks.emplace_back(std::move(header));
      }
      HtmlPreview(result, nativePath, cancel).render(html.html);
    } else {
      HtmlPreview(result, nativePath, cancel).render(input);
    }
    return result;
  }
  case PreviewSource::Plain:
  case PreviewSource::Svg:
    return {};
  }
  return {};
}

std::shared_ptr<const LoadedImageFile>
luciole::markdownImage(const std::string& nativePath, std::string_view uri, GCancellable* cancel) {
  std::vector<std::uint8_t> bytes;
  if (uri.starts_with("data:")) {
    bytes = embeddedImage(uri);
  } else {
    const Fd folder(::open(std::filesystem::path(nativePath).parent_path().c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC));
    bytes = relativeImage(folder.get(), uri);
  }
  auto pixels = imagePixels(bytes, cancel);
  return pixels ? std::make_shared<const LoadedImageFile>(std::move(*pixels)) : nullptr;
}

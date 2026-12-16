#include "core/log.h"
#include "fs/gio_interop.h"
#include "test_check.h"
#include "thumbnails/preview_service.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/browser/preview_layout.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <limits>
#include <pango/pango.h>
#include <print>
#include <stdexcept>
#include <sys/stat.h>
#include <thread>
#include <tuple>

namespace {
  void wait(auto predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!predicate()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        throw std::runtime_error("preview timed out");
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  luciole::DirectoryEntry entry(const std::filesystem::path& path, const std::string& mime = "text/plain") {
    luciole::DirectoryEntry result{
        .id = 1,
        .place = luciole::Location::fromPath(path.native()),
        .name = path.filename().native(),
        .size = std::nullopt,
        .modifiedSeconds = std::nullopt
    };
    result.id = 1;
    result.place = luciole::Location::fromPath(path.native());
    result.name = path.filename().native();
    result.setDisplayName(result.name);
    result.type = luciole::FileType::Regular;
    result.contentType = mime;
    struct stat stat{};
    if (::lstat(path.c_str(), &stat) == 0) {
      result.size = static_cast<std::uint64_t>(stat.st_size);
      result.modifiedSeconds = static_cast<std::uint64_t>(stat.st_mtim.tv_sec);
    }
    return result;
  }
  void write(const std::filesystem::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
  }
  void fullTextChecks(const std::filesystem::path& root) {
    luciole::ThumbnailService thumbnails;
    luciole::PreviewService preview(thumbnails);
    thumbnails.setChangedCallback([&] { preview.thumbnailsChanged(); });
    const auto finish = [&] { wait([&] { return !preview.busy(); }); };
    const auto& view = preview.snapshot();
    const auto inspect = [&](const char* name, const std::string& contents) {
      const auto path = root / name;
      write(path, contents);
      preview.show(entry(path), 512);
      finish();
      TEST_CHECK(view.truncated && !view.fullText);
      const auto excerpt = view.text;
      const auto rendered = view.rendered;
      preview.showTextPage(1);
      finish();
      TEST_CHECK(view.fullText && view.fullText->number == 1 && view.message.empty());
      const auto pages = view.fullText->count;
      std::string read = view.fullText->text;
      for (std::uint64_t page = 2; page <= pages; ++page) {
        preview.showTextPage(page);
        finish();
        TEST_CHECK(view.fullText && view.fullText->number == page && view.fullText->count == pages);
        read += view.fullText->text;
      }
      TEST_CHECK(read == contents);
      preview.showTextPage(pages + 1);
      TEST_CHECK(!preview.busy() && view.fullText->number == pages);
      preview.showTextPage(0);
      TEST_CHECK(!view.fullText && view.text == excerpt && view.rendered == rendered && view.message == "Truncated");
    };
    inspect("wide.txt", std::string(240, 'x') + "最後");
    inspect("tall.txt", std::string(200, '\n') + "last line");
    std::string rows;
    for (int i = 0; i < 120; ++i) {
      rows += std::string(80, 'q') + "\tend\n";
    }
    inspect("bytes.txt", rows);
    inspect("rows.csv", "first,second\n" + std::string(240, '\n') + "last,row\n");
    TEST_CHECK(view.rendered);

    // Cross boundaries inside a UTF-8 character, a CRLF pair and an ordinary line.
    constexpr std::size_t boundary = 128U * 1024U;
    std::string large(boundary - 1, 'a');
    large += "🌍";
    large.resize(2 * boundary - 1, 'b');
    large += "\r\n";
    large.resize(3 * boundary - 5, 'c');
    large += "\n日本語";
    large.resize(9 * boundary, 'd');
    large += "end";
    inspect("large.txt", large);
    preview.showTextPage(1);
    finish();
    TEST_CHECK(view.fullText && view.fullText->count > 1);
    preview.showTextPage(view.fullText->count);
    finish();
    TEST_CHECK(view.fullText->text.ends_with("end"));
    const auto last = view.fullText;
    write(root / "large.txt", "replaced");
    preview.showTextPage(1);
    finish();
    TEST_CHECK(view.fullText == last && view.message == "File changed" && !view.requestedTextPage);
    preview.showTextPage(1);
    preview.show(entry(root / "large.txt"), 512);
    finish();
    TEST_CHECK(!view.truncated && !view.fullText && !view.requestedTextPage && view.text == "replaced");
    preview.showTextPage(1);
    TEST_CHECK(!preview.busy() && !view.fullText);
  }
  void pdfNavigationChecks(const std::filesystem::path& root) {
    const luciole::GString renderer(g_find_program_in_path("pdftoppm"));
    const luciole::GString inspector(g_find_program_in_path("pdfinfo"));
    if (!renderer || !inspector) {
      return;
    }
    const auto path = root / "sample.pdf";
    std::string pdf = "%PDF-1.4\n";
    std::vector<std::size_t> offsets{0};
    const auto add = [&](std::string_view object) {
      offsets.push_back(pdf.size());
      pdf += std::format("{} 0 obj\n{}\nendobj\n", offsets.size() - 1, object);
    };
    add("<< /Type /Catalog /Pages 2 0 R >>");
    add("<< /Type /Pages /Kids [3 0 R 5 0 R 7 0 R] /Count 3 >>");
    constexpr std::array colors{"1 0 0", "0 1 0", "0 0 1"};
    for (std::size_t i = 0; i < colors.size(); ++i) {
      add(std::format("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 160 80] /Contents {} 0 R >>", 4 + i * 2));
      const auto drawing = std::format("{} rg 0 0 160 80 re f\n", colors[i]);
      add(std::format("<< /Length {} >>\nstream\n{}endstream", drawing.size(), drawing));
    }
    const auto xref = pdf.size();
    pdf += std::format("xref\n0 {}\n0000000000 65535 f \n", offsets.size());
    for (const auto offset : std::span(offsets).subspan(1)) {
      pdf += std::format("{:010} 00000 n \n", offset);
    }
    pdf += std::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n", offsets.size(), xref);
    write(path, pdf);

    const auto source = entry(path, "application/pdf");
    luciole::ThumbnailService thumbnails;
    luciole::PreviewService preview(thumbnails);
    thumbnails.setChangedCallback([&] { preview.thumbnailsChanged(); });
    const auto checkPage = [&](int number) {
      wait([&] { return !preview.busy(); });
      const auto& snapshot = preview.snapshot();
      TEST_CHECK(snapshot.documentPage == number && snapshot.documentPages == 3);
      TEST_CHECK(snapshot.status == luciole::PreviewStatus::Ready && snapshot.image && snapshot.image->pixels);
      const auto& rgba = snapshot.image->pixels->rgba;
      for (int channel = 0; channel < 3; ++channel) {
        TEST_CHECK(rgba[static_cast<std::size_t>(channel)] == (channel == number - 1 ? 255 : 0));
      }
      return snapshot.image;
    };
    preview.show(source, 128);
    const auto first = checkPage(1);
    preview.show(source, 128, first, 2);
    TEST_CHECK(preview.snapshot().image == nullptr);
    const auto second = checkPage(2);
    TEST_CHECK(first->revision != second->revision);
    preview.show(source, 128, first, 1);
    preview.show(source, 128, first, 3);
    const auto third = checkPage(3);
    TEST_CHECK(third->revision != second->revision);
    preview.show(source, luciole::kMaxPreviewImageSide, first, 3);
    TEST_CHECK(preview.snapshot().image == third);
    const auto enlarged = checkPage(3);
    TEST_CHECK(enlarged->pixels->width == luciole::kMaxPreviewImageSide);
    TEST_CHECK(enlarged->revision != third->revision);
    TEST_CHECK(thumbnails.prepared(source) == first);
    preview.clear();
  }
  void svgChecks(const std::filesystem::path& root) {
    const auto path = root / "preview.svg";
    write(
        path,
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 400 200'>"
        "<rect width='400' height='200' fill='#ff2244'/></svg>"
    );
    const auto source = entry(path, "image/svg+xml");
    luciole::ThumbnailService grid;
    luciole::PreviewService preview(grid);
    grid.setChangedCallback([&] { preview.thumbnailsChanged(); });
    const auto seed = grid.request(source, 128);
    wait([&] { return seed && seed->ready; });
    TEST_CHECK(seed->pixels && seed->pixels->width == 128);
    preview.show(source, 2048, seed);
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Ready && preview.snapshot().image == seed);
    wait([&] { return !preview.busy(); });
    TEST_CHECK(preview.snapshot().image && preview.snapshot().image->pixels);
    TEST_CHECK(preview.snapshot().source == luciole::PreviewSource::Svg);
    TEST_CHECK(preview.snapshot().text.starts_with("<svg "));
    const auto& image = *preview.snapshot().image->pixels;
    TEST_CHECK(image.width == 2048 && image.height == 1024);
    TEST_CHECK(image.rgba[0] == 255 && image.rgba[1] == 34 && image.rgba[2] == 68 && image.rgba[3] == 255);
    preview.show(source, luciole::kMaxPreviewImageSide, seed);
    wait([&] { return !preview.busy(); });
    TEST_CHECK(preview.snapshot().text.starts_with("<svg "));
    TEST_CHECK(preview.snapshot().image->pixels->width == luciole::kMaxPreviewImageSide);
    preview.clear();
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Empty);
  }
  void structuredPreviewChecks(const std::filesystem::path& root) {
    using namespace luciole;
    const auto docs = root / "documents";
    std::filesystem::create_directories(docs / "figures");
    write(
        docs / "figures/chart.svg",
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 8'>"
        "<rect width='16' height='8' fill='#ba2444'/></svg>"
    );
    std::filesystem::copy_file(docs / "figures/chart.svg", root / "private.svg");
    std::filesystem::create_symlink(root / "private.svg", docs / "linked.svg");
    ThumbnailService thumbnails;
    PreviewService preview(thumbnails);
    thumbnails.setChangedCallback([&] { preview.thumbnailsChanged(); });
    const auto inspect = [&](const char* name, const std::string& text,
                             PreviewSource format) -> const StructuredPreview& {
      const auto path = docs / name;
      write(path, text);
      preview.show(entry(path, "application/octet-stream"), 512);
      wait([&] { return !preview.busy(); });
      const auto& snapshot = preview.snapshot();
      TEST_CHECK(snapshot.status == PreviewStatus::Ready);
      if (snapshot.source != format || snapshot.text.empty() || !snapshot.rendered) {
        throw std::runtime_error(std::format("missing structured preview for {}", name));
      }
      return *snapshot.rendered;
    };
    const auto markup = [](const StructuredPreview& document) {
      std::string result;
      for (const auto& block : document.blocks) {
        if (const auto* text = std::get_if<std::string>(&block)) {
          result += *text;
        } else if (const auto* item = std::get_if<PreviewItem>(&block)) {
          result += item->markup;
        }
      }
      return result;
    };
    const auto imageCount = [](const StructuredPreview& document) {
      return std::ranges::count_if(document.blocks, [](const auto& block) {
        return std::holds_alternative<std::shared_ptr<const LoadedImageFile>>(block);
      });
    };

    const auto& html = inspect(
        "web.XHTML",
        "<!doctype html><html><head><style>Blocked CSS</style></head><body>"
        "<h1>Sample &amp; Heading</h1><p><em>Rendered</em> text</p>"
        "<script>Hidden code</script><iframe>Hidden frame</iframe>"
        "<img src='figures/chart.svg' alt='Artwork'>"
        "<img src='../private.svg' alt='Outside illustration'><img src='linked.svg' alt='Linked illustration'>"
        "<img src='https://example.invalid/test.svg' alt='Remote illustration'>"
        "<svg viewBox='0 0 20 10'><rect width='20' height='10' fill='#44aa25'/></svg>"
        "<table><tr><th>Label</th><th>Value</th></tr><tr><td>first</td><td>42</td></tr></table>"
        "</body></html>",
        PreviewSource::Html
    );
    const auto shown = markup(html);
    TEST_CHECK(shown.contains(R"(<span weight="bold" size="175%">Sample &amp; Heading</span>)"));
    TEST_CHECK(shown.contains("<i>Rendered</i>"));
    TEST_CHECK(shown.contains("Outside illustration") && shown.contains("Linked illustration"));
    TEST_CHECK(shown.contains("Remote illustration") && !shown.contains("Hidden") && !shown.contains("Blocked CSS"));
    TEST_CHECK(imageCount(html) == 2);
    TEST_CHECK(std::get<PreviewTable>(html.blocks.back()).rows[1][1] == "42");
    TEST_CHECK(preview.snapshot().text.contains("<script>Hidden code</script>"));

    // Lists and quotes draw as Edit formatted draws them. Each paragraph in them is an item of its own, so its bullet
    // or number hangs beside the paragraph's first line, never alone on a line above it as it once did; a nested list
    // takes the next bullet, a task its box, and a tight list's items stand close together.
    const auto items = [](const StructuredPreview& document) {
      std::vector<PreviewItem> result;
      for (const auto& block : document.blocks) {
        if (const auto* item = std::get_if<PreviewItem>(&block)) {
          GError* error = nullptr;
          TEST_CHECK(pango_parse_markup(item->markup.c_str(), -1, 0, nullptr, nullptr, nullptr, &error));
          g_clear_error(&error);
          result.push_back(*item);
        }
      }
      return result;
    };
    const auto is = [](const PreviewItem& item, std::string_view markup, std::string_view marker,
                       std::string_view within, bool tight) {
      return item.markup == markup && item.marker == marker && item.within == within && item.tight == tight;
    };
    const auto& lists = inspect(
        "lists.html",
        "<p>Two methods:</p><ol>"
        "<li><p><strong>Manual Design</strong>:</p><ul><li>Craft masks</li><li>Suitable for phase</li></ul></li>"
        "<li><p>Second <em>loose</em> item</p><p>Its second paragraph</p></li></ol>"
        "<ol start=\"7\"><li>seventh</li><li>eighth</li></ol>"
        "<ul class=\"task-list\"><li><label><input type=\"checkbox\" />open</label></li>"
        "<li><label><input type=\"checkbox\" checked=\"\" />done</label></li></ul>"
        "<blockquote><p>A <b>quoted</b> line</p></blockquote><h2>After</h2><p>Closing.</p>",
        PreviewSource::Html
    );
    const auto listItems = items(lists);
    TEST_CHECK(listItems.size() == 10);
    if (listItems.size() == 10) {
      TEST_CHECK(is(listItems[0], "<b>Manual Design</b>:", "1.", "l", false));
      TEST_CHECK(is(listItems[1], "Craft masks", "◦", "ll", false));
      TEST_CHECK(is(listItems[2], "Suitable for phase", "◦", "ll", true));
      TEST_CHECK(is(listItems[3], "Second <i>loose</i> item", "2.", "l", false));
      TEST_CHECK(is(listItems[4], "Its second paragraph", "", "l", false));
      TEST_CHECK(is(listItems[5], "seventh", "7.", "l", false) && is(listItems[6], "eighth", "8.", "l", true));
      TEST_CHECK(is(listItems[7], "open", "☐", "l", false) && is(listItems[8], "done", "☑", "l", true));
      TEST_CHECK(is(listItems[9], "A <b>quoted</b> line", "", "q", false));
    }
    // A heading after a quote keeps room above it, and the text before and after the lists stays plain blocks.
    TEST_CHECK(std::get<std::string>(lists.blocks.front()) == "Two methods:");
    TEST_CHECK(markup(lists).contains("<span size=\"50%\">\n</span><span weight=\"bold\" size=\"150%\">After</span>"));
    // Every item is a block, so a long list is shown whole.
    std::string longList = "<ul>";
    for (int i = 0; i < 400; ++i) {
      longList += std::format("<li>entry {}</li>", i);
    }
    const auto& many = inspect("many.html", longList + "</ul>", PreviewSource::Html);
    TEST_CHECK(!many.truncated && items(many).size() == 400 && items(many).back().markup == "entry 399");

    const auto& csv = inspect(
        "spreadsheet.csv", "Name;Notes\r\nalpha;\"one;two\"\r\nbeta;\"a \"\"quote\"\"\nand newline\"\r\n",
        PreviewSource::Csv
    );
    const auto& csvRows = std::get<PreviewTable>(csv.blocks.front()).rows;
    TEST_CHECK(csvRows.size() == 3 && csvRows[1][1] == "one;two");
    TEST_CHECK(csvRows[2][1] == "a \"quote\"\nand newline");
    const auto& tsv = inspect("spreadsheet.tsv", "Name\tNotes\nrow\tvalue\n", PreviewSource::Tsv);
    TEST_CHECK(std::get<PreviewTable>(tsv.blocks.front()).rows[1][1] == "value");
    TEST_CHECK(preview.snapshot().text.contains('\t'));
    const std::string jsonSource = "{\"z\":true,\"a\":\"<data>\"}\n";
    const auto& json = inspect("data.json", jsonSource, PreviewSource::Json);
    TEST_CHECK(json.monospace && markup(json).contains("\n  &quot;z&quot;: true,\n  &quot;a&quot;:"));
    TEST_CHECK(preview.snapshot().text == jsonSource);

    // A known format keeps its preview over a stray control byte, such as a DOS end-of-file mark or a form feed.
    const auto& dosCsv = inspect("dos.csv", "Name,Size\r\nalpha,1\r\n\x1A", PreviewSource::Csv);
    const auto& dosRows = std::get<PreviewTable>(dosCsv.blocks.front()).rows;
    TEST_CHECK(dosRows.size() == 2 && dosRows[1][1] == "1");
    const auto& paged = inspect("paged.html", "<p>First page</p>\f<p>Second page</p>\n", PreviewSource::Html);
    TEST_CHECK(markup(paged).contains("First page") && markup(paged).contains("Second page"));
    TEST_CHECK(!markup(paged).contains('\f') && !preview.snapshot().text.contains('\f'));

    // A long code block is laid out over several labels, each far below the 500 lines a label shows, without losing a
    // line. Tags open across a split close at its end and reopen in the next label.
    std::string code = "<!doctype html><html><body><pre><code>";
    for (int i = 0; i < 600; ++i) {
      code += std::format("{}row {} &lt;tag&gt;\n{}", i == 100 ? "<b>" : "", i, i == 140 ? "</b>" : "");
    }
    code += "</code></pre><p>After the listing</p></body></html>";
    const auto& listing = inspect("listing.html", code, PreviewSource::Html);
    TEST_CHECK(!listing.truncated);
    std::string listed;
    std::size_t labels = 0;
    for (const auto& block : listing.blocks) {
      if (const auto* text = std::get_if<std::string>(&block)) {
        ++labels;
        TEST_CHECK(std::ranges::count(*text, '\n') < 200);
        GError* error = nullptr;
        TEST_CHECK(pango_parse_markup(text->c_str(), -1, 0, nullptr, nullptr, nullptr, &error));
        g_clear_error(&error);
        listed += *text + "\n";
      }
    }
    TEST_CHECK(labels >= 5 && listed.contains("After the listing"));
    for (int i = 0; i < 600; ++i) {
      TEST_CHECK(listed.contains(std::format("row {} &lt;tag&gt;", i)));
    }
    TEST_CHECK(listed.contains("<tt><tt><b>row 120 "));

    const luciole::GString pandoc(g_find_program_in_path("pandoc"));
    const luciole::GString sandbox(g_find_program_in_path("bwrap"));
    if (pandoc && sandbox) {
      std::string markdown = "---\ntitle: Paper preview\ntags:\n  - draft\n---\n\n"
                             "# A native heading\n\n> [!TIP]\n> Alert body.\n\n"
                             "Formula $x^2 + \\frac{1}{2}$ and note.[^ref]\n\n[^ref]: A footnote.\n\n"
                             "![Chart](figures/chart.svg)\n\n";
      const std::string fence(3, '\x60');
      markdown += fence
          + "svg\n<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 8 8'>"
            "<rect width='8' height='8' fill='#ee0099'/></svg>\n"
          + fence
          + "\n";
      const auto& rendered = inspect("notes.MARKDOWN", markdown, PreviewSource::Markdown);
      TEST_CHECK(std::get<PreviewTable>(rendered.blocks.front()).rows.front()[1] == "Paper preview");
      const auto prose = markup(rendered);
      TEST_CHECK(
          prose.contains(R"(<span weight="bold" size="175%">A native heading</span>)") && prose.contains("<b>Tip")
      );

      TEST_CHECK(prose.contains("<sup>2</sup>") && prose.contains("⁄") && prose.contains("A footnote."));
      TEST_CHECK(imageCount(rendered) == 2);

      // The user's README: a loose numbered list whose items each hold a tight bulleted one. Each number stands on its
      // item's line, beside the bold text after it.
      const auto& readme = inspect(
          "README.md",
          "# Beamshapy\n\nTwo methods:\n\n1. **Manual Design**:\n   - Craft masks\n   - Suitable for phase\n\n"
          "2. **Gerchberg and Saxton Algorithm**:\n   - Design masks\n\n## Examples\n\n- `one.py`: first\n",
          PreviewSource::Markdown
      );
      const auto readmeItems = items(readme);
      TEST_CHECK(readmeItems.size() == 6);
      if (readmeItems.size() == 6) {
        TEST_CHECK(is(readmeItems[0], "<b>Manual Design</b>:", "1.", "l", false));
        TEST_CHECK(is(readmeItems[1], "Craft masks", "◦", "ll", false));
        TEST_CHECK(is(readmeItems[2], "Suitable for phase", "◦", "ll", true));
        TEST_CHECK(is(readmeItems[3], "<b>Gerchberg and Saxton Algorithm</b>:", "2.", "l", false));
        TEST_CHECK(is(readmeItems[5], "<tt>one.py</tt>: first", "•", "l", false));
      }
      TEST_CHECK(markup(readme).contains(R"(<span weight="bold" size="150%">Examples</span>)"));

      // pandoc's MathML is several times the size of the Markdown: a math-heavy note still renders in full...
      std::string formulas;
      for (int i = 0; i < 1200; ++i) {
        formulas += std::format("Term {}: $x_i^2 + \\frac{{a}}{{b}}$ text.\n\n", i);
      }
      const auto& math = inspect("formulas.md", formulas, PreviewSource::Markdown);
      TEST_CHECK(!math.truncated && markup(math).contains("Term 1199:") && markup(math).contains("<sup>2</sup>"));
      // ...and output past the cap renders as far as it goes, marked as truncated.
      std::string dense;
      for (int i = 0; i < 27000; ++i) {
        dense += "$x$ ";
      }
      const auto& clipped = inspect("dense.md", dense, PreviewSource::Markdown);
      TEST_CHECK(clipped.truncated && markup(clipped).contains("<i>x</i>"));
    }
    preview.clear();
  }
  void inheritedTextChecks(const std::filesystem::path& root) {
    luciole::ThumbnailService thumbnails;
    luciole::PreviewService preview(thumbnails);
    thumbnails.setChangedCallback([&] { preview.thumbnailsChanged(); });
    for (const auto& [name, mime, text] :
         {std::tuple{"record.yaml", "application/yaml", "message: hello\n"},
          std::tuple{"record.yml", "application/x-yaml", "message: hello again\n"},
          std::tuple{
              "launcher.desktop", "application/x-desktop",
              "[Desktop Entry]\nType=Application\nName=Mail App\nExec=false\n"
          },
          std::tuple{"data.json", "application/json", "{\"message\": \"hello\"}\n"},
          std::tuple{"flake.nix", "application/x-nix", "{ description = \"Example\"; }\n"},
          std::tuple{"drawing.dxf", "image/vnd.dxf", "0\nSECTION\n0\nENDSEC\n0\nEOF\n"},
          std::tuple{"file.unfamiliar", "application/octet-stream", "Readable café\n"}}) {
      const auto path = root / name;
      write(path, text);
      preview.show(entry(path, mime), 512);
      wait([&] { return !preview.busy(); });
      TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Ready);
      TEST_CHECK(preview.snapshot().text == text);
      TEST_CHECK(!preview.snapshot().image);
    }
    const auto path = root / "binary.yaml";
    write(path, std::string("binary\0text", 11));
    preview.show(entry(path, "application/yaml"), 512);
    wait([&] { return !preview.busy(); });
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Unavailable && preview.snapshot().text.empty());
    const auto binary = root / "file.dat";
    write(binary, "bytes\x01payload");
    preview.show(entry(binary, "application/octet-stream"), 512);
    wait([&] { return !preview.busy(); });
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Unavailable && preview.snapshot().text.empty());
    preview.clear();
  }
  void folderTotalsChecks(const std::filesystem::path& root) {
    luciole::ThumbnailService thumbnails;
    luciole::PreviewService preview(thumbnails);
    const auto folder = [](const std::filesystem::path& path) {
      auto result = entry(path, "inode/directory");
      result.type = luciole::FileType::Directory;
      return result;
    };
    const auto tree = root / "totals-tree";
    std::filesystem::create_directories(tree / "nested");
    write(tree / "one.txt", "abc");
    write(tree / "nested" / "two.txt", "de");
    preview.show(folder(tree), 512);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Running);
    wait([&] { return preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Complete; });
    TEST_CHECK(
        preview.snapshot().totals.files == 2
        && preview.snapshot().totals.folders == 1
        && preview.snapshot().totals.bytes == 5
        && !preview.snapshot().totals.partial()
    );
    // A new limit counts the shown folder again under it, without waiting for another selection.
    preview.setFolderSizeLimit(1);
    wait([&] {
      return preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Complete
          && preview.snapshot().totals.partial();
    });
    preview.setFolderSizeLimit(std::numeric_limits<std::size_t>::max());
    wait([&] {
      return preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Complete
          && !preview.snapshot().totals.partial();
    });
    TEST_CHECK(preview.snapshot().totals.files == 2 && preview.snapshot().totals.bytes == 5);
    // Reselecting the same folder at a larger preview size keeps its completed totals.
    preview.show(folder(tree), 1024);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Complete);
    const auto other = root / "totals-other";
    std::filesystem::create_directory(other);
    write(other / "three.txt", "xyz");
    preview.show(folder(other), 512);
    wait([&] { return preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Complete; });
    // Stepping to another folder while its walk runs supersedes it; the stale result never publishes.
    preview.show(folder(tree), 512);
    preview.show(folder(other), 512);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Running);
    wait([&] { return preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Complete; });
    const auto settle = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
    wait([&] { return std::chrono::steady_clock::now() >= settle; });
    TEST_CHECK(
        preview.snapshot().totals.files == 1
        && preview.snapshot().totals.folders == 0
        && preview.snapshot().totals.bytes == 3
    );
    // Selecting a file clears the totals.
    const auto file = root / "totals-file.txt";
    write(file, "plain");
    preview.show(entry(file), 512);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Idle);
    wait([&] { return !preview.busy(); });
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Idle);
    // Folders the native walk cannot count, such as Trash, show no contents row.
    auto trashed = folder(tree);
    trashed.place = luciole::Location::trash();
    preview.show(trashed, 512);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Idle);
    // With folder totals off, a running walk stops and a new folder gets none.
    preview.show(folder(tree), 512);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Running);
    preview.setFolderTotals(false);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Idle);
    preview.show(folder(other), 512);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Idle);
    // A new limit starts no count while folder totals are off.
    preview.setFolderSizeLimit(1);
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Idle);
    preview.setFolderTotals(true);
    preview.clear();
    TEST_CHECK(preview.snapshot().totals.phase == luciole::FolderTotalsPhase::Idle);
  }
  void checks(const std::filesystem::path& root) {
    // Expanded, a quick text preview grows past the compact cap; the docked pane ignores the flag.
    TEST_CHECK(luciole::previewStage(600, 700, true, true).height > luciole::previewStage(600, 700, true).height);
    TEST_CHECK(luciole::previewStage(600, 620, false, true).height == luciole::previewStage(600, 620, false).height);
    // The docked stage grows into the height its facts leave over (FilePreviewView::arrangeFilling), so its texture
    // is sized for the whole pane: a tall image in a narrow pane is bounded by the width, not the compact stage...
    const auto stage = luciole::previewStage(320, 1300, false);
    const int portrait = luciole::previewImagePixels(1000, 3000, 320, 1300, 1, false);
    TEST_CHECK(portrait > static_cast<int>(stage.height) + 100);
    TEST_CHECK(std::abs(portrait - static_cast<int>(std::ceil(3000.0F * stage.width / 1000.0F))) <= 1);
    // ...and in a wide, short pane by the pane height.
    const int tall = luciole::previewImagePixels(1000, 3000, 800, 900, 1, false);
    TEST_CHECK(std::abs(tall - static_cast<int>(std::ceil(900.0F - luciole::kPreviewImageInset * 2))) <= 1);
    TEST_CHECK(luciole::previewImagePixels(3840, 2160, 320, 1300, 1, false) <= 320);
    const int retina = luciole::previewImagePixels(3840, 2160, 800, 720, 2, false);
    TEST_CHECK(retina > 1024 && retina <= 2048);
    luciole::ThumbnailService grid;
    luciole::PreviewService preview(grid);
    grid.setChangedCallback([&] { preview.thumbnailsChanged(); });
    const auto a = root / "space ' café\n.txt", b = root / "new.txt";
    const auto finish = [&] { wait([&] { return !preview.busy(); }); };
    write(a, "<b>literal</b>\n日本語\n");
    write(b, "current file");
    preview.show(entry(a), 512);
    finish();
    TEST_CHECK(
        preview.snapshot().status == luciole::PreviewStatus::Ready
        && preview.snapshot().text == "<b>literal</b>\n日本語\n"
    );
    for (int i = 0; i < 100; ++i) {
      preview.show(entry(i % 2 ? a : b), 512);
    }
    preview.show(entry(b), 512);
    finish();
    TEST_CHECK(
        preview.snapshot().text == "current file" && preview.snapshot().entry->location() == entry(b).location()
    );
    write(a, std::string(1000000, 'a'));
    preview.show(entry(a), 512);
    finish();
    TEST_CHECK(
        preview.snapshot().status == luciole::PreviewStatus::Ready
        && preview.snapshot().text.size() < 9000
        && preview.snapshot().message == "Truncated"
    );
    write(b, std::string("binary\0text", 11));
    preview.show(entry(b), 512);
    finish();
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Unavailable);
    auto stale = entry(a);
    stale.size = 3;
    preview.show(stale, 512);
    finish();
    TEST_CHECK(
        preview.snapshot().status == luciole::PreviewStatus::Unavailable && preview.snapshot().message == "File changed"
    );
    const auto link = root / "link.txt";
    std::filesystem::create_symlink(a, link);
    preview.show(entry(link), 512);
    finish();
    TEST_CHECK(preview.snapshot().text.empty());
    const auto fifo = root / "fifo.txt";
    TEST_CHECK(::mkfifo(fifo.c_str(), 0600) == 0);
    preview.show(entry(fifo), 512);
    finish();
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Unavailable);
    auto remote = entry(b);
    remote.place = luciole::Location::fromUri("sftp://example.invalid/file.txt");
    preview.show(remote, 512);
    finish();
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Unavailable);
    preview.show(entry(a), 512);
    preview.clear();
    finish();
    TEST_CHECK(
        preview.snapshot().status == luciole::PreviewStatus::Empty
        && !preview.snapshot().entry
        && preview.snapshot().text.empty()
    );
    const auto corrupt = root / "corrupt.png";
    write(corrupt, "not an image");
    auto image = entry(corrupt, "image/png");
    preview.show(image, 512);
    wait([&] { return preview.snapshot().status != luciole::PreviewStatus::Loading; });
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Unavailable);
    preview.clear();
    finish();
    const auto good = root / "good.png";
    const luciole::GioPtr<GdkPixbuf> pixels(gdk_pixbuf_new(GDK_COLORSPACE_RGB, true, 8, 8, 8));
    gdk_pixbuf_fill(pixels.get(), 0xff2244ffU);
    TEST_CHECK(gdk_pixbuf_save(pixels.get(), good.c_str(), "png", nullptr, nullptr));
    preview.show(entry(good, "image/png"), 1024);
    wait([&] { return preview.snapshot().status != luciole::PreviewStatus::Loading; });
    TEST_CHECK(
        preview.snapshot().status == luciole::PreviewStatus::Ready
        && preview.snapshot().image
        && preview.snapshot().image->pixels
    );
    preview.clear();
    finish();
    const auto source = entry(good, "image/png");
    const auto loaded = grid.request(source, 128);
    wait([&] { return loaded && loaded->ready; });
    const auto seed = grid.prepared(source);
    TEST_CHECK(seed && seed->pixels);
    preview.show(source, 1024, seed);
    TEST_CHECK(preview.snapshot().status == luciole::PreviewStatus::Ready && preview.snapshot().image == seed);
    auto obsolete = source;
    obsolete.contentRevision = luciole::ChangeRevision{.seconds = 1, .nanoseconds = 2};
    TEST_CHECK(!grid.prepared(obsolete));
    preview.clear();
    finish();
    const auto detailed = root / "detailed.png";
    const luciole::GioPtr<GdkPixbuf> detailPixels(gdk_pixbuf_new(GDK_COLORSPACE_RGB, true, 8, 2560, 1600));
    gdk_pixbuf_fill(detailPixels.get(), 0x2233ffffU);
    TEST_CHECK(gdk_pixbuf_save(detailPixels.get(), detailed.c_str(), "png", nullptr, nullptr));
    const auto detailSource = entry(detailed, "image/png");
    const auto small = grid.request(detailSource, 128);
    wait([&] { return small && small->ready; });
    TEST_CHECK(small->pixels && small->pixels->width == 128);
    preview.show(detailSource, 512, small);
    TEST_CHECK(preview.snapshot().image == small);
    wait([&] {
      return preview.snapshot().image
          && preview.snapshot().image->pixels
          && preview.snapshot().image->pixels->width >= 512;
    });
    preview.show(detailSource, 1024, small);
    finish();
    TEST_CHECK(
        preview.snapshot().image && preview.snapshot().image->pixels && preview.snapshot().image->pixels->width == 1024
    );
    TEST_CHECK(!preview.snapshot().imageUpgradeFailed);
    preview.show(detailSource, 1536, small);
    finish();
    TEST_CHECK(
        preview.snapshot().image && preview.snapshot().image->pixels && preview.snapshot().image->pixels->width == 2048
    );
    const auto highResolution = preview.snapshot().image;
    preview.show(detailSource, 1400, small);
    TEST_CHECK(preview.snapshot().image == highResolution);
    preview.show(detailSource, 512, small);
    TEST_CHECK(preview.snapshot().image == highResolution);
    const auto ordinary = grid.request(detailSource, 1536);
    wait([&] { return ordinary && ordinary->ready; });
    TEST_CHECK(ordinary->pixels && ordinary->pixels->width == 1024);
    preview.clear();
    finish();
    const auto changedPath = root / "changed.png";
    std::filesystem::copy_file(detailed, changedPath);
    const auto changedSource = entry(changedPath, "image/png");
    const auto fallback = grid.request(changedSource, 128);
    wait([&] { return fallback && fallback->ready; });
    // The file changes after its thumbnail was decoded: the larger decode fails and the thumbnail stays.
    std::ofstream(changedPath, std::ios::binary | std::ios::app) << "trailing bytes";
    preview.show(changedSource, 512, fallback);
    finish();
    TEST_CHECK(
        preview.snapshot().status == luciole::PreviewStatus::Ready
        && preview.snapshot().image == fallback
        && preview.snapshot().image->pixels
        && preview.snapshot().image->pixels->width == 128
        && preview.snapshot().message == "Low resolution"
        && preview.snapshot().imageUpgradeFailed
    );
    preview.clear();
    finish();
    {
      luciole::PreviewService retired(grid);
      retired.show(entry(a), 512);
    }
    write(b, "latest revision");
    preview.show(entry(b), 512);
    finish();
    TEST_CHECK(preview.snapshot().text == "latest revision");
  }
} // namespace
int main(int argc, char** argv) {
  std::vector<std::string_view> arguments;
  for (int i = 1; i < argc; ++i) {
    arguments.emplace_back(argv[i]);
  }
  if (!arguments.empty() && arguments.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(arguments).subspan(1));
  }
  if (!arguments.empty() && arguments.front() == "--preview-metadata-worker") {
    return luciole::runPreviewMetadataWorker(std::span(arguments).subspan(1));
  }
  initLogLevelFromEnvironment();
  const luciole::GString directory(g_dir_make_tmp("luciole-preview-test-XXXXXX", nullptr));
  if (!directory) {
    return 1;
  }
  const std::filesystem::path root(directory.get());
  g_setenv("XDG_CACHE_HOME", (root / "cache").c_str(), true);
  int status = 0;
  try {
    checks(root);
    fullTextChecks(root);
    svgChecks(root);
    structuredPreviewChecks(root);
    pdfNavigationChecks(root);
    inheritedTextChecks(root);
    folderTotalsChecks(root);
    std::println("preview checks passed");
  } catch (const std::exception& error) {
    std::println(stderr, "preview: {}", error.what());
    status = 1;
  }
  std::filesystem::remove_all(root);
  return status;
}

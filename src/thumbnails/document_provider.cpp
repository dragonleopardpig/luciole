#include "thumbnails/document_provider.h"

#include "fs/gio_ptr.h"
#include "fs/posix_fd.h"
#include "thumbnails/provider_process.h"
#include "thumbnails/thumbnail_codec.h"
#include "thumbnails/thumbnail_store.h"

#include <algorithm>
#include <charconv>
#include <fcntl.h>
#include <span>
#include <utility>

namespace {
  using luciole::DocumentFormat;
  constexpr std::string_view script = R"JS(
var input = scriptArgs[0];
var doc;
if (/\.fb2\.zip$/.test(input)) {
    var archive = new Archive(input);
    var count = archive.countEntries();
    if (count > 4096) throw new Error('too many FictionBook archive entries');
    for (var i = 0; i < count; ++i) {
        var name = archive.listEntry(i);
        if (/\.fb2$/i.test(name)) {
            doc = Document.openDocument(archive.readEntry(name), 'fb2');
            break;
        }
    }
    if (!doc) throw new Error('no FictionBook in archive');
} else {
    doc = Document.openDocument(input);
}

// Keep a fixed layout in points, so changing the preview size or zoom leaves pagination intact.
if (doc.isReflowable()) doc.layout(450, 640, 11);
var count = doc.countPages();
if (count < 1) throw new Error('document has no pages');
var index = scriptArgs.length > 1 ? Number(scriptArgs[1]) - 1 : 0;
if (index < 0 || index >= count) throw new Error('page is outside document');
var page = doc.loadPage(index);
var bounds = page.getBounds();
var width = bounds[2] - bounds[0];
var height = bounds[3] - bounds[1];
if (scriptArgs.length === 1) {
    print(JSON.stringify({pages: count, width: width, height: height,
        title: doc.getMetaData('info:Title'), author: doc.getMetaData('info:Author')}));
} else {
    var side = Number(scriptArgs[2]);
    if (!(width > 0 && height > 0 && isFinite(width) && isFinite(height))) throw new Error('invalid page bounds');
    var scale = Math.max(0.5, side - 1) / Math.max(width, height);
    var matrix = [scale, 0, 0, scale, -bounds[0] * scale, -bounds[1] * scale];
    page.toPixmap(matrix, ColorSpace.DeviceRGB, false).saveAsPNG('/output/page.png');
}
)JS";

  bool endsWithAscii(std::string_view name, std::string_view suffix) {
    return name.size() >= suffix.size()
        && std::ranges::equal(name.substr(name.size() - suffix.size()), suffix, [](char a, char b) {
             return g_ascii_tolower(a) == b;
           });
  }

  std::string documentInput(DocumentFormat format) {
    constexpr std::string_view extensions[]{"",    "pdf", "epub", "mobi", "fb2", "fb2.zip",
                                            "cbz", "cbt", "xps",  "oxps", "djvu"};
    return "/input/document." + std::string(extensions[static_cast<std::size_t>(format)]);
  }

  std::expected<void, std::string> runDocument(
      std::vector<std::string> command, const std::string& inputPath, std::vector<std::string> mounts, int source,
      GCancellable* cancel, std::uint64_t outputLimit, int capture = -1
  ) {
    const luciole::GString sandbox(g_find_program_in_path("bwrap"));
    const luciole::GString program(g_find_program_in_path(command.front().c_str()));
    if (!sandbox || !program) {
      return std::unexpected("document preview needs Bubblewrap and the document decoder");
    }
    command.front() = program.get();
    return luciole::runProviderProcess(
        luciole::sandboxProviderCommand(sandbox.get(), command, inputPath, std::move(mounts)), source, cancel,
        outputLimit, 1, capture
    );
  }

  std::expected<void, std::string> runMuPdf(
      const std::string& input, int source, const std::filesystem::path& work, GCancellable* cancel,
      std::uint64_t outputLimit, int capture, int side = 0, int page = 0
  ) {
    const auto scriptPath = work / "preview.js";
    if (!g_file_set_contents(scriptPath.c_str(), script.data(), static_cast<gssize>(script.size()), nullptr)) {
      return std::unexpected("cannot prepare document decoder script");
    }
    std::vector<std::string> command{"mutool", "run", "/input/preview.js", input};
    std::vector<std::string> mounts{"--ro-bind", scriptPath.native(), "/input/preview.js"};
    if (page > 0) {
      command.insert(command.end(), {std::to_string(page), std::to_string(side)});
      mounts.insert(mounts.end(), {"--bind", work.native(), "/output"});
    }
    return runDocument(std::move(command), input, std::move(mounts), source, cancel, outputLimit, capture);
  }

  std::expected<LoadedImageFile, std::string> readDjVuPage(std::span<const std::uint8_t> bytes, int side) {
    // ddjvu -format=ppm emits binary RGB with a three-line P6 header.
    std::string_view payload(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    int width = 0, height = 0;
    const auto dimension = [&](int& value, char end) {
      const auto parsed = std::from_chars(payload.data(), payload.data() + payload.size(), value);
      if (parsed.ec != std::errc{}
          || parsed.ptr == payload.data() + payload.size()
          || *parsed.ptr != end
          || value < 1
          || value > side) {
        return false;
      }
      payload.remove_prefix(static_cast<std::size_t>(parsed.ptr - payload.data()) + 1);
      return true;
    };
    if (!payload.starts_with("P6\n")) {
      return std::unexpected("invalid DjVu raster output");
    }
    payload.remove_prefix(3);
    if (!dimension(width, ' ') || !dimension(height, '\n') || !payload.starts_with("255\n")) {
      return std::unexpected("invalid DjVu raster dimensions");
    }
    payload.remove_prefix(4);
    const auto count = static_cast<std::size_t>(width) * height;
    if (payload.size() != count * 3) {
      return std::unexpected("incomplete DjVu raster output");
    }
    LoadedImageFile image{.rgba = std::vector<std::uint8_t>(count * 4, 255), .width = width, .height = height};
    for (std::size_t pixel = 0; pixel < count; ++pixel) {
      std::copy_n(payload.data() + pixel * 3, 3, image.rgba.data() + pixel * 4);
    }
    return image;
  }
} // namespace

luciole::DocumentFormat luciole::previewDocumentFormat(std::string_view mime, std::string_view name) {
  if (mime == "application/pdf") {
    return DocumentFormat::Pdf;
  }
  struct Type {
    std::string_view value;
    DocumentFormat format;
  };
  using enum DocumentFormat;
  constexpr Type suffixes[]{
      {".fb2.zip", CompressedFictionBook},
      {".fb2", FictionBook},
      {".epub", Epub},
      {".mobi", Mobi},
      {".azw", Mobi},
      {".azw3", Mobi},
      {".prc", Mobi},
      {".cbz", ComicZip},
      {".cbt", ComicTar},
      {".xps", Xps},
      {".oxps", OpenXps},
      {".djvu", DjVu},
      {".djv", DjVu}
  };
  constexpr Type mimes[]{
      {"application/epub+zip", Epub},
      {"application/x-mobipocket-ebook", Mobi},
      {"application/vnd.amazon.mobi8-ebook", Mobi},
      {"application/vnd.amazon.ebook", Mobi},
      {"application/x-fictionbook+xml", FictionBook},
      {"application/x-fictionbook", FictionBook},
      {"application/x-zip-compressed-fb2", CompressedFictionBook},
      {"application/vnd.comicbook+zip", ComicZip},
      {"application/x-cbz", ComicZip},
      {"application/x-cbt", ComicTar},
      {"application/vnd.ms-xpsdocument", Xps},
      {"application/oxps", OpenXps},
      {"image/vnd.djvu", DjVu},
      {"image/vnd.djvu+multipage", DjVu},
      {"image/x-djvu", DjVu}
  };
  for (const auto& [suffix, format] : suffixes) {
    if (endsWithAscii(name, suffix)) {
      return format;
    }
  }
  const auto* const found = std::ranges::find(mimes, mime, &Type::value);
  return found == std::end(mimes) ? None : found->format;
}

std::expected<void, std::string> luciole::probeDocumentProvider(
    DocumentFormat format, int source, const std::filesystem::path& work, int capture, GCancellable* cancel
) {
  constexpr std::uint64_t maxReportBytes = 65'536;
  const auto input = documentInput(format);
  if (format == DocumentFormat::DjVu) {
    return runDocument(
        {"djvused", "-n", "-u", "-e", "n; select 1; print-meta", input}, input, {}, source, cancel, maxReportBytes,
        capture
    );
  }
  return runMuPdf(input, source, work, cancel, maxReportBytes, capture);
}

std::expected<LoadedImageFile, std::string> luciole::renderDocumentProvider(
    DocumentFormat format, int source, const std::filesystem::path& work, int side, int page, std::size_t outputLimit,
    GCancellable* cancel
) {
  const auto input = documentInput(format);
  const auto output = work / (format == DocumentFormat::DjVu ? "page.ppm" : "page.png");
  std::expected<void, std::string> result;
  if (format == DocumentFormat::DjVu) {
    const Fd capture(::open(output.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (!capture.valid()) {
      return std::unexpected("cannot capture DjVu decoder output");
    }
    const auto size = std::to_string(side);
    result = runDocument(
        {"ddjvu", "-format=ppm", "-size=" + size + 'x' + size, "-page=" + std::to_string(page), input, "-"}, input, {},
        source, cancel, outputLimit, capture.get()
    );
  } else {
    result = runMuPdf(input, source, work, cancel, outputLimit, -1, side, page);
  }
  if (!result) {
    return std::unexpected(result.error());
  }
  const auto bytes = readThumbnailFile(output, outputLimit);
  if (!bytes) {
    return std::unexpected("cannot read decoded document page");
  }
  if (format == DocumentFormat::DjVu) {
    return readDjVuPage(*bytes, side);
  }
  auto decoded = readThumbnailPng(*bytes, side);
  if (!decoded) {
    return std::unexpected(decoded.error());
  }
  return std::move(decoded->image);
}

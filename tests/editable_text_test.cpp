#include "fs/editable_text.h"
#include "fs/file_error.h"
#include "test_check.h"

#include <array>
#include <barrier>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <thread>

namespace {
  namespace fs = std::filesystem;

  void write(const fs::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    TEST_CHECK(file.good());
  }

  std::string read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
  }

  luciole::Location location(const fs::path& path) { return luciole::Location::fromPath(path.native()); }

  void concurrentSave(const fs::path& file) {
    write(file, "Original text\n");
    const auto document = luciole::readEditableText(location(file));
    std::barrier start(2);
    std::array<bool, 2> saved{};
    const auto replace = [&](std::size_t index, const char* text) {
      start.arrive_and_wait();
      try {
        luciole::saveEditableText(document, text);
        saved[index] = true;
      } catch (const luciole::FileErrorException&) {
        saved[index] = false;
      }
    };
    std::jthread first(replace, 0, "First edit\n"), second(replace, 1, "Second edit\n");
    first.join();
    second.join();
    TEST_CHECK(saved[0] != saved[1]);
    TEST_CHECK(read(file) == (saved[0] ? "First edit\n" : "Second edit\n"));
  }

  void lineEndingsAndLimit(const fs::path& directory);

  void run(const fs::path& directory) {
    const auto file = directory / "example.txt";
    write(
        file,
        "\xEF\xBB\xBF"
        "One\r\nTwo\r\n"
    );
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read);
    const auto mode = fs::status(file).permissions();
    const auto edit = luciole::readEditableText(location(file));
    TEST_CHECK(edit.text == "One\nTwo\n");
    luciole::saveEditableText(edit, "Changed\nTwo\n");
    TEST_CHECK(
        read(file)
        == "\xEF\xBB\xBF"
           "Changed\r\nTwo\r\n"
    );
    TEST_CHECK(fs::status(file).permissions() == mode);

    const auto concurrent = luciole::readEditableText(location(file));
    write(file, "An external writer changed this\n");
    try {
      luciole::saveEditableText(concurrent, "My edited source\n");
      TEST_CHECK(false);
    } catch (const luciole::FileErrorException& error) {
      TEST_CHECK(error.error().kind == luciole::FileErrorKind::Changed);
    }
    TEST_CHECK(read(file) == "An external writer changed this\n");

    const auto alias = directory / "alias.txt";
    fs::create_symlink(file, alias);
    try {
      (void)luciole::readEditableText(location(alias));
      TEST_CHECK(false);
    } catch (const luciole::FileErrorException& error) {
      TEST_CHECK(error.error().kind == luciole::FileErrorKind::Unsupported);
    }
    fs::remove(alias);
    fs::create_hard_link(file, alias);
    try {
      (void)luciole::readEditableText(location(file));
      TEST_CHECK(false);
    } catch (const luciole::FileErrorException& error) {
      TEST_CHECK(error.error().kind == luciole::FileErrorKind::Unsupported);
    }
    fs::remove(alias);

    write(
        file,
        std::string_view(
            "\xFF\xFE"
            "A\0\n\0",
            6
        )
    );
    const auto utf16 = luciole::readEditableText(location(file));
    TEST_CHECK(utf16.text == "A\n");
    luciole::saveEditableText(utf16, "B\n");
    TEST_CHECK(
        read(file)
        == std::string_view(
            "\xFF\xFE"
            "B\0\n\0",
            6
        )
    );
    concurrentSave(file);
    lineEndingsAndLimit(directory);
  }

  // Line endings were taken from the first line alone: a mixed file was rewritten on lines nobody touched, and a
  // lone CR before CRLF was lost. The 1 MiB limit was also applied to the decoded text.
  void lineEndingsAndLimit(const fs::path& directory) {
    const auto file = directory / "mixed.txt";
    write(file, "a\nb\r\nc\r\n");
    auto mixed = luciole::readEditableText(location(file));
    TEST_CHECK(mixed.lineEndings == luciole::EditableText::LineEndings::Mixed && mixed.text == "a\nb\r\nc\r\n");
    luciole::saveEditableText(mixed, "A\nb\r\nc\r\n");
    TEST_CHECK(read(file) == "A\nb\r\nc\r\n");

    write(file, "a\r\nb\nc\n");
    mixed = luciole::readEditableText(location(file));
    luciole::saveEditableText(mixed, "a\r\nB\nc\n");
    TEST_CHECK(read(file) == "a\r\nB\nc\n");

    write(file, "x\r\r\ny\r\n");
    mixed = luciole::readEditableText(location(file));
    TEST_CHECK(mixed.lineEndings == luciole::EditableText::LineEndings::Mixed);
    luciole::saveEditableText(mixed, mixed.text + "z");
    TEST_CHECK(read(file) == "x\r\r\ny\r\nz");

    // Uniform files keep their style; LF files stay LF.
    write(file, "one\ntwo\n");
    const auto lf = luciole::readEditableText(location(file));
    TEST_CHECK(lf.lineEndings == luciole::EditableText::LineEndings::Lf);
    luciole::saveEditableText(lf, "one\nthree\n");
    TEST_CHECK(read(file) == "one\nthree\n");

    // About 720 KB of UTF-16 CJK text is under 1 MiB on disk but about 1.08 MB as UTF-8: it opens.
    std::string utf16("\xFF\xFE");
    for (int i = 0; i < 360000; ++i) {
      utf16 += std::string_view("\x2C\x67", 2); // U+672C
    }
    write(file, utf16);
    const auto wide = luciole::readEditableText(location(file));
    TEST_CHECK(wide.text.size() == 360000 * 3);
    luciole::saveEditableText(wide, wide.text);
    TEST_CHECK(read(file) == utf16);
  }
} // namespace

int main() {
  std::string path = "/tmp/luciole-editable-text-XXXXXX";
  TEST_CHECK(::mkdtemp(path.data()) != nullptr);
  try {
    run(path);
    fs::remove_all(path);
  } catch (const std::exception& error) {
    fs::remove_all(path);
    std::cerr << error.what() << '\n';
    return 1;
  }
}

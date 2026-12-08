#include "fs/editable_text.h"
#include "fs/file_error.h"
#include "test_check.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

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

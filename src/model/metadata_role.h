#pragma once

#include <cstdint>

namespace luciole {
  // What a metadata row describes, so code can find a row without matching its translated label.
  enum class MetadataRole : std::uint8_t { Other, Owner, Group, Permissions, FolderContents, DocumentPages };
} // namespace luciole

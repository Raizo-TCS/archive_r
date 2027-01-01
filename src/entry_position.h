// SPDX-License-Identifier: MIT
// Copyright (c) 2026 archive_r Team

#pragma once

#include <cstddef>
#include <vector>

namespace archive_r {

class PathEntry;

// Header numbers are local to a parent. Zero denotes a user-supplied name.
struct EntryPosition {
  static std::size_t number(const PathEntry &entry);
  static void record(PathEntry &entry, std::size_t number);
  static void add_part(PathEntry &group, const PathEntry &part);
  static void select(PathEntry &part, const PathEntry &group, std::size_t index);
  static bool same(const std::vector<PathEntry> &a, const std::vector<PathEntry> &b);
};

} // namespace archive_r

// SPDX-License-Identifier: MIT
// Copyright (c) 2025 archive_r Team

#include "archive_r/path_hierarchy.h"
#include "archive_r/path_hierarchy_utils.h"
#include "archive_r/traverser.h"
#include "entry_read_helpers.h"
#include "test_report.h"
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace archive_r;

namespace {

std::vector<std::string> collect_paths(const std::vector<PathHierarchy> &roots) {
  Traverser traverser(roots);
  std::vector<std::string> collected;
  for (Entry &entry : traverser) {
    collected.push_back(hierarchy_display(entry.path_hierarchy()));
  }
  return collected;
}

std::vector<std::string> collect_paths(const std::string &root) {
  Traverser traverser(root);
  std::vector<std::string> collected;
  for (Entry &entry : traverser) {
    collected.push_back(hierarchy_display(entry.path_hierarchy()));
  }
  return collected;
}

bool check_nested_descent(const std::string &path, const std::string &mode, bool resume) {
  TraverserOptions options;
  options.formats = { "tar" };
  options.nested_read = mode;
  options.nested_read_limit = mode == "stream" ? 0 : 1000000;
  options.nested_cache_bytes = mode == "cache" ? 64 : 0;
  int parents = 0;
  int children = 0;
  int siblings = 0;
  for (Entry &entry : Traverser(path, options)) {
    if (entry.depth() == 1 && entry.name() == "level1.tar.gz") {
      ++parents;
      unsigned char first;
      if (!entry.descent_enabled() || entry.read(&first, 1) != 1 || first != 0x1f || entry.descent_enabled()) {
        return false;
      }
      if (resume) {
        entry.set_descent(true);
        if (!entry.descent_enabled()) {
          return false;
        }
      }
    } else if (entry.depth() > 1) {
      if (!resume) {
        return false;
      }
      if (entry.name() == "deep.txt") {
        ++children;
        const auto body = test_helpers::read_entry_fully(entry, 3);
        char byte;
        if (entry.depth() != 4 || std::string(body.begin(), body.end()) != "deep content\n" || entry.read(&byte, 1) != 0 || entry.descent_enabled()) {
          return false;
        }
      }
    } else if (entry.depth() == 1 && entry.name() == "root.txt") {
      ++siblings;
    }
  }
  return parents == 1 && children == (resume ? 1 : 0) && siblings == 1;
}

} // namespace

int main(int argc, char *argv[]) {
  if (argc < 2) {
    std::cerr << "Usage: " << argv[0] << " <archive_path>" << std::endl;
    return 1;
  }

  const std::filesystem::path archive_path = std::filesystem::path(argv[1]).lexically_normal();
  const std::string archive_string = archive_path.string();

  try {
    test_report::Cases cases;
    cases.start("root_equivalence");
    const auto baseline = collect_paths({ make_single_path(archive_string) });
    if (baseline.empty()) {
      std::cerr << "Baseline traversal produced no entries for " << archive_string << std::endl;
      return 1;
    }

    const auto direct_paths = collect_paths(archive_string);

    if (baseline != direct_paths) {
      std::cerr << "Direct root traversal mismatch: expected " << baseline.size() << " entries, got " << direct_paths.size() << std::endl;
      return 1;
    }

    for (const std::string mode : { "stream", "spool", "replay", "cache" }) {
      for (bool resume : { false, true }) {
        cases.start(mode + (resume ? "/resume" : "/stop"));
        if (!check_nested_descent(archive_string, mode, resume)) {
          std::cerr << "Unexpected descent after read, mode=" << mode << ", resume=" << resume << std::endl;
          return 1;
        }
      }
    }

    cases.finish();
    std::cout << "Direct root traversal matched baseline (entries=" << direct_paths.size() << ")" << std::endl;
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Error: " << ex.what() << std::endl;
    return 1;
  }
}

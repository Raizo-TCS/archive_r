// SPDX-License-Identifier: MIT
// Copyright (c) 2025 archive_r Team

#include "archive_r/traverser.h"
#include "test_report.h"

#include <iostream>
#include <string>
#include <vector>

using namespace archive_r;

namespace {

bool expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << std::endl;
    return false;
  }
  return true;
}

} // namespace

int main() {
  test_report::Cases cases;
  bool &ok = cases.ok;

  cases.start("empty_paths");
  // Empty vector should throw.
  try {
    TraverserOptions opts;
    Traverser t(std::vector<PathHierarchy>{}, opts);
    (void)t;
    std::cerr << "Expected exception for empty paths" << std::endl;
    ok = false;
  } catch (const std::invalid_argument &) {
    // expected
  } catch (const std::exception &ex) {
    std::cerr << "Unexpected exception type: " << ex.what() << std::endl;
    ok = false;
  }

  cases.start("empty_hierarchy");
  // Vector with an empty hierarchy should throw.
  try {
    TraverserOptions opts;
    std::vector<PathHierarchy> paths;
    paths.push_back(PathHierarchy{});
    Traverser t(std::move(paths), opts);
    (void)t;
    std::cerr << "Expected exception for empty hierarchy" << std::endl;
    ok = false;
  } catch (const std::invalid_argument &) {
    // expected
  } catch (const std::exception &ex) {
    std::cerr << "Unexpected exception type: " << ex.what() << std::endl;
    ok = false;
  }

  auto rejects_nested_options = [](const std::string &mode, int64_t limit, int64_t cache) {
    TraverserOptions options;
    options.nested_read = mode;
    options.nested_read_limit = limit;
    options.nested_cache_bytes = cache;
    try {
      Traverser t("test_data/deeply_nested.tar.gz", options);
    } catch (const std::invalid_argument &) {
      return true;
    }
    return false;
  };
  cases.start("unknown_mode");
  ok &= expect(rejects_nested_options("other", 1, 0), "unknown nested mode accepted");
  cases.start("stream_limit");
  ok &= expect(rejects_nested_options("stream", 1, 0), "stream accepted a read limit");
  cases.start("spool_zero");
  ok &= expect(rejects_nested_options("spool", 0, 0), "spool accepted zero limit");
  cases.start("replay_negative");
  ok &= expect(rejects_nested_options("replay", -1, 0), "replay accepted negative limit");
  cases.start("replay_cache");
  ok &= expect(rejects_nested_options("replay", 1, 1), "replay accepted cache capacity");
  cases.start("cache_zero");
  ok &= expect(rejects_nested_options("cache", 1, 0), "cache accepted zero capacity");

  if (!expect(cases.finish(), "Traverser invalid-arg tests failed")) {
    return 1;
  }

  std::cout << "Traverser invalid-arg tests passed" << std::endl;
  return 0;
}

// SPDX-License-Identifier: MIT
#include "readme_examples.h"
#include "test_report.h"
#include <exception>
#include <iostream>

namespace {

const std::string path = "test_data/readme.tar";

template <class Check> bool verify(const std::string &name, Check check) {
  test_report::emit("started", name);
  bool ok = false;
  try {
    ok = check();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
  }
  if (!ok)
    std::cerr << "README example failed: " << name << '\n';
  return test_report::record(name, ok);
}

bool check_limit() {
  const auto faults = probe_limit(path);
  return faults.size() == 1 && faults.front().hierarchy.size() == 2 && faults.front().hierarchy.back().single_value() == "notes.txt"
         && faults.front().message.find("nested_read_limit exceeded") != std::string::npos && faults.front().message.find("source_offset=8]") != std::string::npos;
}

} // namespace

int main() {
  bool ok = verify("search", [] { return search_notes(path, "needle") && !search_notes(path, "absent"); });
  ok &= verify("split", [] { return read_split(path) == "nested seek sample"; });
  ok &= verify("limit", check_limit);
  return ok ? 0 : 1;
}

// SPDX-License-Identifier: MIT
#pragma once

#include <cstdlib>
#include <fstream>
#include <string>

namespace test_report {

// The runner supplies the suite name and exit status. Flush each event so
// a timeout or an early return cannot turn later cases into successes.
inline void emit(const char *status, const std::string &name) {
  const char *path = std::getenv("ARCHIVE_R_CASE_LOG");
  const char *suite = std::getenv("ARCHIVE_R_CASE_SUITE");
  if (path && suite) {
    std::ofstream(path, std::ios::app) << status << '\t' << suite << '\t' << name << '\n';
  }
}

inline bool record(const std::string &name, bool passed) {
  emit(passed ? "passed" : "failed", name);
  return passed;
}

inline void skip(const std::string &name) { emit("skipped", name); }

// Sequential tests either return on the first error or accumulate checks
// in ok. Preserve the suite verdict while starting each case with a clean flag.
class Cases {
public:
  bool ok = true;

  void start(const std::string &name) {
    finish();
    current_ = name;
    emit("started", name);
  }

  void skip_current() {
    skip(current_);
    current_.clear();
  }

  bool finish() {
    if (!current_.empty()) {
      passed_ &= record(current_, ok);
      current_.clear();
      ok = true;
    }
    return passed_;
  }

private:
  std::string current_;
  bool passed_ = true;
};

} // namespace test_report

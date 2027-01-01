// SPDX-License-Identifier: MIT
// Copyright (c) 2026 archive_r Team

#pragma once

#include "archive_r/data_stream.h"
#include <atomic>
#include <cstdio>
#include <functional>
#include <string>

namespace archive_r {

void validate_nested_read(const std::string &mode, int64_t limit, int64_t cache_bytes);

// Shared by one iterator and every detached reader derived from it.
struct NestedReadBudget {
  NestedReadBudget(const std::string &mode, int64_t limit, int64_t cache_bytes)
      : spool(mode == "spool")
      , history(cache_bytes)
      , remaining(limit) {}

  const bool spool;
  const int64_t history;
  std::atomic<int64_t> remaining;
};

// Each spool owns its file operations. Tests can replace individual operations.
struct SpoolFileOps {
  FILE *(*create)() = std::tmpfile;
  size_t (*write)(const void *, size_t, size_t, FILE *) = std::fwrite;
  int (*flush)(FILE *) = std::fflush;
  int (*seek)(FILE *, int64_t) = seek_absolute;
  size_t (*read)(void *, size_t, size_t, FILE *) = std::fread;
  int (*error)(FILE *) = std::ferror;
  std::function<void(FILE *)> close = std::fclose;

private:
  static int seek_absolute(FILE *file, int64_t target);
};

std::shared_ptr<IDataStream> make_spool_stream(std::shared_ptr<IDataStream> source, std::shared_ptr<NestedReadBudget> budget, SpoolFileOps ops);

std::shared_ptr<IDataStream> make_nested_stream(std::shared_ptr<IDataStream> source, std::shared_ptr<NestedReadBudget> budget);

} // namespace archive_r

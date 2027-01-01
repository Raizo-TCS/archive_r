// SPDX-License-Identifier: MIT
// Copyright (c) 2026 archive_r Team

#pragma once

#include "archive_r/data_stream.h"
#include <atomic>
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

std::shared_ptr<IDataStream> make_nested_stream(std::shared_ptr<IDataStream> source, std::shared_ptr<NestedReadBudget> budget);

} // namespace archive_r

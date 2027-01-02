// SPDX-License-Identifier: MIT
// Copyright (c) 2026 archive_r Team

#include "nested_stream.h"
#include "entry_fault_error.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace archive_r {

void validate_nested_read(const std::string &mode, int64_t limit, int64_t cache_bytes) {
  if (mode != "stream" && mode != "spool" && mode != "replay" && mode != "cache") {
    throw std::invalid_argument("nested_read must be stream, spool, replay or cache");
  }
  if (mode == "stream" ? limit != 0 : limit <= 0) {
    throw std::invalid_argument("nested_read_limit must be positive for seekable nested reads and zero for stream");
  }
  if ((mode == "cache" ? cache_bytes <= 0 : cache_bytes != 0) || static_cast<uint64_t>(cache_bytes) > std::vector<unsigned char>().max_size()) {
    throw std::invalid_argument("nested_cache_bytes must be positive for cache and zero otherwise");
  }
}

int SpoolFileOps::seek_absolute(FILE *file, int64_t target) {
#ifdef _WIN32
  return _fseeki64(file, target, SEEK_SET);
#else
  return fseeko(file, target, SEEK_SET);
#endif
}

namespace {

class NestedStream : public IDataStream {
public:
  NestedStream(std::shared_ptr<IDataStream> source, std::shared_ptr<NestedReadBudget> budget)
      : source_(std::move(source))
      , budget_(std::move(budget)) {}

  bool can_seek() const override { return true; }
  int64_t tell() const override { return position_; }
  bool at_end() const override { return position_ == length_; }
  PathHierarchy source_hierarchy() const override { return source_->source_hierarchy(); }
  void rewind() override { seek(0, SEEK_SET); }

  int64_t seek(int64_t offset, int whence) override {
    int64_t base = 0;
    switch (whence) {
    case SEEK_SET:
      break;
    case SEEK_CUR:
      base = position_;
      break;
    case SEEK_END:
      if (offset > 0)
        return -1;
      if (length_ < 0)
        scan_to(std::numeric_limits<int64_t>::max(), "seek");
      base = length_;
      break;
    default:
      return -1;
    }
    if (offset < -base || offset > std::numeric_limits<int64_t>::max() - base)
      return -1;
    const int64_t target = base + offset;
    if (length_ < 0)
      scan_to(target, "seek");
    if (length_ >= 0 && target > length_)
      return -1;
    reposition(target);
    position_ = target;
    return position_;
  }

protected:
  std::shared_ptr<IDataStream> source_;
  std::shared_ptr<NestedReadBudget> budget_;
  int64_t position_ = 0;
  int64_t length_ = -1;

  std::string fault_context(const char *operation, int64_t source_offset) const {
    return std::string(" [operation=") + operation + ", position=" + std::to_string(position_) + ", source_offset=" + std::to_string(source_offset) + "]";
  }

  [[noreturn]] void rethrow_with_context(const EntryFaultError &error, const char *operation, int64_t source_offset) const {
    auto fault = error.fault();
    fault.message += fault_context(operation, source_offset);
    throw EntryFaultError(std::move(fault));
  }

  size_t consume(void *buffer, size_t size, const char *operation, int64_t source_offset) {
    const int64_t available = budget_->remaining.load();
    const size_t request = available == 0 ? 1 : std::min<uint64_t>(size, available);
    ssize_t count;
    try {
      count = source_->read(buffer, request);
    } catch (const EntryFaultError &error) {
      rethrow_with_context(error, operation, source_offset);
    }
    if (count < 0)
      throw make_entry_fault_error("Nested input read failed" + fault_context(operation, source_offset), source_hierarchy());
    // Reading a parent may itself consume part of this budget.
    int64_t left = budget_->remaining.load();
    while (true) {
      if (count > left)
        throw make_entry_fault_error("nested_read_limit exceeded" + fault_context(operation, source_offset), source_hierarchy());
      if (budget_->remaining.compare_exchange_weak(left, left - count))
        return static_cast<size_t>(count);
    }
  }

private:
  virtual void scan_to(int64_t, const char *) {}
  virtual void reposition(int64_t) {}
};

class SpoolStream final : public NestedStream {
public:
  SpoolStream(std::shared_ptr<IDataStream> source, std::shared_ptr<NestedReadBudget> budget, SpoolFileOps ops)
      : NestedStream(std::move(source), std::move(budget))
      , ops_(std::move(ops))
      , file_(nullptr, std::move(ops_.close)) {
    length_ = 0;
    file_.reset(ops_.create());
    if (!file_) {
      fail("create", errno);
    }
    copy_input();
    reposition(0);
  }

  ssize_t read(void *buffer, size_t size) override {
    const size_t n = ops_.read(buffer, 1, size, file_.get());
    // Preserve the read error before querying the stream's error indicator.
    const int code = errno;
    if (n < size && ops_.error(file_.get())) {
      fail("read", code);
    }
    position_ += n;
    return static_cast<ssize_t>(n);
  }

private:
  SpoolFileOps ops_;
  std::unique_ptr<FILE, std::function<void(FILE *)>> file_;

  void copy_input() {
    std::array<unsigned char, 32768> buffer;
    while (size_t n = consume(buffer.data(), buffer.size(), "spool", length_)) {
      if (ops_.write(buffer.data(), 1, n, file_.get()) != n) {
        fail("write", errno);
      }
      length_ += n;
    }
    if (ops_.flush(file_.get()) != 0) {
      fail("flush", errno);
    }
  }

  [[noreturn]] void fail(const char *operation, int code) const {
    throw make_entry_fault_error(format_errno_error(std::string("Temporary file ") + operation, code) + fault_context(operation, length_), source_hierarchy(), code);
  }

  void reposition(int64_t target) override {
    if (ops_.seek(file_.get(), target) != 0) {
      fail("seek", errno);
    }
  }
};

class ReplayStream final : public NestedStream {
public:
  using NestedStream::NestedStream;

  ssize_t read(void *buffer, size_t size) override {
    if (size == 0 || at_end())
      return 0;
    if (position_ < frontier_ - static_cast<int64_t>(history_.size())) {
      try {
        source_->rewind();
      } catch (const EntryFaultError &error) {
        rethrow_with_context(error, "rewind", frontier_);
      }
      frontier_ = 0;
      history_.clear();
    }
    scan_to(position_, "read");
    if (position_ > frontier_)
      throw make_entry_fault_error("Nested input shortened during replay" + fault_context("read", frontier_), source_hierarchy());
    const size_t n = position_ < frontier_ ? read_history(buffer, size) : read_source(buffer, size, "read");
    position_ += n;
    return static_cast<ssize_t>(n);
  }

private:
  // The source cursor is independent of the logical cursor while reading history.
  int64_t frontier_ = 0;
  std::vector<unsigned char> history_;

  size_t read_source(void *buffer, size_t size, const char *operation) {
    const size_t n = consume(buffer, size, operation, frontier_);
    if (n == 0) {
      if (length_ >= 0 && frontier_ != length_)
        throw make_entry_fault_error("Nested input shortened during replay" + fault_context(operation, frontier_), source_hierarchy());
      length_ = frontier_;
      return 0;
    }
    frontier_ += n;
    if (budget_->history)
      remember(static_cast<const unsigned char *>(buffer), n);
    return n;
  }

  void scan_to(int64_t target, const char *operation) override {
    std::array<unsigned char, 32768> scratch;
    while (frontier_ < target) {
      const auto n = std::min<int64_t>(target - frontier_, scratch.size());
      if (read_source(scratch.data(), static_cast<size_t>(n), operation) == 0)
        break;
    }
  }

  void remember(const unsigned char *data, size_t n) {
    const size_t capacity = static_cast<size_t>(budget_->history);
    const size_t keep = std::min(capacity, n);
    const size_t start = static_cast<size_t>((frontier_ - static_cast<int64_t>(keep)) % budget_->history);
    const size_t first = std::min(keep, capacity - start);
    if (history_.size() < capacity)
      history_.resize(static_cast<size_t>(std::min(frontier_, budget_->history)));
    const unsigned char *tail = data + n - keep;
    std::memcpy(history_.data() + start, tail, first);
    std::memcpy(history_.data(), tail + first, keep - first);
  }

  size_t read_history(void *buffer, size_t size) const {
    const size_t start = static_cast<size_t>(position_ % budget_->history);
    const size_t n = std::min<uint64_t>(size, frontier_ - position_);
    const size_t first = std::min(n, history_.size() - start);
    std::memcpy(buffer, history_.data() + start, first);
    std::memcpy(static_cast<unsigned char *>(buffer) + first, history_.data(), n - first);
    return n;
  }
};

} // namespace

std::shared_ptr<IDataStream> make_spool_stream(std::shared_ptr<IDataStream> source, std::shared_ptr<NestedReadBudget> budget, SpoolFileOps ops) {
  return std::make_shared<SpoolStream>(std::move(source), std::move(budget), std::move(ops));
}

std::shared_ptr<IDataStream> make_nested_stream(std::shared_ptr<IDataStream> source, std::shared_ptr<NestedReadBudget> budget) {
  if (budget->spool)
    return make_spool_stream(std::move(source), std::move(budget), SpoolFileOps());
  return std::make_shared<ReplayStream>(std::move(source), std::move(budget));
}

} // namespace archive_r

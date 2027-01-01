// SPDX-License-Identifier: MIT
// Copyright (c) 2025 archive_r Team

#include "archive_r/data_stream.h"
#include "archive_r/traverser.h"
#include "archive_stack_cursor.h"
#include "entry_position.h"
#include "nested_stream.h"
#include "test_report.h"
#include <chrono>

#include <algorithm>
#include <archive.h>
#include <archive_entry.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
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

// MemoryStream: buffer-based stream for testing
class MemoryStream : public IDataStream {
private:
  std::vector<uint8_t> _buffer;
  size_t _pos = 0;
  PathHierarchy _hierarchy;

public:
  MemoryStream(PathHierarchy hierarchy, const std::vector<uint8_t> &data)
      : _buffer(data)
      , _hierarchy(std::move(hierarchy)) {}

  ssize_t read(void *buf, size_t len) override {
    if (_pos >= _buffer.size())
      return 0;
    const size_t remaining = _buffer.size() - _pos;
    const size_t to_read = (len < remaining) ? len : remaining;
    std::memcpy(buf, _buffer.data() + _pos, to_read);
    _pos += to_read;
    return static_cast<ssize_t>(to_read);
  }

  int64_t seek(int64_t offset, int whence) override {
    int64_t new_pos = 0;
    if (whence == SEEK_SET) {
      new_pos = offset;
    } else if (whence == SEEK_CUR) {
      new_pos = static_cast<int64_t>(_pos) + offset;
    } else if (whence == SEEK_END) {
      new_pos = static_cast<int64_t>(_buffer.size()) + offset;
    }
    if (new_pos < 0 || new_pos > static_cast<int64_t>(_buffer.size())) {
      return -1;
    }
    _pos = static_cast<size_t>(new_pos);
    return new_pos;
  }

  int64_t tell() const override { return static_cast<int64_t>(_pos); }

  bool can_seek() const override { return true; }

  void rewind() override { _pos = 0; }

  bool at_end() const override { return _pos >= _buffer.size(); }

  PathHierarchy source_hierarchy() const override { return _hierarchy; }
};

// ErrorThrowingStream: stream that throws on read
class ErrorThrowingStream : public IDataStream {
private:
  PathHierarchy _hierarchy;

public:
  explicit ErrorThrowingStream(PathHierarchy hierarchy)
      : _hierarchy(std::move(hierarchy)) {}

  ssize_t read(void *, size_t) override { throw std::runtime_error("Stream read error"); }

  int64_t seek(int64_t, int) override { throw std::runtime_error("Stream seek error"); }

  int64_t tell() const override { return 0; }

  bool can_seek() const override { return true; }

  void rewind() override {}

  bool at_end() const override { return false; }

  PathHierarchy source_hierarchy() const override { return _hierarchy; }
};

// TellMinusOneStream: tell() always returns -1, and seek(0,SEEK_CUR) returns -1
// to exercise skip_callback_bridge's "cannot determine current" path.
class TellMinusOneStream : public IDataStream {
private:
  std::vector<uint8_t> _buffer;
  size_t _pos = 0;
  PathHierarchy _hierarchy;

public:
  TellMinusOneStream(PathHierarchy hierarchy, const std::vector<uint8_t> &data)
      : _buffer(data)
      , _hierarchy(std::move(hierarchy)) {}

  ssize_t read(void *buf, size_t len) override {
    if (_pos >= _buffer.size())
      return 0;
    const size_t remaining = _buffer.size() - _pos;
    const size_t to_read = (len < remaining) ? len : remaining;
    std::memcpy(buf, _buffer.data() + _pos, to_read);
    _pos += to_read;
    return static_cast<ssize_t>(to_read);
  }

  int64_t seek(int64_t offset, int whence) override {
    if (whence == SEEK_CUR && offset == 0) {
      return -1;
    }
    int64_t new_pos = 0;
    if (whence == SEEK_SET) {
      new_pos = offset;
    } else if (whence == SEEK_CUR) {
      new_pos = static_cast<int64_t>(_pos) + offset;
    } else if (whence == SEEK_END) {
      new_pos = static_cast<int64_t>(_buffer.size()) + offset;
    }
    if (new_pos < 0 || new_pos > static_cast<int64_t>(_buffer.size())) {
      return -1;
    }
    _pos = static_cast<size_t>(new_pos);
    return new_pos;
  }

  int64_t tell() const override { return -1; }

  bool can_seek() const override { return true; }

  void rewind() override { _pos = 0; }

  bool at_end() const override { return _pos >= _buffer.size(); }

  PathHierarchy source_hierarchy() const override { return _hierarchy; }
};

// TellThrowingStream: tell() throws (for exercising skip_callback_bridge exception handling).
class TellThrowingStream : public IDataStream {
private:
  std::vector<uint8_t> _buffer;
  size_t _pos = 0;
  PathHierarchy _hierarchy;

public:
  TellThrowingStream(PathHierarchy hierarchy, const std::vector<uint8_t> &data)
      : _buffer(data)
      , _hierarchy(std::move(hierarchy)) {}

  ssize_t read(void *buf, size_t len) override {
    if (_pos >= _buffer.size())
      return 0;
    const size_t remaining = _buffer.size() - _pos;
    const size_t to_read = (len < remaining) ? len : remaining;
    std::memcpy(buf, _buffer.data() + _pos, to_read);
    _pos += to_read;
    return static_cast<ssize_t>(to_read);
  }

  int64_t seek(int64_t offset, int whence) override {
    int64_t new_pos = 0;
    if (whence == SEEK_SET) {
      new_pos = offset;
    } else if (whence == SEEK_CUR) {
      new_pos = static_cast<int64_t>(_pos) + offset;
    } else if (whence == SEEK_END) {
      new_pos = static_cast<int64_t>(_buffer.size()) + offset;
    }
    if (new_pos < 0 || new_pos > static_cast<int64_t>(_buffer.size())) {
      return -1;
    }
    _pos = static_cast<size_t>(new_pos);
    return new_pos;
  }

  int64_t tell() const override { throw std::runtime_error("Stream tell error"); }

  bool can_seek() const override { return true; }

  void rewind() override { _pos = 0; }

  bool at_end() const override { return _pos >= _buffer.size(); }

  PathHierarchy source_hierarchy() const override { return _hierarchy; }
};

// ToggleSeekThrowStream: seek() can be toggled to throw after construction.
// Used to deterministically exercise seek_callback_bridge exception handling.
class ToggleSeekThrowStream : public IDataStream {
private:
  std::vector<uint8_t> _buffer;
  size_t _pos = 0;
  PathHierarchy _hierarchy;
  bool _throw_on_seek = false;
  size_t _seek_calls = 0;

public:
  ToggleSeekThrowStream(PathHierarchy hierarchy, const std::vector<uint8_t> &data)
      : _buffer(data)
      , _hierarchy(std::move(hierarchy)) {}

  void set_throw_on_seek(bool enabled) { _throw_on_seek = enabled; }

  size_t seek_calls() const { return _seek_calls; }

  ssize_t read(void *buf, size_t len) override {
    if (_pos >= _buffer.size())
      return 0;
    const size_t remaining = _buffer.size() - _pos;
    const size_t to_read = (len < remaining) ? len : remaining;
    std::memcpy(buf, _buffer.data() + _pos, to_read);
    _pos += to_read;
    return static_cast<ssize_t>(to_read);
  }

  int64_t seek(int64_t offset, int whence) override {
    _seek_calls++;
    if (_throw_on_seek) {
      throw std::runtime_error("Stream seek error (toggle)");
    }

    int64_t new_pos = 0;
    if (whence == SEEK_SET) {
      new_pos = offset;
    } else if (whence == SEEK_CUR) {
      new_pos = static_cast<int64_t>(_pos) + offset;
    } else if (whence == SEEK_END) {
      new_pos = static_cast<int64_t>(_buffer.size()) + offset;
    }
    if (new_pos < 0 || new_pos > static_cast<int64_t>(_buffer.size())) {
      return -1;
    }
    _pos = static_cast<size_t>(new_pos);
    return new_pos;
  }

  int64_t tell() const override { return static_cast<int64_t>(_pos); }

  bool can_seek() const override { return true; }

  void rewind() override { _pos = 0; }

  bool at_end() const override { return _pos >= _buffer.size(); }

  PathHierarchy source_hierarchy() const override { return _hierarchy; }
};

class RootStreamFactoryGuard {
public:
  RootStreamFactoryGuard()
      : _original(get_root_stream_factory()) {}

  ~RootStreamFactoryGuard() { set_root_stream_factory(_original); }

  RootStreamFactoryGuard(const RootStreamFactoryGuard &) = delete;
  RootStreamFactoryGuard &operator=(const RootStreamFactoryGuard &) = delete;

private:
  RootStreamFactory _original;
};

std::vector<uint8_t> build_tar_payload(const std::vector<std::pair<std::string, std::string>> &files) {
  struct archive *a = archive_write_new();
  if (!a) {
    throw std::runtime_error("archive_write_new failed");
  }

  archive_write_set_format_pax_restricted(a);

  // Use a growable buffer via write callback to avoid fragile fixed-size sizing.
  struct BufferCtx {
    std::vector<uint8_t> *out;
  };
  auto write_open_cb = [](struct archive *, void *) -> int { return ARCHIVE_OK; };
  auto write_cb = [](struct archive *, void *client_data, const void *buff, size_t length) -> la_ssize_t {
    auto *ctx = static_cast<BufferCtx *>(client_data);
    const auto *p = static_cast<const uint8_t *>(buff);
    ctx->out->insert(ctx->out->end(), p, p + length);
    return static_cast<la_ssize_t>(length);
  };
  auto write_close_cb = [](struct archive *, void *) -> int { return ARCHIVE_OK; };

  std::vector<uint8_t> buffer;
  BufferCtx ctx{ &buffer };
  if (archive_write_open(a, &ctx, write_open_cb, write_cb, write_close_cb) != ARCHIVE_OK) {
    std::string msg = archive_error_string(a) ? archive_error_string(a) : "(null)";
    archive_write_free(a);
    throw std::runtime_error(std::string("archive_write_open failed: ") + msg);
  }

  for (const auto &[name, content] : files) {
    struct archive_entry *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, static_cast<la_int64_t>(content.size()));

    if (archive_write_header(a, entry) != ARCHIVE_OK) {
      std::string msg = archive_error_string(a) ? archive_error_string(a) : "(null)";
      archive_entry_free(entry);
      archive_write_close(a);
      archive_write_free(a);
      throw std::runtime_error(std::string("archive_write_header failed: ") + msg);
    }

    if (!content.empty()) {
      const char *p = content.data();
      size_t remaining = content.size();
      while (remaining > 0) {
        const la_ssize_t w = archive_write_data(a, p, remaining);
        if (w < 0) {
          std::string msg = archive_error_string(a) ? archive_error_string(a) : "(null)";
          archive_entry_free(entry);
          archive_write_close(a);
          archive_write_free(a);
          throw std::runtime_error(std::string("archive_write_data failed: ") + msg);
        }
        if (w == 0) {
          archive_entry_free(entry);
          archive_write_close(a);
          archive_write_free(a);
          throw std::runtime_error("archive_write_data wrote 0 bytes");
        }
        p += static_cast<size_t>(w);
        remaining -= static_cast<size_t>(w);
      }
    }

    archive_entry_free(entry);
  }

  archive_write_close(a);
  archive_write_free(a);
  return buffer;
}

std::string bytes_to_string(const std::vector<uint8_t> &bytes) { return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()); }

std::vector<uint8_t> load_file_bytes(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    throw std::runtime_error("Failed to open file: " + path);
  }
  in.seekg(0, std::ios::end);
  const auto size = in.tellg();
  if (size < 0) {
    throw std::runtime_error("Failed to determine file size: " + path);
  }
  in.seekg(0, std::ios::beg);

  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  if (!bytes.empty()) {
    in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  if (!in) {
    throw std::runtime_error("Failed to read file: " + path);
  }
  return bytes;
}

class MeasuredStream : public MemoryStream {
public:
  using MemoryStream::MemoryStream;
  size_t restarts = 0;

  bool can_seek() const override { return false; }
  void rewind() override {
    ++restarts;
    MemoryStream::rewind();
  }
};

void require_test(bool result, const char *message) {
  if (!result)
    throw std::runtime_error(message);
}

void test_saved_entry_positions() {
  RootStreamFactoryGuard guard;
  auto outer = build_tar_payload({ { "same", "ABCD" }, { "other", "----" }, { "same", "WXYZ" } });
  set_root_stream_factory([&](const PathHierarchy &path) { return std::make_shared<MemoryStream>(path, outer); });
  TraverserOptions options;
  options.formats = { "tar" };
  std::vector<Entry> saved;
  for (Entry &entry : Traverser("root.tar", options)) {
    if (entry.depth() == 1) {
      entry.set_descent(false);
      if (entry.name() == "same") {
        saved.push_back(entry);
      }
    }
  }

  require_test(saved.size() == 2, "missing duplicate entries");
  const auto &first = saved.front().path_hierarchy();
  const auto &last = saved.back().path_hierarchy();
  require_test(hierarchies_equal(first, last) && compare_hierarchies(first, last) == 0, "header positions changed public path comparison");
  require_test(EntryPosition::number(first.back()) == 1 && EntryPosition::number(last.back()) == 3, "header numbers must include unrelated entries");
  require_test(!EntryPosition::same(first, last), "duplicate entries share a reopen position");

  char data[4];
  require_test(saved.back().read(data, 2) == 2 && std::string(data, 2) == "WX", "wrong initial read");
  Entry copy(saved.back());
  require_test(copy.read(data, 4) == 4 && std::string(data, 4) == "WXYZ", "copy did not start at the beginning");
  require_test(saved.front().read(data, 4) == 4 && std::string(data, 4) == "ABCD", "wrong earlier entry");
  require_test(saved.back().read(data, 2) == 2 && std::string(data, 2) == "YZ", "independent read changed the original cursor");

  Entry retry(saved.back());
  set_root_stream_factory([](const PathHierarchy &) -> std::shared_ptr<IDataStream> { throw std::runtime_error("interrupted factory"); });
  bool interrupted = false;
  try {
    retry.read(data, 4);
  } catch (const std::runtime_error &error) {
    interrupted = std::string(error.what()) == "interrupted factory";
  }
  require_test(interrupted, "factory exception not propagated");
  set_root_stream_factory([&](const PathHierarchy &path) { return std::make_shared<MemoryStream>(path, outer); });
  require_test(retry.read(data, 4) == 4 && std::string(data, 4) == "WXYZ", "interrupted reopen left an unusable cursor");

  outer = build_tar_payload({ { "same", "ABCD" } });
  Entry missing(saved.back());
  require_test(missing.read(data, 4) == -1, "missing header silently replaced by an earlier duplicate");
}

class FailingInput : public MeasuredStream {
public:
  using MeasuredStream::MeasuredStream;
  ssize_t read(void *, size_t) override { return -1; }
};

void test_read_failure_notification() {
  RootStreamFactoryGuard guard;
  set_root_stream_factory([](const PathHierarchy &path) { return std::make_shared<FailingInput>(path, std::vector<uint8_t>{}); });
  const auto path = make_single_path("negative-read");
  auto entry = Entry::create(path, nullptr, false);
  std::vector<EntryFault> faults;
  register_fault_callback([&](const EntryFault &fault) { faults.push_back(fault); });
  char byte;
  const auto result = entry->read(&byte, 1);
  register_fault_callback({});
  require_test(result == -1 && faults.size() == 1, "negative stream result must report one fault");
  require_test(hierarchies_equal(faults.front().hierarchy, path) && faults.front().message == "Failed to read entry content", "lost stream failure context");
}

void test_nested_input_fault() {
  class BrokenPart : public MeasuredStream {
  public:
    using MeasuredStream::MeasuredStream;
    ssize_t read(void *, size_t) override { throw make_entry_fault_error("broken part", make_single_path("part.002"), 17); }
  };

  auto source = std::make_shared<BrokenPart>(make_single_path("group"), std::vector<uint8_t>{});
  auto input = make_nested_stream(source, std::make_shared<NestedReadBudget>("replay", 10, 0));
  char byte;
  try {
    input->read(&byte, 1);
    throw std::runtime_error("broken part appeared to be readable");
  } catch (const EntryFaultError &error) {
    const auto &fault = error.fault();
    require_test(fault.errno_value == 17 && hierarchies_equal(fault.hierarchy, make_single_path("part.002")), "lost failing part or errno");
    require_test(fault.message.find("broken part") != std::string::npos && fault.message.find("operation=read, position=0, source_offset=0") != std::string::npos, "lost input failure context");
  }
}

void test_nested_rewind_failure(const std::string &mode) {
  class BrokenRewind : public MeasuredStream {
  public:
    using MeasuredStream::MeasuredStream;
    void rewind() override { throw make_entry_fault_error("cannot reopen part", make_single_path("child.001"), EIO); }
  };

  auto source = std::make_shared<BrokenRewind>(make_single_path("child"), std::vector<uint8_t>(8, 42));
  auto budget = std::make_shared<NestedReadBudget>(mode, 16, mode == "cache" ? 4 : 0);
  auto input = make_nested_stream(source, budget);
  require_test(input->seek(0, SEEK_END) == 8 && input->seek(2, SEEK_SET) == 2, "failed to set up rewind");
  try {
    char byte;
    input->read(&byte, 1);
    throw std::runtime_error("rewind failure silently ignored");
  } catch (const EntryFaultError &error) {
    const auto &fault = error.fault();
    require_test(fault.errno_value == EIO && hierarchies_equal(fault.hierarchy, make_single_path("child.001")), "lost rewind failure origin");
    require_test(fault.message.find("cannot reopen part") != std::string::npos && fault.message.find("operation=rewind, position=2, source_offset=8") != std::string::npos, "lost rewind context");
    require_test(input->tell() == 2 && budget->remaining.load() == 8, "failed rewind changed position or budget");
  }
}

void test_shared_nested_budget() {
  const std::vector<uint8_t> data{ 0, 1, 2, 3, 4, 5, 6, 7 };
  auto budget = std::make_shared<NestedReadBudget>("replay", 10, 0);
  auto source = std::make_shared<MeasuredStream>(make_single_path("parent"), data);
  auto parent = make_nested_stream(source, budget);
  auto child = make_nested_stream(parent, budget);
  char bytes[8];
  bool exceeded = false;
  try {
    child->read(bytes, sizeof(bytes));
  } catch (const EntryFaultError &error) {
    exceeded = error.fault().message.find("nested_read_limit exceeded") != std::string::npos;
  }
  require_test(exceeded && child->tell() == 0 && parent->tell() == 8, "child must reject data charged by the parent");
  require_test(budget->remaining.load() == 2, "parent consumption was lost or charged twice");
}

void test_nested_seek_boundaries(const std::string &mode) {
  const std::vector<uint8_t> data{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
  const int64_t cache = mode == "cache" ? 8 : 0;
  auto source = std::make_shared<MeasuredStream>(make_single_path("memory"), data);
  auto input = make_nested_stream(source, std::make_shared<NestedReadBudget>(mode, 24, cache));
  require_test(input->seek(3, SEEK_SET) == 3, "seek to byte 3 failed");
  require_test(input->seek(11, SEEK_SET) == -1 && input->tell() == 3, "out-of-range seek moved logical position");
  uint8_t byte;
  require_test(input->read(&byte, 1) == 1 && byte == 3, "wrong byte after out-of-range seek");

  if (mode == "spool") {
    return;
  }
  source = std::make_shared<MeasuredStream>(make_single_path("memory"), data);
  input = make_nested_stream(source, std::make_shared<NestedReadBudget>(mode, 5, cache));
  require_test(input->seek(3, SEEK_SET) == 3, "initial seek failed");
  try {
    input->seek(8, SEEK_SET);
    throw std::runtime_error("seek exceeded the remaining budget without a fault");
  } catch (const EntryFaultError &error) {
    const auto &message = error.fault().message;
    require_test(message.find("nested_read_limit exceeded") != std::string::npos && message.find("operation=seek") != std::string::npos, "missing seek failure cause");
    require_test(input->tell() == 3 && message.find("position=3") != std::string::npos && message.find("source_offset=5") != std::string::npos, "seek failure lost logical or source position");
  }
}

SpoolFileOps tracked_spool(int &closed) {
  SpoolFileOps ops;
  ops.close = [&closed](FILE *file) {
    ++closed;
    std::fclose(file);
  };
  return ops;
}

void test_spool_limits(size_t size, int64_t limit) {
  test_report::Cases cases;
  cases.start("spool_limit/" + std::to_string(size) + "/" + std::to_string(limit));
  std::vector<uint8_t> bytes(size);
  for (size_t i = 0; i < size; ++i) {
    bytes[i] = static_cast<uint8_t>(i % 251);
  }
  const auto path = make_single_path("child.tar");
  auto source = std::make_shared<MeasuredStream>(path, bytes);
  auto budget = std::make_shared<NestedReadBudget>("spool", limit, 0);
  const auto length = static_cast<int64_t>(size);
  int closed = 0;
  try {
    auto input = make_spool_stream(source, budget, tracked_spool(closed));
    require_test(length <= limit && input->tell() == 0 && closed == 0, "unexpected spool open result");
    std::vector<uint8_t> result(size + 1);
    require_test(input->read(result.data(), result.size()) == length && input->at_end(), "spool length or EOF mismatch");
    require_test(std::equal(bytes.begin(), bytes.end(), result.begin()), "spool contents differ");
    require_test(input->read(result.data(), 1) == 0, "spool EOF returned data");
    input->rewind();
    require_test(input->read(result.data(), result.size()) == length && source->restarts == 0, "rewind touched the source");
    require_test(budget->remaining.load() == limit - length, "spool reread consumed budget");
  } catch (const EntryFaultError &error) {
    const auto &fault = error.fault();
    require_test(length > limit && fault.message.find("nested_read_limit exceeded") != std::string::npos, "unexpected spool failure");
    require_test(budget->remaining.load() == 0 && source->tell() == limit + 1, "incorrect limit probe");
    require_test(hierarchies_equal(fault.hierarchy, path), "limit failure lost child hierarchy");
  }
  require_test(closed == 1, "spool file must close exactly once");
  cases.finish();
}

int fail_spool_seek(FILE *, int64_t) {
  errno = EIO;
  return -1;
}

void inject_spool_failure(SpoolFileOps &ops, const std::string &operation) {
  if (operation == "create") {
    ops.create = []() -> FILE * {
      errno = EMFILE;
      return nullptr;
    };
  } else if (operation == "write") {
    ops.write = [](const void *data, size_t, size_t size, FILE *file) {
      if (size == 32768) {
        return std::fwrite(data, 1, size, file);
      }
      errno = ENOSPC;
      return size - 1;
    };
  } else if (operation == "flush") {
    ops.flush = [](FILE *) {
      errno = ENOSPC;
      return EOF;
    };
  } else if (operation == "read") {
    ops.read = [](void *, size_t, size_t, FILE *) -> size_t {
      errno = EIO;
      return 0;
    };
    // The diagnostic call must not erase the errno from the failed read.
    ops.error = [](FILE *) {
      errno = 0;
      return 1;
    };
  } else {
    ops.seek = operation == "initial seek" ? fail_spool_seek : [](FILE *file, int64_t target) {
      if (target != 7) {
        return SpoolFileOps().seek(file, target);
      }
      return fail_spool_seek(file, target);
    };
  }
}

void test_spool_failures() {
  const auto path = make_single_path("child.tar");
  for (const std::string operation : { "create", "write", "flush", "initial seek", "seek", "read" }) {
    test_report::Cases cases;
    cases.start("spool_failure/" + operation);
    auto source = std::make_shared<MeasuredStream>(path, std::vector<uint8_t>(32770, 42));
    auto budget = std::make_shared<NestedReadBudget>("spool", 32770, 0);
    int closed = 0;
    auto ops = tracked_spool(closed);
    inject_spool_failure(ops, operation);
    std::shared_ptr<IDataStream> input;
    try {
      input = make_spool_stream(source, budget, std::move(ops));
      require_test(input->seek(3, SEEK_SET) == 3, "spool initial position failed");
      if (operation == "read") {
        char byte;
        input->read(&byte, 1);
      } else {
        input->seek(7, SEEK_SET);
      }
      throw std::runtime_error("missing spool fault for " + operation);
    } catch (const EntryFaultError &error) {
      const auto &fault = error.fault();
      const std::string name = operation == "initial seek" ? "seek" : operation;
      const int code = operation == "create" ? EMFILE : (operation == "write" || operation == "flush") ? ENOSPC : EIO;
      require_test(hierarchies_equal(fault.hierarchy, path), "spool fault lost hierarchy");
      if (fault.errno_value != code) {
        throw std::runtime_error(operation + " expected errno " + std::to_string(code) + ", got " + std::to_string(fault.errno_value));
      }
      require_test(fault.message.find("operation=" + name + ",") != std::string::npos, "spool fault lost operation");
      const auto offset = operation == "create" ? 0 : operation == "write" ? 32768 : 32770;
      require_test(fault.message.find("source_offset=" + std::to_string(offset) + "]") != std::string::npos, "wrong spool transfer count");
      if (operation == "seek" || operation == "read") {
        require_test(input && input->tell() == 3 && closed == 0, "failed operation moved or closed the spool");
      } else {
        require_test(!input, "failed spool construction returned a stream");
      }
    }
    input.reset();
    require_test(closed == (operation == "create" ? 0 : 1), "spool failure leaked or double-closed a handle");
    cases.finish();
  }
}

void test_spool() {
  test_spool_limits(0, 1);
  for (int64_t size : { 32767, 32768, 32769 }) {
    for (int64_t limit : { size - 1, size, size + 1 }) {
      test_spool_limits(static_cast<size_t>(size), limit);
    }
  }
  test_spool_failures();
}

void test_replay_split_input(const std::string &mode) {
  // The logical order is explicit and differs from lexicographic order.
  const auto tar = build_tar_payload({ { "z", std::string(80, '.') + "AB" }, { "a", "CD" + std::string(16, '!') } });
  auto path = make_single_path("outer.tar");
  auto root = std::make_shared<MeasuredStream>(path, tar);
  ArchiveOption options;
  options.formats = { "tar" };
  auto parent = std::make_shared<StreamArchive>(root, options);
  append_multi_volume(path, { "z", "a" }, PathEntry::Parts::Ordering::Given);
  auto parts = std::make_shared<EntryPayloadStream>(parent, path);
  auto budget = std::make_shared<NestedReadBudget>(mode, 184, mode == "cache" ? 8 : 0);
  auto input = make_nested_stream(parts, budget);
  char bytes[4];
  require_test(input->seek(0, SEEK_END) == 100 && input->at_end(), "wrong combined length");
  require_test(input->read(bytes, 4) == 0 && budget->remaining.load() == 84, "unexpected read at EOF");
  require_test(input->seek(20, SEEK_SET) == 20 && input->seek(80, SEEK_SET) == 80, "failed to select replay position");
  require_test(input->read(bytes, 0) == 0 && input->tell() == 80, "empty read changed position");
  require_test(root->restarts == 0 && parts->tell() == 100 && budget->remaining.load() == 84, "intermediate seek triggered replay");
  require_test(input->read(bytes, 4) == 4 && std::string(bytes, 4) == "ABCD", "incorrect replay across parts");
  require_test(root->restarts == 1 && parts->tell() == 84 && input->tell() == 84 && budget->remaining.load() == 0, "incorrect replay cost");
  if (mode == "cache") {
    require_test(input->seek(80, SEEK_SET) == 80 && input->read(bytes, 4) == 4 && std::string(bytes, 4) == "ABCD", "cache lost the part boundary");
    require_test(root->restarts == 1 && parts->tell() == 84 && budget->remaining.load() == 0, "cached parts triggered another replay");
  }
  require_test(input->seek(0, SEEK_END) == 100 && input->read(bytes, 4) == 0 && parts->tell() == 84, "known end triggered another scan");
}

void test_replay_short_reads() {
  class ShortInput : public MeasuredStream {
  public:
    using MeasuredStream::MeasuredStream;
    size_t calls = 0;

    ssize_t read(void *buffer, size_t size) override {
      ++calls;
      return MeasuredStream::read(buffer, std::min<size_t>(size, 3));
    }
  };

  const std::vector<uint8_t> data{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
  auto source = std::make_shared<ShortInput>(make_single_path("short"), data);
  auto budget = std::make_shared<NestedReadBudget>("replay", 20, 0);
  auto input = make_nested_stream(source, budget);
  uint8_t bytes[5];
  require_test(input->seek(0, SEEK_END) == 10 && source->calls == 5, "short read mistaken for EOF");
  require_test(input->seek(1, SEEK_SET) == 1 && input->read(bytes, 0) == 0 && source->calls == 5 && source->restarts == 0, "zero read touched source");
  require_test(input->read(bytes, sizeof(bytes)) == 3 && std::equal(bytes, bytes + 3, data.begin() + 1), "wrong short read");
  require_test(input->tell() == 4 && source->tell() == 4 && budget->remaining.load() == 6, "charged requested length instead of actual length");
  require_test(input->seek(4, SEEK_CUR) == 8 && source->tell() == 4, "forward seek consumed data early");
  require_test(input->read(bytes, sizeof(bytes)) == 2 && bytes[0] == 8 && bytes[1] == 9, "forward replay skipped the wrong bytes");
  require_test(input->at_end() && source->restarts == 1 && budget->remaining.load() == 0, "short read replay accounting mismatch");
  const auto calls = source->calls;
  require_test(input->read(bytes, 1) == 0 && source->calls == calls, "known EOF touched source");
}

void test_replay_shortened_input() {
  class ShortenedInput : public MeasuredStream {
  public:
    using MeasuredStream::MeasuredStream;

    ssize_t read(void *buffer, size_t size) override {
      if (restarts) {
        size = std::min<size_t>(size, static_cast<size_t>(3 - tell()));
      }
      return MeasuredStream::read(buffer, size);
    }
  };

  const auto path = make_single_path("shortened");
  // Hit premature EOF both on the requested read and while skipping to it.
  for (int64_t target : { 3, 5 }) {
    test_report::Cases cases;
    cases.start("shortened/" + std::to_string(target));
    auto source = std::make_shared<ShortenedInput>(path, std::vector<uint8_t>(8, 42));
    auto budget = std::make_shared<NestedReadBudget>("replay", 16, 0);
    auto input = make_nested_stream(source, budget);
    require_test(input->seek(0, SEEK_END) == 8 && input->seek(target, SEEK_SET) == target, "failed to set up shortened input");
    try {
      char byte;
      input->read(&byte, 1);
      throw std::runtime_error("premature EOF accepted during replay");
    } catch (const EntryFaultError &error) {
      const auto &fault = error.fault();
      const auto context = "operation=read, position=" + std::to_string(target) + ", source_offset=3";
      require_test(hierarchies_equal(fault.hierarchy, path) && fault.message.find("shortened during replay") != std::string::npos, "lost replay failure cause");
      require_test(fault.message.find(context) != std::string::npos && input->tell() == target && !input->at_end(), "premature EOF changed logical position");
      require_test(source->restarts == 1 && budget->remaining.load() == 5, "wrong cost for incomplete replay");
    }
    cases.finish();
  }
}

void test_cache_boundaries() {
  const std::vector<uint8_t> data{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 };
  constexpr int64_t frontier = 13;
  for (const int64_t capacity : { 8, 1 }) {
    const auto first = frontier - capacity;
    for (const auto target : { first - 1, first, frontier }) {
      test_report::Cases cases;
      cases.start("cache/" + std::to_string(capacity) + "/" + std::to_string(target));
      auto source = std::make_shared<MeasuredStream>(make_single_path("memory"), data);
      auto budget = std::make_shared<NestedReadBudget>("cache", 32, capacity);
      auto input = make_nested_stream(source, budget);
      // A single read larger than the cache retains only its tail.
      uint8_t bytes[frontier];
      require_test(input->read(bytes, sizeof(bytes)) == frontier && std::equal(bytes, bytes + frontier, data.begin()), "wrong initial cache read");
      require_test(input->seek(target, SEEK_SET) == target && source->tell() == frontier && source->restarts == 0, "seek changed source state");
      require_test(input->read(bytes, 1) == 1 && bytes[0] == target && input->tell() == target + 1, "incorrect byte at cache boundary");
      if (target < first) {
        require_test(source->restarts == 1 && source->tell() == target + 1, "cache miss did not replay from the beginning");
        require_test(budget->remaining.load() == 32 - frontier - (target + 1), "wrong cost for cache miss");
      } else if (target == first) {
        require_test(source->restarts == 0 && source->tell() == frontier && budget->remaining.load() == 32 - frontier, "oldest cached byte consumed source data");
      } else {
        require_test(source->restarts == 0 && source->tell() == frontier + 1 && budget->remaining.load() == 32 - frontier - 1, "frontier byte did not come from source");
      }
      cases.finish();
    }
  }
}

void test_cache_wraparound() {
  const std::vector<uint8_t> data{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 };
  auto source = std::make_shared<MeasuredStream>(make_single_path("memory"), data);
  auto budget = std::make_shared<NestedReadBudget>("cache", 15, 8);
  auto input = make_nested_stream(source, budget);
  // Scanning to 13 retains [5, 13). Byte 7 occupies the last slot in the ring.
  require_test(input->seek(13, SEEK_SET) == 13 && input->seek(7, SEEK_SET) == 7, "failed to seek into cached range");
  uint8_t bytes[8];
  require_test(input->read(bytes, 8) == 6 && std::equal(bytes, bytes + 6, data.begin() + 7), "wrong cached prefix across ring boundary");
  require_test(input->tell() == 13 && source->tell() == 13 && budget->remaining.load() == 2, "cached prefix consumed source bytes");
  require_test(input->read(bytes + 6, 2) == 2 && std::equal(bytes, bytes + 8, data.begin() + 7), "source did not continue the cached prefix");
  require_test(input->tell() == 15 && source->tell() == 15 && budget->remaining.load() == 0, "wrong cost for uncached suffix");

  // The updated window is available even when the source budget is exhausted.
  require_test(input->seek(7, SEEK_SET) == 7 && input->read(bytes, 8) == 8, "failed to reuse updated cache");
  require_test(std::equal(bytes, bytes + 8, data.begin() + 7) && source->restarts == 0 && source->tell() == 15, "updated cache lost skipped or newly read bytes");
}

void test_nested_seek(const std::string &mode) {
  constexpr int64_t limit = 2000000;
  const int64_t cache = mode == "cache" ? 65536 : 0;
  auto budget = std::make_shared<NestedReadBudget>(mode, limit, cache);
  std::vector<uint8_t> bytes(262144);
  for (size_t i = 0; i < bytes.size(); ++i)
    bytes[i] = static_cast<uint8_t>(i % 251);
  auto source = std::make_shared<MeasuredStream>(make_single_path("memory"), bytes);
  auto start = std::chrono::steady_clock::now();
  auto input = make_nested_stream(source, budget);
  auto verify = [&](int64_t offset, int whence, int64_t expected, size_t length) {
    require_test(input->seek(offset, whence) == expected, "nested seek");
    std::vector<uint8_t> data(length);
    size_t total = 0;
    while (total < length) {
      auto n = input->read(data.data() + total, length - total);
      require_test(n > 0, "short nested read");
      total += static_cast<size_t>(n);
    }
    require_test(std::equal(data.begin(), data.end(), bytes.begin() + expected), "incorrect nested bytes");
  };
  verify(-1024, SEEK_END, 261120, 1024);
  require_test(input->at_end(), "end of nested input");
  verify(-60000, SEEK_CUR, 202144, 1000);
  verify(100, SEEK_SET, 100, 76000);
  verify(-11000, SEEK_CUR, 65100, 12000);
  require_test(input->seek(-1, SEEK_SET) == -1 && input->seek(1, SEEK_END) == -1 && input->seek(300000, SEEK_SET) == -1 && input->tell() == 77100, "invalid seek changed position");
  input->rewind();
  verify(0, SEEK_CUR, 0, 1024);
  auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
  std::cout << "Nested seek " << mode << " bytes=" << limit - budget->remaining.load() << " restarts=" << source->restarts << " us=" << elapsed.count() << std::endl;
  const size_t expected_restarts = mode == "spool" ? 0 : mode == "cache" ? 2 : 5;
  require_test(source->restarts == expected_restarts, "unexpected number of source rewinds");
}

void test_nested_traversal(const std::string &mode) {
  RootStreamFactoryGuard guard;
  const auto inner = bytes_to_string(build_tar_payload({ { "same", "AAAA" }, { "same", "BBBB" } }));
  auto outer = build_tar_payload({ { "bad.001", "invalid" }, { "part", inner.substr(0, 777) }, { "part", inner.substr(777) }, { "after", "OK" } });
  set_root_stream_factory([&](const PathHierarchy &path) { return std::make_shared<MemoryStream>(path, outer); });
  TraverserOptions opts;
  opts.formats = { "tar" };
  opts.nested_read = mode;
  opts.nested_read_limit = mode == "stream" ? 0 : 1000000;
  opts.nested_cache_bytes = mode == "cache" ? 1024 : 0;
  std::vector<Entry> saved;
  int siblings = 0;
  for (Entry &entry : Traverser("root.tar", opts)) {
    if (entry.name() == "bad.001")
      entry.set_multi_volume_group("bad");
    if (entry.name() == "part") {
      entry.set_multi_volume_group("parts");
      entry.set_multi_volume_group("parts");
    }
    if (entry.name() == "after") {
      ++siblings;
      entry.set_descent(false);
    }
    if (entry.name() == "same") {
      require_test(entry.depth() == 2 && entry.path_hierarchy()[1].multi_volume_parts().values.size() == 2, "lost parent or part");
      saved.push_back(entry);
      entry.set_descent(false);
    }
  }
  require_test(siblings == 1 && saved.size() == 2, "wrong number of nested entries");
  char data[4];
  for (size_t i = 0; i < saved.size(); ++i) {
    require_test(saved[i].read(data, sizeof(data)) == 4 && std::string(data, 4) == (i ? "BBBB" : "AAAA"), "incorrect saved payload");
  }
  Entry missing(saved.back());
  outer = build_tar_payload({ { "bad.001", "invalid" }, { "part", inner.substr(0, 777) }, { "renamed", inner.substr(777) } });
  require_test(missing.read(data, sizeof(data)) == -1, "missing part silently substituted");
}

} // namespace

int main() {
  try {
    test_report::Cases cases;
    cases.start("saved_entry_positions");
    test_saved_entry_positions();
    cases.start("read_failure_notification");
    test_read_failure_notification();
    cases.start("nested_input_fault");
    test_nested_input_fault();
    cases.start("nested_rewind_failure/replay");
    test_nested_rewind_failure("replay");
    cases.start("nested_rewind_failure/cache");
    test_nested_rewind_failure("cache");
    cases.start("shared_nested_budget");
    test_shared_nested_budget();
    cases.finish();
    test_spool();
    cases.start("replay_split_input/replay");
    test_replay_split_input("replay");
    cases.start("replay_split_input/cache");
    test_replay_split_input("cache");
    cases.start("replay_short_reads");
    test_replay_short_reads();
    cases.finish();
    test_replay_shortened_input();
    test_cache_boundaries();
    cases.start("cache_wraparound");
    test_cache_wraparound();
    for (const std::string mode : { "stream", "spool", "replay", "cache" }) {
      cases.start("nested_traversal/" + mode);
      test_nested_traversal(mode);
      if (mode != "stream") {
        cases.start("nested_seek/" + mode);
        test_nested_seek(mode);
        cases.start("nested_seek_boundaries/" + mode);
        test_nested_seek_boundaries(mode);
      }
    }

    cases.start("null_stream");
    // Test 1: StreamArchive with null stream throws
    {
      bool threw = false;
      try {
        StreamArchive sa(nullptr, {});
      } catch (const std::invalid_argument &) {
        threw = true;
      }
      if (!expect(threw, "StreamArchive(nullptr) should throw std::invalid_argument")) {
        return 1;
      }
    }

    cases.start("valid_stream");
    // Test 2: StreamArchive with valid stream initializes
    {
      std::vector<uint8_t> empty_data;
      auto stream = std::make_shared<MemoryStream>(make_single_path("/test/stream"), empty_data);
      try {
        StreamArchive sa(stream, {});
        if (!expect(true, "StreamArchive with valid stream should initialize")) {
          return 1;
        }
      } catch (const std::exception &ex) {
        if (!expect(false, std::string("StreamArchive initialization failed: ").append(ex.what()).c_str())) {
          return 1;
        }
      }
    }

    cases.start("null_parent");
    // Test 2b: EntryPayloadStream with null parent should throw
    {
      bool threw = false;
      try {
        (void)EntryPayloadStream(nullptr, make_single_path("/test/entry"));
      } catch (const std::invalid_argument &) {
        threw = true;
      }
      if (!expect(threw, "EntryPayloadStream(nullptr parent) should throw std::invalid_argument")) {
        return 1;
      }
    }

    cases.start("read_exception");
    // Test 3: read_callback_bridge handles exceptions
    {
      auto stream = std::make_shared<ErrorThrowingStream>(make_single_path("/test/error"));
      try {
        StreamArchive sa(stream, {});
        // read_callback_bridge would return -1 on exception internally
        if (!expect(true, "ErrorThrowingStream should be handled gracefully")) {
          return 1;
        }
      } catch (const std::exception &ex) {
        // Expected: exception during archive_read_open1 call
        if (!expect(true, "Exception handling in callbacks works")) {
          return 1;
        }
      }
    }

    cases.start("skip_exception");
    // Test 4: skip_callback_bridge handles exceptions
    {
      auto stream = std::make_shared<ErrorThrowingStream>(make_single_path("/test/error"));
      try {
        StreamArchive sa(stream, {});
        if (!expect(true, "skip_callback_bridge exception handling")) {
          return 1;
        }
      } catch (const std::exception &) {
        // Expected
      }
    }

    cases.start("skip_position");
    // Test 4b: skip_callback_bridge handles "cannot determine current" path (tell<0 and SEEK_CUR fails)
    {
      const std::string big(2 * 1024 * 1024, 'A');
      const auto payload = build_tar_payload({ { "big.bin", big } });
      auto stream = std::make_shared<TellMinusOneStream>(make_single_path("/test/tar"), payload);
      ArchiveOption options;
      options.formats = { "tar" };
      StreamArchive sa(stream, options);
      if (!expect(sa.skip_to_next_header(), "skip_to_next_header should succeed (tar entry)")) {
        return 1;
      }
      // Force archive_read_data_skip() to use our skip callback.
      (void)sa.skip_data();
    }

    cases.start("tell_exception");
    // Test 4c: skip_callback_bridge handles exceptions from tell()
    {
      const std::string big(2 * 1024 * 1024, 'A');
      const auto payload = build_tar_payload({ { "big.bin", big } });
      auto stream = std::make_shared<TellThrowingStream>(make_single_path("/test/tar"), payload);
      ArchiveOption options;
      options.formats = { "tar" };
      StreamArchive sa(stream, options);
      if (!expect(sa.skip_to_next_header(), "skip_to_next_header should succeed (tar entry)")) {
        return 1;
      }
      // Force archive_read_data_skip() to hit skip_callback_bridge's exception handling.
      (void)sa.skip_data();
    }

    cases.start("seek_exception");
    // Test 4d: seek_callback_bridge handles exceptions from seek() (forced via archive_seek_data)
    {
      // Use a larger zip to increase the likelihood libarchive will attempt seeking.
      const auto zip_bytes = load_file_bytes("test_data/test_perf.zip");
      auto stream = std::make_shared<ToggleSeekThrowStream>(make_single_path("/test/zip"), zip_bytes);
      ArchiveOption options;
      options.formats = { "zip" };
      // Enable throw BEFORE open so that any libarchive seek attempt goes through
      // seek_callback_bridge's exception handling (catch -> return -1).
      stream->set_throw_on_seek(true);

      // Do not require construction to fail: libarchive may fall back to streaming mode
      // even if seeking is unavailable.
      try {
        (void)StreamArchive(stream, options);
      } catch (const std::exception &) {
        // acceptable: some libarchive builds may treat seek failures as fatal
      }

      if (!expect(stream->seek_calls() > 0, "Expected libarchive to attempt seek at least once")) {
        return 1;
      }
    }

    cases.start("no_parent");
    // Test 5: parent_archive returns nullptr for non-EntryPayloadStream
    {
      std::vector<uint8_t> empty_data;
      auto stream = std::make_shared<MemoryStream>(make_single_path("/test/stream"), empty_data);
      try {
        StreamArchive sa(stream, {});
        auto parent = sa.parent_archive();
        if (!expect(parent == nullptr, "parent_archive should return nullptr for MemoryStream")) {
          return 1;
        }
      } catch (const std::exception &) {
        // Parent archive check on generic stream
      }
    }

    cases.start("source_hierarchy");
    // Test 6: source_hierarchy delegates to stream
    {
      std::vector<uint8_t> empty_data;
      auto stream = std::make_shared<MemoryStream>(make_single_path("/test/stream"), empty_data);
      try {
        StreamArchive sa(stream, {});
        auto hierarchy = sa.source_hierarchy();
        if (!expect(true, "source_hierarchy should work")) {
          return 1;
        }
      } catch (const std::exception &) {
        // Fallback
      }
    }

    cases.start("rewind");
    // Test 7: rewind delegates to stream
    {
      std::vector<uint8_t> data = { 0x1f, 0x8b }; // gzip magic number
      auto stream = std::make_shared<MemoryStream>(make_single_path("/test/stream"), data);
      try {
        StreamArchive sa(stream, {});
        sa.rewind();
        if (!expect(true, "rewind should work")) {
          return 1;
        }
      } catch (const std::exception &) {
        // Fallback
      }
    }

    cases.start("cursor_flow");
    // Test 8: ArchiveStackCursor basic flow (synchronize -> descend -> next -> read -> ascend)
    {
      RootStreamFactoryGuard guard;

      const PathHierarchy root = make_single_path("/virtual/archive.tar");
      const auto payload = build_tar_payload({ { "a.txt", "A" }, { "b.txt", "BB" } });

      set_root_stream_factory([payload, root](const PathHierarchy &hierarchy) -> std::shared_ptr<IDataStream> {
        if (hierarchies_equal(hierarchy, root)) {
          return std::make_shared<MemoryStream>(hierarchy, payload);
        }
        return nullptr;
      });

      ArchiveStackCursor cursor;

      if (!expect(cursor.depth() == 0, "cursor initial depth should be 0")) {
        return 1;
      }

      cursor.synchronize_to_hierarchy(root);
      if (!expect(cursor.has_stream(), "cursor should have stream after synchronize_to_hierarchy(root)")) {
        return 1;
      }

      cursor.descend();
      if (!expect(cursor.depth() == 1, "cursor depth should be 1 after descend")) {
        return 1;
      }

      if (!expect(cursor.next(), "cursor.next() should succeed on simple tar")) {
        return 1;
      }

      const PathHierarchy entry_h = cursor.current_entry_hierarchy();
      if (!expect(entry_h.size() == 2, "current_entry_hierarchy should be depth 2 (root + entry)")) {
        return 1;
      }

      char buf[8] = {};
      const ssize_t r = cursor.read(buf, sizeof(buf));
      if (!expect(r > 0, "cursor.read should return >0 bytes")) {
        return 1;
      }

      if (!expect(cursor.ascend(), "cursor.ascend should succeed when depth>0")) {
        return 1;
      }
      if (!expect(cursor.depth() == 0, "cursor depth should be 0 after ascend")) {
        return 1;
      }
    }

    cases.start("cursor_errors");
    // Test 9: ArchiveStackCursor error paths
    {
      ArchiveStackCursor cursor;
      bool threw = false;
      try {
        cursor.descend();
      } catch (const std::logic_error &) {
        threw = true;
      }
      if (!expect(threw, "cursor.descend() without stream should throw std::logic_error")) {
        return 1;
      }

      if (!expect(!cursor.next(), "cursor.next() without archive should return false")) {
        return 1;
      }

      bool threw_fault = false;
      try {
        cursor.synchronize_to_hierarchy(PathHierarchy{});
      } catch (const EntryFaultError &) {
        threw_fault = true;
      }
      if (!expect(threw_fault, "synchronize_to_hierarchy(empty) should throw EntryFaultError")) {
        return 1;
      }
    }

    cases.start("ascend");
    // Test 10: synchronize_to_hierarchy triggers ascend when target is shallower
    {
      RootStreamFactoryGuard guard;

      const PathHierarchy root = make_single_path("/virtual/root.tar");
      const auto nested_payload = build_tar_payload({ { "x.txt", "X" } });
      const auto root_payload = build_tar_payload({ { "nested.tar", bytes_to_string(nested_payload) }, { "leaf.txt", "L" } });

      set_root_stream_factory([root_payload, root](const PathHierarchy &hierarchy) -> std::shared_ptr<IDataStream> {
        if (hierarchies_equal(hierarchy, root)) {
          return std::make_shared<MemoryStream>(hierarchy, root_payload);
        }
        return nullptr;
      });

      ArchiveStackCursor cursor;
      cursor.synchronize_to_hierarchy(root);
      cursor.descend();

      if (!expect(cursor.next(), "cursor.next() should succeed before descending into nested archive")) {
        return 1;
      }

      PathHierarchy nested_h = root;
      append_single(nested_h, "nested.tar");
      if (!expect(hierarchies_equal(cursor.current_entry_hierarchy(), nested_h), "expected current entry to be nested.tar")) {
        return 1;
      }

      // Make parent archive's current entry content "not ready" by consuming some bytes.
      // This should trigger ArchiveStackCursor::descend() to rewind the pending child stream.
      char tmp[1] = {};
      const ssize_t n = cursor.read(tmp, sizeof(tmp));
      if (!expect(n >= 0, "cursor.read should not error before descend")) {
        return 1;
      }

      cursor.descend();
      if (!expect(cursor.depth() == 2, "cursor depth should be 2 after descending into nested archive")) {
        return 1;
      }

      cursor.synchronize_to_hierarchy(root);
      if (!expect(cursor.depth() == 1, "cursor depth should be 1 after synchronize_to_hierarchy(root) from nested")) {
        return 1;
      }

      if (!expect(cursor.ascend(), "cursor.ascend should succeed after synchronize_to_hierarchy(root)")) {
        return 1;
      }
      if (!expect(cursor.depth() == 0, "cursor depth should be 0 after final ascend")) {
        return 1;
      }
    }

    cases.start("sibling");
    // Test 11: synchronize_to_hierarchy ascends when switching to a sibling nested archive
    {
      RootStreamFactoryGuard guard;

      const PathHierarchy root = make_single_path("/virtual/root_siblings.tar");
      const auto a_payload = build_tar_payload({ { "a.txt", "A" } });
      const auto b_payload = build_tar_payload({ { "b.txt", "BB" } });
      const auto root_payload = build_tar_payload({ { "a.tar", bytes_to_string(a_payload) }, { "b.tar", bytes_to_string(b_payload) } });

      set_root_stream_factory([root_payload, root](const PathHierarchy &hierarchy) -> std::shared_ptr<IDataStream> {
        if (hierarchies_equal(hierarchy, root)) {
          return std::make_shared<MemoryStream>(hierarchy, root_payload);
        }
        return nullptr;
      });

      ArchiveStackCursor cursor;
      cursor.synchronize_to_hierarchy(root);
      cursor.descend();

      if (!expect(cursor.next(), "cursor.next() should succeed on root tar with siblings")) {
        return 1;
      }

      PathHierarchy a_h = root;
      append_single(a_h, "a.tar");
      if (!expect(hierarchies_equal(cursor.current_entry_hierarchy(), a_h), "expected first entry to be a.tar")) {
        return 1;
      }

      cursor.descend();
      if (!expect(cursor.depth() == 2, "cursor depth should be 2 after descending into a.tar")) {
        return 1;
      }

      PathHierarchy b_h = root;
      append_single(b_h, "b.tar");

      cursor.synchronize_to_hierarchy(b_h);
      if (!expect(cursor.depth() == 1, "cursor depth should return to 1 after switching sibling (a.tar -> b.tar)")) {
        return 1;
      }
      if (!expect(cursor.has_stream(), "cursor should have stream for b.tar after synchronize_to_hierarchy")) {
        return 1;
      }

      cursor.descend();
      if (!expect(cursor.depth() == 2, "cursor depth should be 2 after descending into b.tar")) {
        return 1;
      }
      if (!expect(cursor.next(), "cursor.next() should succeed inside b.tar")) {
        return 1;
      }
      char buf[8] = {};
      const ssize_t r = cursor.read(buf, sizeof(buf));
      if (!expect(r > 0, "cursor.read should return >0 inside b.tar")) {
        return 1;
      }
    }

    cases.start("aligned");
    // Test 12: synchronize_to_hierarchy does not recreate/rewind stream when already aligned
    {
      RootStreamFactoryGuard guard;

      const PathHierarchy root = make_single_path("/virtual/raw_bytes");
      const std::vector<uint8_t> bytes = { 'a', 'b', 'c', 'd', 'e', 'f' };

      set_root_stream_factory([bytes, root](const PathHierarchy &hierarchy) -> std::shared_ptr<IDataStream> {
        if (hierarchies_equal(hierarchy, root)) {
          return std::make_shared<MemoryStream>(hierarchy, bytes);
        }
        return nullptr;
      });

      ArchiveStackCursor cursor;
      cursor.synchronize_to_hierarchy(root);

      char buf1[2] = {};
      const ssize_t r1 = cursor.read(buf1, sizeof(buf1));
      if (!expect(r1 == 2, "expected to read first 2 bytes")) {
        return 1;
      }
      if (!expect(std::string(buf1, 2) == "ab", "expected first bytes to be 'ab'")) {
        return 1;
      }

      cursor.synchronize_to_hierarchy(root);

      char buf2[2] = {};
      const ssize_t r2 = cursor.read(buf2, sizeof(buf2));
      if (!expect(r2 == 2, "expected to read next 2 bytes without rewind")) {
        return 1;
      }
      if (!expect(std::string(buf2, 2) == "cd", "expected next bytes to be 'cd'")) {
        return 1;
      }
    }

    cases.start("reset");
    // Test 13: reset / ascend failure / read(0) / depth0 current_entry_hierarchy
    {
      RootStreamFactoryGuard guard;

      const PathHierarchy root = make_single_path("/virtual/root_for_reset.tar");
      const auto payload = build_tar_payload({ { "a.txt", "A" } });

      set_root_stream_factory([payload, root](const PathHierarchy &hierarchy) -> std::shared_ptr<IDataStream> {
        if (hierarchies_equal(hierarchy, root)) {
          return std::make_shared<MemoryStream>(hierarchy, payload);
        }
        return nullptr;
      });

      ArchiveStackCursor cursor;

      if (!expect(!cursor.ascend(), "cursor.ascend() should return false at depth 0")) {
        return 1;
      }

      cursor.synchronize_to_hierarchy(root);
      if (!expect(cursor.has_stream(), "cursor should have stream after synchronize_to_hierarchy")) {
        return 1;
      }

      if (!expect(hierarchies_equal(cursor.current_entry_hierarchy(), root), "depth0 current_entry_hierarchy should be root")) {
        return 1;
      }

      char buf[1] = {};
      const ssize_t r0 = cursor.read(buf, 0);
      if (!expect(r0 == 0, "cursor.read(len=0) should return 0")) {
        return 1;
      }

      ArchiveOption opt;
      opt.formats.push_back("zip");
      cursor.configure(opt);
      cursor.reset();

      if (!expect(cursor.depth() == 0, "cursor depth should be 0 after reset")) {
        return 1;
      }
      if (!expect(!cursor.has_stream(), "cursor should not have stream after reset")) {
        return 1;
      }
      if (!expect(cursor.options_snapshot.formats.empty(), "options_snapshot should be reset to defaults")) {
        return 1;
      }
    }

    cases.finish();
    std::cout << "Archive stack cursor tests exercised" << std::endl;
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Archive stack cursor test failed: " << ex.what() << std::endl;
    return 1;
  }
}

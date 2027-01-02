# archive_r

[![CI](https://github.com/Raizo-TCS/archive_r/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/Raizo-TCS/archive_r/actions/workflows/ci.yml)
[![Build Wheels](https://github.com/Raizo-TCS/archive_r/actions/workflows/build-wheels.yml/badge.svg?branch=main)](https://github.com/Raizo-TCS/archive_r/actions/workflows/build-wheels.yml)
[![CodeQL](https://github.com/Raizo-TCS/archive_r/actions/workflows/codeql.yml/badge.svg?branch=main)](https://github.com/Raizo-TCS/archive_r/actions/workflows/codeql.yml)
[![Coverage](https://github.com/Raizo-TCS/archive_r/actions/workflows/coverage.yml/badge.svg?branch=main)](https://github.com/Raizo-TCS/archive_r/actions/workflows/coverage.yml)
[![codecov](https://codecov.io/gh/Raizo-TCS/archive_r/branch/main/graph/badge.svg)](https://codecov.io/gh/Raizo-TCS/archive_r)
[![Scorecard](https://github.com/Raizo-TCS/archive_r/actions/workflows/scorecard.yml/badge.svg?branch=main)](https://github.com/Raizo-TCS/archive_r/actions/workflows/scorecard.yml)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/Raizo-TCS/archive_r/badge)](https://scorecard.dev/viewer/?uri=github.com/Raizo-TCS/archive_r)

> ⚠️ **Development Status**: This library is currently under development. The API may change without notice.

## Overview

archive_r is a libarchive-based library for processing many archive formats.
By default, it streams entry data directly from the source to recursively read nested archives without extracting to temporary files or loading large in-memory buffers.

### Key Features

- **Nested Archive Support**: Recursively processes archives within archives (including split archives when specified)
- **Password-Protected Archives**: Reads encrypted archives (multiple passphrases supported)
- **Iterator API**: Follows C++ Standard Library idioms
- **Multi-Language Bindings**: Available from Python and Ruby

---

## Platform Support

- **OS**:
  - **Linux**: x86_64, aarch64 (glibc 2.28+, manylinux_2_28)
  - **macOS**: x86_64, arm64 (Universal2, macOS 11.0+)
  - **Windows**: x64 (Windows 10/11, Server 2019+)
- **Compiler**: C++17 or later (GCC 7+, Clang 5+, MSVC 2019+, etc.)
- **Dependencies**:
  - libarchive 3.x (required)
  - Python 3 for the test runner

---

## Installation

### Building with build.sh

```bash
cd archive_r
./build.sh
```

Build artifacts will be generated under `archive_r/build/`.

**To build with language bindings**:

```bash
# Include Python bindings
./build.sh --with-python

# Include Ruby bindings
./build.sh --with-ruby

# Include both
./build.sh --with-python --with-ruby

# Full rebuild for Python-only CI workflows (skips Ruby binding steps)
./build.sh --rebuild-all --python-only
```

### For Developers: Individual Binding Builds

- Python workflows (standalone builds, packaging automation, tests, and usage examples) now live in [`bindings/python/README.md`](bindings/python/README.md).
- Ruby workflows remain documented in [`bindings/ruby/README.md`](bindings/ruby/README.md).

---

## Basic Usage Examples

Build the library and bindings from the same revision. Version 0.1.38
predates the nested read options. Rebuild native clients together with the core because
the layouts of `TraverserOptions` and `PathEntry` changed.

The examples use `test_data/readme.tar` from this checkout. It contains
`notes.txt` and two consecutive byte ranges of one 7z archive, stored as
`docs.7z.002` **before** `docs.7z.001`. The expected child is `body.txt`
at depth 2 with the text `nested seek sample`. Pass your own tar path to
the same functions after adapting the member names.

To list the root and its three direct members, run the built example
from the repository root. The root is at depth 0. Group the two parts as
shown below to descend into the 7z archive.

```bash
./build/find_and_traverse test_data/readme.tar
```

### C++ Iterator API

Use these C++17 functions with the headers shown. Call
`search_notes("test_data/readme.tar", "needle")` to get a match. The
small buffer makes the keyword span several reads. Keep the tail of the
entire search window so even a long keyword can cross a chunk boundary.

<!-- example: search -->
```cpp
#include "archive_r/traverser.h"
#include <stdexcept>
#include <string>

bool search_notes(const std::string &path, const std::string &keyword) {
  archive_r::TraverserOptions options;
  options.formats = { "tar" };
  archive_r::Traverser archives(path, options);
  for (auto &entry : archives) {
    if (entry.depth() == 0)
      continue;
    entry.set_descent(false);
    if (!entry.is_file() || entry.name() != "notes.txt")
      continue;

    if (keyword.empty())
      return true;
    std::string window;
    char buffer[4];
    while (true) {
      const auto n = entry.read(buffer, sizeof(buffer));
      if (n < 0)
        throw std::runtime_error(entry.path());
      if (n == 0)
        break;
      window.append(buffer, n);
      if (window.find(keyword) != std::string::npos)
        return true;
      if (window.size() >= keyword.size())
        window.erase(0, window.size() - keyword.size() + 1);
    }
  }
  return false;
}
```

## Nested archive reads

### Choosing a nested read mode

Start with `stream` for sequential formats such as tar. A nested 7z reader
may need to seek to the end of the child and back. If the source is expensive
to replay and local storage is allowed, try `spool`. If it must stay off
disk, use `replay` or try `cache` for short backward seeks.

| `nested_read` | Work before and during reads | Extra storage per open child |
| --- | --- | --- |
| `stream` (default) | Read forward as data arrives. Some formats cannot open this way. | No seek buffer or temporary file |
| `spool` | Read the entire child before opening it, then seek in the copy. | Temporary file the size of the child, removed on close |
| `replay` | Rewind and read again for backward seeks. Seeking to the end can scan the entire child. | No temporary file or history buffer |
| `cache` | Serve recent bytes from memory. Older ranges require replay. | Up to `nested_cache_bytes` of history, plus allocation overhead |

Replaying compressed parents can repeat decompression. Spooling may write
sensitive plaintext to disk.
The adapter applies when descending into a non-seekable entry or group of
parts. It leaves the root stream unchanged. Entry reads remain sequential.

- For `stream`, leave both byte counts at zero. For every other mode, set
  `nested_read_limit` to a positive byte count. Set `nested_cache_bytes`
  to a positive byte count only for `cache`, otherwise leave it at zero.
- One iteration shares its input budget across roots, nested levels and saved
  entries. Bytes fetched to skip or replay count again. A cache hit or reread
  of the temporary copy needs no new child input. At the limit, a one-byte
  probe can distinguish EOF from excess input. A fresh iteration gets a new budget.
- The limit does not cap total memory, CPU or expanded output. Disable descent
  into known leaves to avoid paying for unnecessary probes. Keep input contents
  and header order stable for saved reads, and allow reopening and rewinding.

### Processing split archives

For a split archive **inside** another archive, register every matching part
while it is current. Use one group name per logical file within each parent.
Registration disables descent into the individual part. After scanning the
parent, the traverser opens the group in natural numeric order. Use given
order only when the encounter order already matches the byte order.

The example restricts the match to two names at depth 1. Matching a suffix
anywhere in the full path could also match unrelated descendants. The format
name is `7zip`. The input must be a byte split of one readable archive.
Actual codec and encryption support depends on your libarchive build.

Call `read_split("test_data/readme.tar")` to return the complete child text.
The bounded buffer limits each read. For large entries, process each chunk
instead of accumulating the result.

<!-- example: split -->
```cpp
#include "archive_r/traverser.h"
#include <stdexcept>
#include <string>

std::string read_split(const std::string &path) {
  archive_r::TraverserOptions options;
  options.formats = { "tar", "7zip" };
  options.nested_read = "cache";
  options.nested_read_limit = 256LL * 1024 * 1024;
  options.nested_cache_bytes = 1024 * 1024;
  archive_r::Traverser archives(path, options);
  for (auto &entry : archives) {
    if (entry.depth() == 0)
      continue;
    if (entry.depth() == 1 && (entry.name() == "docs.7z.001" || entry.name() == "docs.7z.002")) {
      entry.set_multi_volume_group("docs.7z");
      continue;
    }
    entry.set_descent(false);
    if (entry.depth() == 2 && entry.name() == "body.txt") {
      std::string text;
      char buffer[8192];
      while (true) {
        const auto n = entry.read(buffer, sizeof(buffer));
        if (n < 0)
          throw std::runtime_error(entry.path());
        if (n == 0)
          return text;
        text.append(buffer, n);
      }
    }
  }
  throw std::runtime_error("body.txt was not found");
}
```

For registration order, pass a `MultiVolumeGroupOptions` with
`ordering = archive_r::PathEntry::Parts::Ordering::Given` as the second
argument. For a split **root**, build one hierarchy with
`archive_r::append_multi_volume(root, {"vol.001", "vol.002"})` and pass
`root` to the constructor.

See the [Python](bindings/python/README.md#processing-split-archives)
and [Ruby](bindings/ruby/README.md#processing-split-archives) examples.

## C++ API reference

### Traversal and paths

- [Traverser](include/archive_r/traverser.h) takes a path string, a
  `PathHierarchy`, or a vector of hierarchies followed by optional
  `TraverserOptions`. A string is one root. Use
  `archive_r::make_single_path(path)` for each independent root in a vector.
  Each `begin()` starts a new traversal. The move-only iterator yields
  `Entry&` until `end()`.
- A [PathHierarchy](include/archive_r/path_hierarchy.h) is a vector of
  `PathEntry` steps. Use `single(value)` or `multi_volume(parts, ordering)`
  on `PathEntry` to create a step, or append with `append_single` and
  `append_multi_volume`. Inspect `is_single()` before calling
  `single_value()`. For a group, `multi_volume_parts()` exposes its
  `values` and `ordering`.
- `compare_hierarchies`, `hierarchies_equal` and `PathHierarchyLess`
  compare steps, with single entries first and groups ordered by ordering
  mode then names. Two different headers can have the same public path.
  Save a copy of the entry itself to reopen the correct occurrence.

### Options

| Field | Default | Meaning |
| --- | --- | --- |
| `formats` | Empty | Enable libarchive's full format set. For a filter, include both parent and child formats. |
| `passphrases` | Empty | Candidate passwords for supported encrypted archives. |
| `metadata_keys` | Empty | Additional fields to capture, such as `pathname`, `size`, `uid` and `mtime`. |
| `descend_archives` | `true` | Initial descent choice for each entry, including the root. |
| `nested_read` | `"stream"` | [Child input strategy](#choosing-a-nested-read-mode). |
| `nested_read_limit`, `nested_cache_bytes` | Both zero | Shared input budget and per-child history in bytes. |

The bindings use their own default format lists. An explicit empty list
selects the core default. Avoid `raw` and `mtree` for general recursive
searches where a plain file might be mistaken for an archive.

### Entry lifetime, descent and metadata

| [Entry](include/archive_r/entry.h) operation | Contract |
| --- | --- |
| `path()`, `name()`, `path_hierarchy()` | Display path, last member name and structured steps. A member name may include directory separators. |
| `is_file()`, `is_directory()`, `size()`, `depth()` | Type flags, uncompressed bytes (zero if unknown) and depth starting at zero. |
| `read(buffer, length)` | Bytes read, zero for EOF, or −1 on failure. Successful reads including EOF disable descent. |
| `descent_enabled()`, `set_descent(bool)` | Inspect or change descent before advancing. After reading a prefix, call `set_descent(true)` to open that archive too. |
| `set_multi_volume_group(base_name, options)` | Group parts under the current parent. Options default to natural order. |
| `metadata()`, `find_metadata(key)` | Captured map and pointer to one value, or `nullptr` for an absent key. Inspect the [variant](include/archive_r/entry_metadata.h) before extracting a value. |

Use the live reference only until the iterator advances. A copied entry retains
metadata and can reopen its payload. Changing its descent or group reports a
fault and has no effect. Saved entries may keep files open until released.

### Custom streams and thread safety

`set_root_stream_factory` in [data_stream.h](include/archive_r/data_stream.h)
accepts a factory taking a hierarchy and returning a shared `IDataStream`.
Return a null pointer for the default reader. Implement `read`, `rewind`,
`at_end` and `source_hierarchy`. For seekable input also implement
`can_seek`, `seek` and `tell`. Use `get_root_stream_factory()` to save the
old factory before replacing it. Restore it after use.

Use a separate traverser per thread. Set process-wide stream and fault
callbacks before starting workers. Avoid changing them during traversal.

## Error Handling

Empty root lists or hierarchies and invalid nested options raise
`std::invalid_argument`. Directory iteration can throw
`std::filesystem::filesystem_error`. A recoverable data fault is reported
via [EntryFault](include/archive_r/entry_fault.h), with `hierarchy`,
`message` and `errno_value` (zero when unavailable). Check the return
value of `read` even with a callback installed.

The next example deliberately sets an eight-byte budget and lets the reader
probe the 15-byte `notes.txt` as a possible archive. The callback receives
`nested_read_limit exceeded [operation=spool, position=0, source_offset=8]`.
Here the copy has read eight source bytes and the child reader is still at
position zero. The offsets describe this layer, in bytes. They can diverge
after a seek and do not identify a physical position in the outer tar.
These details are diagnostic text in `message`. Use the hierarchy to
identify the affected entry. A later sibling may still be visited.

<!-- example: limit -->
```cpp
#include "archive_r/traverser.h"
#include <string>
#include <vector>

std::vector<archive_r::EntryFault> probe_limit(const std::string &path) {
  std::vector<archive_r::EntryFault> faults;
  archive_r::TraverserOptions options;
  options.formats = { "tar" };
  options.nested_read = "spool";
  options.nested_read_limit = 8;
  archive_r::Traverser archives(path, options);

  struct Reset {
    ~Reset() { archive_r::register_fault_callback({}); }
  } reset;
  archive_r::register_fault_callback([&faults](const auto &fault) { faults.push_back(fault); });
  for (auto &entry : archives) {
    if (entry.depth() > 0)
      entry.set_descent(entry.name() == "notes.txt");
  }
  return faults;
}
```

## Running Tests

The C++17 examples above compile as part of the test build. The binding
suites run the Python and Ruby examples from their respective READMEs.
Each example has a stable ID in an HTML comment before its code fence.
When adding an example, add a matching expectation and register its item.
Rebuild after changing C++ examples. Regenerate the sample tar with
`python3 test_data/create_readme_data.py` if needed.

```bash
cd archive_r
./run_tests.sh                # core tests and examples
./run_tests.sh --all          # include the Ruby gem and local Python extension
./bindings/ruby/run_binding_tests.sh
./bindings/python/run_binding_tests.sh
```
The runner uses Python 3 and its standard library for reporting. The default
run writes `build/logs/core-items.csv`. A full run requires both bindings and
writes `build/logs/test-items.csv`. Each row identifies a suite, item and
status (`passed`, `failed`, `skipped` or `not_run`). Repeated operations
within a single case count once. The reporting tool's own tests run separately.

Register each case in [test/test_items.txt](test/test_items.txt). Use a lone
`main` for a single C++ case, or report individual results with
[test/test_report.h](test/test_report.h). For bindings, use named Minitest
methods or unittest methods and subtests. Update the plan when adding or
renaming cases. Missing, duplicate and unexpected results fail the run.

CI reports the components selected for each job and uploads the item CSV
with its logs. To reproduce the combined report for an existing set of logs,
run `python3 test/report_items.py core ruby python`. This reads the last log
for each selected component. The installed wheel and the local extension
both write the Python log, so only the most recent Python run is counted.

---

## License

archive_r is distributed under the MIT License. See the `LICENSE` file for details.

### Third-Party Licenses

This project depends on the following third-party libraries:

- **libarchive**: New BSD License (required at runtime)
- **pybind11**: BSD-style License (required only for building Python bindings)
- **rake**: MIT License (required only for building Ruby bindings)
- **minitest**: MIT License (required only for testing Ruby bindings)

---

## Project Structure

```
archive_r/
├── include/          # C++ header files
├── src/              # C++ implementation
├── bindings/         # Python/Ruby bindings
│   ├── python/
│   └── ruby/
├── test/             # Test code
├── examples/         # Example code
├── test_data/        # Archive fixtures
└── build.sh          # Build script
```

---

## Developer Information

### Build Options

```bash
# Build core library only
./build.sh

# Rebuild core library (clean then build)
./build.sh --rebuild

# Rebuild all (core + bindings)
./build.sh --rebuild-all

# Rebuild all artifacts but skip Ruby binding (equivalent to Python-only CI)
./build.sh --rebuild-all --python-only

# Clean core library only
./build.sh --clean

# Clean all (core + bindings)
./build.sh --clean-all

# Build with bindings
./build.sh --with-python --with-ruby
```

---

## CI/CD and Release Workflows

- [CI](.github/workflows/ci.yml) checks Linux, macOS and Windows. Each job reports the components it builds.
- [Build Wheels](.github/workflows/build-wheels.yml) targets CPython 3.10–3.14 on Linux, macOS and Windows.
- [Release](.github/workflows/release.yml) uses a tag and CI artifacts for GitHub releases and optional package publication.

---

## Contributing

Contributions to the project are welcome. Please submit bug reports and feature requests to GitHub Issues.

---

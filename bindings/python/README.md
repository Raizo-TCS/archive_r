# archive_r Python Bindings

> ⚠️ **Development Status**: This library is currently under development. The API may change without notice.

## Overview

Python bindings for archive_r, a libarchive-based library for processing many archive formats.
By default, it streams entry data directly from the source to recursively read nested archives without extracting to temporary files or loading large in-memory buffers.
The bindings expose a Pythonic iterator API with context manager support.

---

## Installation

### From PyPI

```bash
pip install archive_r_python
```

### From Source

```bash
cd archive_r/bindings/python
pip install .
```

### Development Installation (Editable Mode)

```bash
cd archive_r/bindings/python
pip install -e .
```

### Building with Parent Build Script

```bash
cd archive_r
./build.sh --with-python
```

This builds the core library and Python bindings, placing the local extension in `bindings/python/`.

---

## Usage examples

Build the library and bindings from the same revision. Version 0.1.38
predates the nested read options.

The examples use `test_data/readme.tar` from this checkout. It contains
`notes.txt` and two consecutive byte ranges of one 7z archive, stored as
`docs.7z.002` **before** `docs.7z.001`. The expected child is `body.txt`
at depth 2 with the text `nested seek sample`. Pass your own tar path to
the same functions after adapting the member names.
Run the functions from the repository root. The fixture is included in the
checkout. You can reproduce it with `python3 test_data/create_readme_data.py`.

To list the root and its three direct members, run the local extension
from the repository root. The root is at depth 0. Group the two parts as
shown below to descend into the 7z archive.

```bash
PYTHONPATH=bindings/python python3 bindings/python/examples/traverse_archive.py test_data/readme.tar
```

### Searching across buffer boundaries

Call `search_notes("test_data/readme.tar", b"needle")` to find a word
in a member without buffering the entire file. The four-byte reads force
the match to span multiple chunks. For real workloads use a larger buffer.
The search ignores split parts and disables unnecessary probes.

<!-- example: search -->
```python
import archive_r


def search_notes(path, keyword):
    with archive_r.Traverser(path, formats=["tar"]) as archives:
        for entry in archives:
            if entry.depth == 0:
                continue
            entry.descent_enabled = False
            if entry.name != "notes.txt" or not entry.is_file:
                continue
            if not keyword:
                return True
            tail = b""
            while chunk := entry.read(4):
                window = tail + chunk
                if keyword in window:
                    return True
                tail = window[-(len(keyword) - 1):] if len(keyword) > 1 else b""
    return False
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

## Processing split archives

For a split archive **inside** another archive, register every matching part
while it is current. Use one group name per logical file within each parent.
Registration disables descent into the individual part. After scanning the
parent, the traverser opens the group in natural numeric order. Use given
order only when the encounter order already matches the byte order.

The example restricts the match to two names at depth 1. Matching a suffix
anywhere in the full path could also match unrelated descendants. The format
name is `7zip`. The input must be a byte split of one readable archive.
Actual codec and encryption support depends on your libarchive build.

Call `read_split("test_data/readme.tar")` to read the saved entry after
the traversal finishes. The example reads a small, known payload in full.
For large or untrusted data, stream chunks and enforce an output limit.

<!-- example: split -->
```python
import archive_r


def read_split(path):
    saved = []
    with archive_r.Traverser(path, formats=["tar", "7zip"], nested_read="replay",
                             nested_read_limit=256 * 1024 * 1024) as archives:
        for entry in archives:
            if entry.depth == 0:
                continue
            if entry.depth == 1 and entry.name in ("docs.7z.001", "docs.7z.002"):
                entry.set_multi_volume_group("docs.7z", order="natural")
            else:
                entry.set_descent(False)
                if entry.depth == 2 and entry.name == "body.txt":
                    saved.append(entry)
    return [entry.read() for entry in saved]
```

## Metadata access

Request extra keys before iteration. `describe_notes("test_data/readme.tar")`
returns the stored member name and its size (15 bytes). Missing keys can
indicate unavailable metadata or a key you did not request.

<!-- example: metadata -->
```python
import archive_r


def describe_notes(path):
    with archive_r.Traverser(path, formats=["tar"], metadata_keys=["pathname", "size"]) as archives:
        for entry in archives:
            if entry.depth == 1 and entry.name == "notes.txt":
                return entry.metadata["pathname"], entry.metadata_value("size")
```

## Error handling

The next example deliberately sets an eight-byte budget and lets the reader
probe the 15-byte `notes.txt` as a possible archive. The callback receives
`nested_read_limit exceeded [operation=spool, position=0, source_offset=8]`.
Here the copy has read eight source bytes and the child reader is still at
position zero. The offsets describe this layer, in bytes. They can diverge
after a seek and do not identify a physical position in the outer tar.
These details are diagnostic text in `message`. Use the hierarchy to
identify the affected entry. A later sibling may still be visited.

<!-- example: limit -->
```python
import archive_r


def probe_limit(path):
    faults = []
    archive_r.on_fault(faults.append)
    try:
        with archive_r.Traverser(path, formats=["tar"], nested_read="spool", nested_read_limit=8) as archives:
            for entry in archives:
                if entry.depth > 0:
                    entry.set_descent(entry.name == "notes.txt")
    finally:
        archive_r.on_fault(None)
    return faults
```

## Custom stream factories

The factory gets a root hierarchy. Return `None` to fall back to the
default reader, or create a stream with exactly that hierarchy. Each call
to `open_part_io` receives one part and must return an IO object with
`read(size)` that returns at most `size` bytes per call. Supply `seek` and
`tell` for seekable IO. Open fresh inputs for replays and saved entries.
Call `list_members("test_data/readme.tar")` to list the three direct members.

<!-- example: stream -->
```python
import archive_r


class FileStream(archive_r.Stream):
    def open_part_io(self, part):
        return open(part[0], "rb")


def list_members(path):
    archive_r.register_stream_factory(FileStream)
    try:
        with archive_r.Traverser(path, formats=["tar"]) as archives:
            names = []
            for entry in archives:
                if entry.depth == 1:
                    entry.set_descent(False)
                    names.append(entry.name)
            return names
    finally:
        archive_r.register_stream_factory(None)
```

## API reference

### Traverser

`archive_r.Traverser(paths, passphrases=None, formats=None, metadata_keys=None, descend_archives=None, nested_read="stream", nested_read_limit=0, nested_cache_bytes=0)`

- Use one path string or a nonempty sequence of roots. For independent
  archives pass `["first.tar", "second.tar"]`. For **one split root** use
  `archive_r.Traverser(path_hierarchy=[["vol.001", "vol.002"]])`.
  The `path_hierarchy` keyword replaces `paths` and describes a single root.
- `passphrases` accepts a list of candidate passwords. `formats=None` uses
  `archive_r.STANDARD_FORMATS` (also `SAFE_FORMATS`), excluding `raw` and
  `mtree`. An empty list enables libarchive's full format set. Include
  both parent and child in a filter, for example `["tar", "7zip"]`.
- `metadata_keys` selects additional fields, empty by default.
  `descend_archives=None` defaults to true. With false, explicitly enable
  descent into the root before expecting any members.
- See [nested archive reads](#nested-archive-reads) for valid mode and
  byte-limit combinations. Invalid combinations raise `ValueError`.
- `with` initializes the iterator and releases the current traversal on
  exit. `iter(traverser)` restarts it. `next(traverser)` advances or raises
  `StopIteration`. Avoid sharing the same iterator between loops.

### Entry

| Member | Contract |
| --- | --- |
| `path`, `name`, `path_hierarchy` | Display path, last member name and a list of steps. A group is a list of part names at one step. A member may contain slashes. |
| `depth`, `size`, `is_file`, `is_directory` | Zero-based depth, uncompressed size in bytes (zero if unknown) and type flags. |
| `metadata`, `metadata_value(key)` | Read-only property returning a dictionary, and a lookup returning `None` if absent. Time values include seconds and nanoseconds. |
| `read(size=None)` | Return up to `size` bytes, empty bytes at EOF. Omitted or negative size reads the remainder. Zero returns immediately. Failed payload reads raise `ValueError`. |
| `descent_enabled`, `set_descent(enabled=True)` | Read or change descent while current. A successful read including EOF disables descent. Call `entry.set_descent(True)` before advancing to descend after reading. |
| `set_multi_volume_group(base_name, order=None)` | Default or `"natural"` sorts numerically. `"given"` preserves registration order. |

Saved entries keep metadata and can reopen the payload after iteration.
Save the object to distinguish duplicate names. Changing descent or group
after advancing raises `ValueError`. Release saved readers before removing
their input files, particularly on Windows.

### Module functions and streams

- `archive_r.on_fault(callback)` receives one dictionary per notification
  with `hierarchy`, `path`, `message` and `errno` (zero when unavailable).
  Recoverable faults can leave gaps in results. Check your callback even
  when traversal finishes normally.
- `archive_r.register_stream_factory(factory)` installs the root factory.
  Subclass `archive_r.Stream(hierarchy, supports_seek=True)`. Set
  `supports_seek=False` for sequential IO. The traversal keeps the Python
  stream alive while needed. Avoid retaining extra references if you want
  the files closed promptly.
- Both registrations are process-wide. Pass `None` to clear them. Set them
  before starting workers and use an independent traverser per thread.
- `archive_r.__version__` reports the extension version.

## Testing

Run `./bindings/python/run_binding_tests.sh` after building the local extension,
or `./build.sh --package-python` to check a wheel in a temporary environment.
Both run the Python examples above. For a full report across languages,
run `./run_tests.sh --all` after a full build from the checkout root.
See [traverse_archive.py](examples/traverse_archive.py) for entry statistics.

## Packaging

### Building Wheels

```bash
cd archive_r
./build.sh --package-python
```

This creates wheel (`.whl`) and source distribution (`.tar.gz`) in `build/bindings/python/dist/`.

### Manual Packaging

```bash
cd bindings/python
python setup.py sdist bdist_wheel
```

---

## Requirements

- Python 3.8 or later
- libarchive 3.x (runtime dependency)
- setuptools >= 84.2.1 and wheel (build dependencies)
- pybind11 >= 3.1.0 (build dependency)

---

## License

The Python bindings are distributed under the MIT License, consistent with the archive_r core library.

### Third-Party Licenses

- **pybind11**: BSD-style License (used for C++/Python interfacing)
- **libarchive**: New BSD License (runtime dependency)

---

## See Also

- [archive_r Core Documentation](../../README.md)
- [Ruby Bindings](../ruby/README.md)
- [Example Scripts](examples/)

---

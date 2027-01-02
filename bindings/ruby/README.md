# archive_r Ruby Binding

Ruby bindings for archive_r, a libarchive-based library for processing many archive formats.
By default, it streams entry data directly from the source to recursively read nested archives without extracting to temporary files or loading large in-memory buffers.

Ruby bindings expose the archive_r traverser API with a natural, block-friendly interface. This document consolidates the Ruby-specific instructions that previously lived in the repository root README.

## Requirements

- Ruby 2.7 or newer
- libarchive 3.x (shared library and headers)
- Build tools: `rake`, `minitest`, a C++17 compiler, and `make`

## Installing the Gem

### Recommended: build.sh workflow

1. From the repository root run:
   ```bash
   ./build.sh --with-ruby
   ```
  Ruby packaging is enabled by default, so the command above builds the core library, compiles the binding, and creates `build/bindings/ruby/archive_r_ruby-<version>.gem`.
2. Install the freshly built gem into your desired GEM_HOME:
   ```bash
   gem install --local build/bindings/ruby/archive_r_ruby-*.gem
   ```
3. When developing inside this repository the tests automatically install the gem into `build/ruby_gem_home`.

### Working inside bindings/ruby

If you prefer to build from the `bindings/ruby` directory:

```bash
cd bindings/ruby
bundle install
bundle exec rake compile   # builds ext/archive_r
bundle exec rake test      # runs test/test_traverser.rb
bundle exec rake build     # creates archive_r_ruby-<version>.gem locally
```

The `rake test` task compiles the extension, installs it into `lib/`, and executes the Minitest suite.

## Running the repository test suite

From the repository root run `./bindings/ruby/run_binding_tests.sh`. The script prepares a clean GEM_HOME (`build/ruby_gem_home`), installs the gem produced in `build/bindings/ruby`, runs `bindings/ruby/test/test_traverser.rb`, and saves the install log to `build/logs/ruby_gem_install.log`. The suite also runs the Ruby examples below. Use `./run_tests.sh --all` after a full build for a combined report.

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

To list the root and its three direct members, install the local gem and run the example
from the repository root. The root is at depth 0. Group the two parts as
shown below to descend into the 7z archive.

```bash
ruby bindings/ruby/examples/traverse_archive.rb test_data/readme.tar
```

### Searching across buffer boundaries

Call `search_notes("test_data/readme.tar", "needle")` to find a word
in a member without buffering the entire file. The four-byte reads force
the match to span multiple chunks. For real workloads use a larger buffer.
The search ignores split parts and disables unnecessary probes.

<!-- example: search -->
```ruby
require 'archive_r'

def search_notes(path, keyword)
  Archive_r.traverse(path, formats: ['tar']) do |entry|
    next if entry.depth.zero?

    entry.set_descent(false)
    next unless entry.file? && entry.name == 'notes.txt'

    return true if keyword.empty?

    tail = ''.b
    loop do
      chunk = entry.read(4)
      break if chunk.empty?

      window = tail + chunk
      return true if window.include?(keyword.b)

      keep = [keyword.bytesize - 1, window.bytesize].min
      tail = window.byteslice(window.bytesize - keep, keep)
    end
  end
  false
end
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
```ruby
require 'archive_r'

def read_split(path)
  saved = []
  Archive_r.traverse(path, formats: %w[tar 7zip], nested_read: :cache,
                     nested_read_limit: 256 * 1024 * 1024, nested_cache_bytes: 1024 * 1024) do |entry|
    next if entry.depth.zero?

    if entry.depth == 1 && %w[docs.7z.001 docs.7z.002].include?(entry.name)
      entry.set_multi_volume_group('docs.7z', order: :natural)
    else
      entry.set_descent(false)
      saved << entry if entry.depth == 2 && entry.name == 'body.txt'
    end
  end
  saved.map(&:read)
end
```

## Metadata access

Request extra keys before iteration. `describe_notes("test_data/readme.tar")`
returns the stored member name and its size (15 bytes). Missing keys can
indicate unavailable metadata or a key you did not request.

<!-- example: metadata -->
```ruby
require 'archive_r'

def describe_notes(path)
  Archive_r.traverse(path, formats: ['tar'], metadata_keys: %w[pathname size]) do |entry|
    if entry.depth == 1 && entry.name == 'notes.txt'
      return [entry.metadata.fetch('pathname'), entry.metadata_value('size')]
    end
  end
end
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
```ruby
require 'archive_r'

def probe_limit(path)
  faults = []
  Archive_r.on_fault { |fault| faults << fault }
  Archive_r.traverse(path, formats: ['tar'], nested_read: :spool, nested_read_limit: 8) do |entry|
    entry.set_descent(entry.name == 'notes.txt') if entry.depth.positive?
  end
  faults
ensure
  Archive_r.on_fault(nil)
end
```

## Custom stream factories

The factory gets a root hierarchy. Return `nil` to fall back to the
default reader, or create a stream with exactly that hierarchy. Each call
to `open_part_io` receives one part and must return an IO object with
`read(size)` that returns at most `size` bytes per call. Supply `seek` and
`tell` for seekable IO. Open fresh inputs for replays and saved entries.
Call `list_members("test_data/readme.tar")` to list the three direct members.

<!-- example: stream -->
```ruby
require 'archive_r'

class FileStream < Archive_r::Stream
  def open_part_io(part)
    File.open(part.first, 'rb')
  end
end

def list_members(path)
  Archive_r.register_stream_factory { |hierarchy| FileStream.new(hierarchy) }
  names = []
  Archive_r.traverse(path, formats: ['tar']) do |entry|
    next unless entry.depth == 1

    entry.set_descent(false)
    names << entry.name
  end
  names
ensure
  Archive_r.register_stream_factory(nil)
end
```

## API reference

### Traversal

| Call | Result |
| --- | --- |
| `Archive_r.traverse(paths, **options)` | Yields entries to a block or returns an Enumerator without a block. |
| `Archive_r::Traverser.new(paths, options = nil)` | A reusable traverser. Call `each` with a block or use its Enumerator. `count` starts a full traversal. |
| `Archive_r::Traverser.open(paths, options = nil)` | Yields a traverser to a block, or returns it without a block. |
| `Archive_r::Traverser.open_hierarchy(hierarchy, options = nil)` | Wraps a single hierarchy as one root. |

Pass a string for one root and an array of strings for independent roots.
For a split root, use `Archive_r::Traverser.open_hierarchy([['vol.001', 'vol.002']])`.
An exception or `break` in the iteration block unwinds the traversal before
returning control to Ruby.

### Options

The helpers use `Archive_r.normalize_options` to supply the default formats.

| Keyword | Default | Purpose |
| --- | --- | --- |
| `formats:` | `Archive_r::STANDARD_FORMATS` | Names such as `%w[tar 7zip]`. The default omits `raw` and `mtree`. An empty array enables libarchive's full set. |
| `passphrases:` | Empty array | Candidate passwords for supported encrypted archives. |
| `metadata_keys:` | Empty array | Extra fields such as `%w[pathname size uid gid mtime]`. |
| `descend_archives:` | `true` | Initial choice for every entry, including the root. |
| `nested_read:` | `:stream` | A lowercase symbol or string. See [nested archive reads](#nested-archive-reads). |
| `nested_read_limit:`, `nested_cache_bytes:` | Both zero | Shared input budget and per-child history in bytes. An invalid combination raises `RuntimeError` during construction. |

### Entry

| Method | Contract |
| --- | --- |
| `path`, `name`, `path_hierarchy` | Display path, member name and array of steps. A group occupies one step containing an array of names. |
| `file?`, `directory?`, `size`, `depth` | Type flags, uncompressed size in bytes (zero if unknown) and depth starting at zero. |
| `metadata`, `metadata_value(key)` | Hash with string keys and a lookup returning `nil` if absent. Times have `:seconds` and `:nanoseconds`. |
| `read(length = nil)` | Binary string up to the requested length, empty at EOF. Omitted or negative length reads the remainder. Zero returns immediately. A payload read failure raises `RuntimeError`. |
| `set_descent(enabled)` | Control expansion before advancing. After a successful read including EOF, call `entry.set_descent(true)` to descend into that entry. |
| `set_multi_volume_group(base_name, order: :natural)` | Group parts in numeric order. Use `:given` to keep registration order. |

Keep the entry object to read later or distinguish duplicate names. A saved
entry can keep its input open. Changing descent or grouping once its block
has ended raises `RuntimeError`.

### Module functions and streams

- `Archive_r.on_fault` accepts a callable or block receiving a hash with
  `:hierarchy`, `:path`, `:message` and `:errno` (zero when unavailable).
  Inspect these notifications even when iteration completes.
- `Archive_r.register_stream_factory` accepts a callable or block returning
  an `Archive_r::Stream` subclass instance or `nil`. Pass the received
  hierarchy to `super`. Use `super(hierarchy, seekable: false)` with
  sequential IO. Both registrations are process-wide. Pass `nil` to clear.
- `Archive_r::VERSION` gives the gem version.

See [traverse_archive.rb](examples/traverse_archive.rb) for statistics and
[show_metadata_with_multivolume.rb](examples/show_metadata_with_multivolume.rb)
for grouping by suffix.

## Thread Safety

The Ruby bindings follow the same thread-safety rules as the C++ core library:

**Safe:**
- Each thread creates and uses its own `Traverser` instance
- Concurrent traversal of different archives from different threads

**Unsafe:**
- Sharing a single `Traverser` instance across multiple threads
- Calling `Archive_r.register_stream_factory` or `Archive_r.on_fault` from multiple threads (these modify process-wide global state)

**Summary:** Create one `Traverser` per thread. Do not call global configuration methods (`register_stream_factory`, `on_fault`) concurrently.

## Environment Notes

- Set `ARCHIVE_R_CORE_ROOT` to a checkout containing `include/` and `src/`. The extension looks under its `build/` for a shared core and can compile the sources when needed.
- When installing into a sandbox (e.g., CI), configure `GEM_HOME`/`GEM_PATH` before invoking `gem install` so that the extension picks up the correct core library.

## Further Help

- Issue tracker: <https://github.com/raizo-tcs/archive_r/issues>
- Releases / changelog: <https://github.com/raizo-tcs/archive_r/releases>
- For C++/Python usage and overall project information, see the repository root `README.md`.

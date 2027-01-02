# SPDX-License-Identifier: MIT
# Copyright (c) 2025 archive_r Team

import base64
import gc
import gzip
import io
import itertools
import os
import runpy
import sys
import sysconfig
import tarfile
import tempfile
import unittest
import weakref
import zipfile
from pathlib import Path
from unittest.mock import patch


def _use_local_source() -> bool:
    value = os.environ.get("ARCHIVE_R_TEST_USE_LOCAL_SOURCE", "1").lower()
    return value not in ("0", "false", "no")


if _use_local_source():
    # Allow tests to import from source tree unless explicitly disabled.
    sys.path.insert(0, str(Path(__file__).parent.parent))

_DLL_SEARCH_HANDLES: list[object] = []


def _configure_windows_runtime():
    if os.name != "nt":
        return

    add_dll_directory = getattr(os, "add_dll_directory", None)
    candidate_dirs = []

    libarchive_root = os.environ.get("LIBARCHIVE_ROOT")
    if libarchive_root:
        candidate_dirs.append(Path(libarchive_root) / "bin")

    runtime_dirs = os.environ.get("LIBARCHIVE_RUNTIME_DIRS")
    if runtime_dirs:
        for entry in runtime_dirs.split(os.pathsep):
            entry = entry.strip()
            if entry:
                candidate_dirs.append(Path(entry))

    # Fall back to PATH entries so locally installed libarchive is discovered.
    if not candidate_dirs:
        for entry in os.environ.get("PATH", "").split(os.pathsep):
            entry = entry.strip()
            if entry:
                candidate_dirs.append(Path(entry))

    if not _use_local_source():
        # setup.py installs the bundled core DLL under the wheel's data prefix.
        candidate_dirs.insert(0, Path(sysconfig.get_path("data")) / ".libs")

    for directory in candidate_dirs:
        try:
            resolved = directory.resolve(strict=False)
        except OSError:
            continue
        if not resolved.is_dir():
            continue
        if add_dll_directory:
            handle = add_dll_directory(str(resolved))
            if handle is not None:
                _DLL_SEARCH_HANDLES.append(handle)
        else:
            os.environ["PATH"] = f"{resolved}{os.pathsep}{os.environ.get('PATH', '')}"


_configure_windows_runtime()

import archive_r

class TestTraverser(unittest.TestCase):
    DEFAULT_FORMATS = tuple(list(archive_r.STANDARD_FORMATS) + ["mtree"])

    class PayloadStream(archive_r.Stream):
        def __init__(self, hierarchy, payload: bytes, *, supports_seek: bool | None = None):
            if supports_seek is None:
                super().__init__(hierarchy)
            else:
                super().__init__(hierarchy, supports_seek=supports_seek)
            self._payload = payload

        def open_part_io(self, _part_hierarchy):
            return io.BytesIO(self._payload)

    @classmethod
    def setUpClass(cls):
        # Assuming test archives are available in ../../../test_data/
        test_data_dir = Path(__file__).parent.parent.parent.parent / 'test_data'
        cls.readme_tar = str(test_data_dir / "readme.tar")
        cls.simple_archive = str(test_data_dir / 'deeply_nested.tar.gz')
        cls.multi_volume_archive = str(test_data_dir / 'multi_volume_test.tar.gz')
        cls.no_uid_archive = str(test_data_dir / 'no_uid.zip')
        cls.directory_path = str(test_data_dir / 'directory_test')
        cls.broken_archive = str(test_data_dir / 'broken_nested.tar')
        cls.stress_archive = str(test_data_dir / 'stress_test_ultimate.tar.gz')
        cls.multi_volume_parts = sorted(str(path.resolve()) for path in test_data_dir.glob('test_input.tar.gz.part*'))
        
        if not os.path.exists(cls.simple_archive):
            raise FileNotFoundError(f"Test archive not found: {cls.simple_archive}")
        if not os.path.exists(cls.multi_volume_archive):
            raise FileNotFoundError(f"Multi-volume archive not found: {cls.multi_volume_archive}")
        if not os.path.exists(cls.no_uid_archive):
            raise FileNotFoundError(f"ZIP archive not found: {cls.no_uid_archive}")
        if not os.path.isdir(cls.directory_path):
            raise FileNotFoundError(f"Test directory not found: {cls.directory_path}")
        if not os.path.exists(cls.broken_archive):
            raise FileNotFoundError(f"Broken archive not found: {cls.broken_archive}")
        if not os.path.exists(cls.stress_archive):
            raise FileNotFoundError(f"Stress archive not found: {cls.stress_archive}")
        if not cls.multi_volume_parts:
            raise FileNotFoundError('Multi-volume parts test_input.tar.gz.part* not found')

    def test_traverse_archive_example(self):
        script = Path(__file__).resolve().parents[1] / "examples" / "traverse_archive.py"
        with patch.object(sys, "argv", [str(script), self.readme_tar]), patch("sys.stdout", new_callable=io.StringIO) as output:
            runpy.run_path(str(script), run_name="__main__")
        lines = output.getvalue().splitlines()
        self.assertTrue(any(line.startswith("[depth=0] ") for line in lines))
        self.assertTrue(any(line.startswith("  [depth=1] notes.txt ") for line in lines))
        self.assertIn("Total entries: 4", lines)

    def readme_example(self, name):
        # The checked-in README is test source. Isolate globals between examples.
        path = Path(__file__).resolve().parents[1] / "README.md"
        text = path.read_text(encoding="utf-8")
        marker = f"<!-- example: {name} -->\n```python\n"
        self.assertEqual(text.count(marker), 1)
        prefix, source = text.split(marker)
        code, end, _ = source.partition("\n```")
        self.assertTrue(end)
        namespace = {}
        padding = "\n" * (prefix + marker).count("\n")
        exec(compile(padding + code, str(path), "exec"), namespace)
        return namespace

    def test_readme_search(self):
        search = self.readme_example("search")["search_notes"]
        self.assertTrue(search(self.readme_tar, b"needle"))
        self.assertFalse(search(self.readme_tar, b"absent"))

    def test_readme_split(self):
        read = self.readme_example("split")["read_split"]
        self.assertEqual(read(self.readme_tar), [b"nested seek sample"])

    def test_readme_metadata(self):
        describe = self.readme_example("metadata")["describe_notes"]
        self.assertEqual(describe(self.readme_tar), ("notes.txt", 15))

    def test_readme_limit(self):
        faults = self.readme_example("limit")["probe_limit"](self.readme_tar)
        self.assertEqual(len(faults), 1)
        self.assertEqual(faults[0]["hierarchy"], [self.readme_tar, "notes.txt"])
        self.assertIn("nested_read_limit exceeded", faults[0]["message"])
        self.assertIn("source_offset=8]", faults[0]["message"])

    def test_readme_stream(self):
        example = self.readme_example("stream")
        with patch("builtins.open", wraps=open) as opened:
            names = example["list_members"](self.readme_tar)
        opened.assert_any_call(self.readme_tar, "rb")
        self.assertEqual(names, ["notes.txt", "docs.7z.002", "docs.7z.001"])

    def _normalized_options(self, **kwargs):
        options = dict(kwargs)
        options.setdefault("formats", list(self.DEFAULT_FORMATS))
        return options

    def create_traverser(self, paths, **kwargs):
        return archive_r.Traverser(paths, **self._normalized_options(**kwargs))

    def archive_directory(self):
        # Saved entries can hold open files until the test method returns.
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        return Path(directory.name)

    def tearDown(self):
        archive_r.register_stream_factory(None)
        archive_r.on_fault(None)

    def _collect_paths(self, path):
        return [entry.path for entry in self.create_traverser([path])]

    @staticmethod
    def _is_multi_volume_part(filename: str) -> bool:
        suffix_index = filename.rfind('.part')
        if suffix_index == -1:
            return False
        suffix = filename[suffix_index + 5:]
        return suffix.isdigit() and len(suffix) > 0

    @staticmethod
    def _multi_volume_base(filename: str) -> str:
        suffix_index = filename.rfind('.part')
        return filename[:suffix_index] if suffix_index != -1 else filename

    @staticmethod
    def _expected_entry_name(entry: "archive_r.Entry") -> str:  # type: ignore[name-defined]
        hierarchy = entry.path_hierarchy
        if not hierarchy:
            return ""
        return hierarchy[-1]
    
    def test_traverser_creation(self):
        """Test that Traverser can be created"""
        traverser = self.create_traverser([self.simple_archive])
        self.assertIsInstance(traverser, archive_r.Traverser)

    def test_traverser_creation_with_path_hierarchy_keyword(self):
        """Test that Traverser can be created from a single PathHierarchy via keyword"""
        traverser = archive_r.Traverser(path_hierarchy=[self.simple_archive], **self._normalized_options())
        self.assertIsInstance(traverser, archive_r.Traverser)
    
    def test_iterator_protocol(self):
        """Test that Traverser implements iterator protocol"""
        traverser = self.create_traverser([self.simple_archive])
        entry_count = 0
        for entry in traverser:
            self.assertIsInstance(entry, archive_r.Entry)
            entry_count += 1
        
        self.assertGreater(entry_count, 0)
    
    def test_context_manager(self):
        """Test that Traverser works as context manager"""
        entry_count = 0
        with self.create_traverser([self.simple_archive]) as traverser:
            for entry in traverser:
                entry_count += 1
        
        self.assertGreater(entry_count, 0)

    def test_root_entry_exposed(self):
        """Root file should appear as the first entry with depth 0"""
        with self.create_traverser([self.simple_archive]) as traverser:
            first_entry = next(iter(traverser))

        self.assertEqual(first_entry.depth, 0)
        self.assertEqual(Path(first_entry.path).name, Path(self.simple_archive).name)

    def test_empty_archive_traversal_yields_only_root(self):
        """Empty archives should enumerate only the root entry"""
        with tempfile.TemporaryDirectory() as tmpdir:
            empty_tar = Path(tmpdir) / "empty.tar"
            with tarfile.open(empty_tar, "w"):
                pass
            entries = list(self.create_traverser([str(empty_tar)]))

        self.assertEqual(1, len(entries))
        root_entry = entries[0]
        self.assertEqual(0, root_entry.depth)
        self.assertEqual(root_entry.path_hierarchy[0], str(empty_tar))

    def test_invalid_path_hierarchy_rejected(self):
        """Empty path hierarchy input should raise ValueError"""
        with self.assertRaises(ValueError):
            self.create_traverser([[]])
    
    def test_entry_properties(self):
        """Test Entry properties"""
        with self.create_traverser([self.simple_archive]) as traverser:
            for entry in traverser:
                if entry.depth == 0:
                    continue
                # Check property types
                self.assertIsInstance(entry.path, str)
                self.assertIsInstance(entry.name, str)
                self.assertIsInstance(entry.size, int)
                self.assertIsInstance(entry.depth, int)
                self.assertIsInstance(entry.is_file, bool)
                self.assertIsInstance(entry.is_directory, bool)
                
                # Basic validation
                self.assertGreater(len(entry.path), 0)
                expected_name = self._expected_entry_name(entry)
                self.assertEqual(entry.name, expected_name)
                self.assertGreater(len(expected_name), 0)
                self.assertGreaterEqual(entry.size, 0)
                self.assertGreater(entry.depth, 0)

                hierarchy = entry.path_hierarchy
                self.assertIsInstance(hierarchy, list)
                self.assertGreater(len(hierarchy), 0)
                self.assertTrue(all(isinstance(component, str) for component in hierarchy))
                self.assertEqual("/".join(hierarchy), entry.path)
                
                # Test first entry only
                break

    @staticmethod
    def make_tar(entries):
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode="w") as archive:
            for name, body in entries:
                info = tarfile.TarInfo(name)
                info.size = len(body)
                archive.addfile(info, io.BytesIO(body))
        return data.getvalue()

    @staticmethod
    def nested_options(mode):
        return dict(formats=["tar"], nested_read=mode,
                    nested_read_limit=0 if mode == "stream" else 1_000_000,
                    nested_cache_bytes=64 if mode == "cache" else 0)

    def test_read_controls_nested_descent(self):
        for mode in ("stream", "spool", "replay", "cache"):
            for resume in (False, True):
                with self.subTest(mode=mode, resume=resume):
                    children, siblings, parents = [], [], []
                    for entry in archive_r.Traverser(self.simple_archive, **self.nested_options(mode)):
                        if entry.depth == 1 and entry.name == "level1.tar.gz":
                            parents.append(entry)
                            self.assertEqual(entry.read(0), b"")
                            self.assertTrue(entry.descent_enabled)
                            self.assertEqual(entry.read(1), b"\x1f")
                            self.assertFalse(entry.descent_enabled)
                            if resume:
                                entry.set_descent(True)
                                self.assertTrue(entry.descent_enabled)
                        elif entry.depth > 1:
                            self.assertTrue(resume)
                            if entry.name == "deep.txt":
                                children.append((entry.depth, entry.read()))
                                self.assertFalse(entry.descent_enabled)
                                self.assertEqual(entry.read(), b"")
                        elif entry.depth == 1:
                            siblings.append(entry.name)
                    self.assertEqual(len(parents), 1)
                    self.assertEqual(parents[0].descent_enabled, resume)
                    self.assertEqual(parents[0].read(1), b"\x1f")
                    self.assertFalse(parents[0].descent_enabled)
                    self.assertEqual(children, [(4, b"deep content\n")] if resume else [])
                    self.assertEqual(siblings, ["root.txt"])

    def test_group_registration_disables_descent(self):
        parts = []
        bodies = []
        for entry in archive_r.Traverser(self.simple_archive, formats=["tar"]):
            if entry.name.startswith("archive.tar.gz.part"):
                self.assertTrue(entry.descent_enabled)
                entry.set_multi_volume_group("archive.tar.gz")
                self.assertFalse(entry.descent_enabled)
                parts.append(entry)
            elif entry.name == "archive_data.txt":
                bodies.append(entry.read())
        self.assertEqual(len(parts), 3)
        self.assertFalse(any(part.descent_enabled for part in parts))
        self.assertEqual(bodies, [b"Y" * 139])

    def test_saved_duplicate_entries(self):
        parents = [("child.tar", self.make_tar([("same", b"0000"), ("same", body)]))
                   for body in (b"AAAA", b"BBBB")]
        directory = self.archive_directory()
        path = directory / "outer.tar"
        path.write_bytes(self.make_tar(parents))
        entries = []
        for entry in archive_r.Traverser(str(path), formats=["tar"]):
            if entry.depth == 2:
                entry.set_descent(False)
                entries.append(entry)
        self.assertEqual([e.read() for e in entries], [b"0000", b"AAAA", b"0000", b"BBBB"])

    def test_duplicate_parents_with_identical_part_names(self):
        def parent(body):
            child = self.make_tar([("same", body)])
            # Split inside the payload, so both parts determine the result.
            return self.make_tar([("part", child[:514]), ("part", child[514:])])

        directory = self.archive_directory()
        path = directory / "outer.tar"
        path.write_bytes(self.make_tar([("parent.tar", parent(b"ABCD")),
                                        ("parent.tar", parent(b"WXYZ"))]))
        for order in ("natural", "given"):
            with self.subTest(order=order):
                seen = []
                saved = []
                for entry in archive_r.Traverser(str(path), formats=["tar"]):
                    if entry.depth == 0:
                        continue
                    seen.append(entry.name)
                    if entry.name == "part":
                        entry.set_multi_volume_group("child", order=order)
                        entry.set_multi_volume_group("child", order=order)
                    elif entry.name == "same":
                        self.assertEqual(entry.depth, 3)
                        self.assertEqual(entry.path_hierarchy[2], ["part", "part"])
                        entry.set_descent(False)
                        saved.append(entry)

                self.assertEqual(seen, ["parent.tar", "part", "part", "same"] * 2)
                self.assertEqual([entry.read() for entry in reversed(saved)], [b"WXYZ", b"ABCD"])

    @staticmethod
    def seven_zip_sample():
        # 7-Zip 23.01, Copy method, no timestamps. The only file is body.txt.
        return base64.b64decode(
            "N3q8ryccAATXhKbmEgAAAAAAAAA+AAAAAAAAAJWuOiluZXN0ZWQgc2VlayBzYW1wbGUBBAYAAQkS"
            "AAcLAQABAQAMEgAICgF68TL+AAAFARETAGIAbwBkAHkALgB0AHgAdAAAABkAFQYBACCAtIEAAA==")

    @staticmethod
    def make_zip(entries):
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            for name, body in entries:
                archive.writestr(name, body)
        return data.getvalue()

    def test_nested_format_matrix(self):
        body = b"nested seek sample"
        inners = {
            "tar.gz": gzip.compress(self.make_tar([("body.txt", body)])),
            "zip": self.make_zip([("body.txt", body)]),
            "7z": self.seven_zip_sample(),
        }
        outers = {"tar": self.make_tar, "zip": self.make_zip}
        for outer, inner, split, seekable in itertools.product(outers, inners, (False, True), (False, True)):
            data = inners[inner]
            middle = len(data) // 2
            entries = ([("a.002", data[middle:]), ("a.001", data[:middle])]
                       if split else [("child." + inner, data)])
            payload = outers[outer](entries + [("after", b"tail")])
            modes = ("spool", "replay", "cache") if inner == "7z" else ("stream", "spool", "replay", "cache")
            for mode in modes:
                with self.subTest(outer=outer, inner=inner, split=split, seekable=seekable, mode=mode):
                    self.check_nested_payload(payload, seekable, mode, split, body)

    def check_nested_payload(self, payload, seekable, mode, split, body):
        options = self.nested_options(mode)
        options["formats"] = ["tar", "zip", "7zip"]
        faults = []
        archive_r.on_fault(faults.append)
        archive_r.register_stream_factory(
            lambda path: self.PayloadStream(path, payload, supports_seek=seekable))
        with archive_r.Traverser(self.simple_archive, **options) as reader:
            for entry in reader:
                if entry.name.startswith("a."):
                    entry.set_multi_volume_group("child")
                elif entry.name == "after":
                    entry.set_descent(False)
                elif entry.name == "body.txt":
                    break
            else:
                self.fail("No nested entry before interruption")

            names = []
            for entry in reader:
                if entry.name.startswith("a."):
                    entry.set_multi_volume_group("child")
                elif entry.name in ("after", "body.txt"):
                    entry.set_descent(False)
                    names.append(entry.name)
            self.assertEqual(names, ["after", "body.txt"] if split else ["body.txt", "after"])

        events, saved = [], []
        for entry in archive_r.Traverser(self.simple_archive, **options):
            if entry.name.startswith("a."):
                entry.set_multi_volume_group("child")
            elif entry.name == "body.txt":
                if split:
                    self.assertEqual(entry.path_hierarchy[1], ["a.001", "a.002"])
                events.append((entry.depth, entry.read()))
                saved.append(entry)
            elif entry.name == "after":
                events.append((entry.depth, entry.read()))
        expected = [(2, body), (1, b"tail")]
        self.assertEqual(events, expected[::-1] if split else expected)
        self.assertEqual([e.read() for e in saved], [body])
        self.assertEqual(faults, [])

    def test_missing_middle_parts_resume_next_group(self):
        # Removing the middle leaves invalid headers, regardless of file naming.
        good = self.make_tar([("body.txt", b"ok")])
        samples = (gzip.compress(good), self.make_zip([("body.txt", b"ok")]), self.seven_zip_sample())
        for outer, make_outer in (("tar", self.make_tar), ("zip", self.make_zip)):
            entries = []
            for index, data in enumerate(samples):
                entries.extend([(f"bad{index}.001", data[:1]), (f"bad{index}.003", data[-1:])])
            payload = make_outer(entries + [("good.001", good), ("after", b"tail")])
            for mode, seekable in itertools.product(("spool", "replay", "cache"), (False, True)):
                with self.subTest(outer=outer, mode=mode, seekable=seekable):
                    faults, seen = [], []
                    archive_r.register_stream_factory(
                        lambda path: self.PayloadStream(path, payload, supports_seek=seekable))
                    archive_r.on_fault(faults.append)
                    options = self.nested_options(mode)
                    options["formats"] = ["tar", "zip", "7zip"]
                    for entry in archive_r.Traverser(self.simple_archive, **options):
                        if entry.name.endswith((".001", ".003")):
                            entry.set_multi_volume_group(entry.name.split(".")[0])
                        elif entry.depth > 0:
                            seen.append((entry.name, entry.read()))
                    self.assertEqual(seen, [("after", b"tail"), ("body.txt", b"ok")])
                    self.assertEqual([f["hierarchy"][-1] for f in faults],
                                     [[f"bad{i}.001", f"bad{i}.003"] for i in range(3)])

    def test_zip_passphrases(self):
        # Info-ZIP: zip -X -j -P archive-r-test protected.zip test_data/deep.txt
        payload = base64.b64decode(
            "UEsDBAoACQAAAAADW1tZDi74FgAAAAoAAAAIAAAAZGVlcC50eHQ+n2+1IjQ+FMAINBb7yV+T0hvM"
            "mLlTUEsHCFkOLvgWAAAACgAAAFBLAQIeAwoACQAAAAADW1tZDi74FgAAAAoAAAAIAAAAAAAAAAEA"
            "AAC0gQAAAABkZWVwLnR4dFBLBQYAAAAAAQABADYAAABMAAAAAAA=")
        directory = self.archive_directory()
        path = directory / "protected.zip"
        path.write_bytes(payload)
        for keys in ([], ["wrong"], ["wrong", "archive-r-test"]):
            with self.subTest(candidates=len(keys)):
                faults = []
                archive_r.on_fault(faults.append)
                saved = []
                for entry in archive_r.Traverser(str(path), passphrases=keys, formats=["zip"]):
                    if entry.depth == 1:
                        entry.set_descent(False)
                        saved.append(entry)
                self.assertEqual([e.name for e in saved], ["deep.txt"])
                if "archive-r-test" in keys:
                    self.assertEqual(saved[0].read(), b"Deep file\n")
                    self.assertEqual(faults, [])
                else:
                    with self.assertRaises(ValueError):
                        saved[0].read()
                    self.assertEqual([f["hierarchy"][-1] for f in faults], ["deep.txt"])

    def test_nested_7z_parts_and_saved_read(self):
        data = self.seven_zip_sample()
        directory = self.archive_directory()
        path = directory / "outer.tar"
        path.write_bytes(self.make_tar([("a.002", data[40:]), ("a.001", data[:40]),
                                        ("inside.7z", data), ("after", b"tail")]))
        for mode in ("spool", "replay", "cache"):
            with self.subTest(mode=mode):
                saved = []
                events = []
                cache = 64 if mode == "cache" else 0
                for entry in archive_r.Traverser(str(path), None, ["tar", "7zip"], None, True,
                                                nested_read=mode, nested_read_limit=65536,
                                                nested_cache_bytes=cache):
                    if entry.name.startswith("a."):
                        entry.set_multi_volume_group("a")
                    elif entry.name in ("body.txt", "after"):
                        events.append((entry.depth, entry.read()))
                        saved.append(entry)
                self.assertEqual(events, [(2, b"nested seek sample"), (1, b"tail"),
                                          (2, b"nested seek sample")])
                self.assertEqual([e.read() for e in saved], [body for _, body in events])

    def test_invalid_last_group_resumes_outer_parent(self):
        child = self.make_tar([("item", b"A")])
        parent = self.make_tar([("a.001", child), ("b.001", b"invalid"), ("after", b"ok")])
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "root.tar"
            path.write_bytes(self.make_tar([("parent.tar", parent), ("outer", b"tail")]))
            for mode in ("stream", "spool", "replay", "cache"):
                with self.subTest(mode=mode):
                    faults = []
                    archive_r.on_fault(faults.append)
                    options = dict(formats=["tar"], nested_read=mode)
                    if mode != "stream":
                        options["nested_read_limit"] = 1_000_000
                    if mode == "cache":
                        options["nested_cache_bytes"] = 2048
                    seen = []
                    for entry in archive_r.Traverser(str(path), **options):
                        if entry.name.endswith(".001"):
                            entry.set_multi_volume_group(entry.name)
                        elif entry.name in ("after", "item", "outer"):
                            seen.append((entry.name, entry.depth, entry.read()))
                    self.assertEqual(seen, [("after", 2, b"ok"), ("item", 3, b"A"), ("outer", 1, b"tail")])
                    self.assertEqual([fault["hierarchy"][1:] for fault in faults], [["parent.tar", ["b.001"]]])

    def test_nested_read_limits(self):
        for kwargs in (dict(nested_read="unknown"), dict(nested_read="spool"),
                       dict(nested_read_limit=1), dict(nested_read="cache", nested_read_limit=1),
                       dict(nested_read="replay", nested_read_limit=-1)):
            with self.subTest(**kwargs), self.assertRaises(ValueError):
                archive_r.Traverser(self.simple_archive, **kwargs)

        child = self.make_tar([("same", b"body")])
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "outer.tar"
            path.write_bytes(self.make_tar([("child.tar", child), ("after", b"tail")]))
            faults = []
            archive_r.on_fault(faults.append)
            for mode in ("spool", "replay", "cache"):
                with self.subTest(mode=mode, limit=32):
                    faults.clear()
                    options = dict(nested_read=mode, nested_read_limit=32, formats=["tar"])
                    if mode == "cache":
                        options["nested_cache_bytes"] = 64
                    seen = []
                    for entry in archive_r.Traverser(path_hierarchy=[str(path)], **options):
                        if entry.depth:
                            seen.append(entry.name)
                        if entry.name == "after":
                            self.assertEqual(entry.read(), b"tail")
                    self.assertEqual(seen, ["child.tar", "after"])
                    self.assertEqual([f["hierarchy"] for f in faults], [[str(path), "child.tar"]])
                    self.assertIn("nested_read_limit exceeded", faults[0]["message"])
                    self.assertIn("source_offset=32", faults[0]["message"])

            with self.subTest(saved=True):
                faults.clear()
                saved = []
                for entry in archive_r.Traverser(str(path), nested_read="spool", nested_read_limit=len(child)):
                    if entry.name == "same":
                        saved.append(entry)
                        self.assertEqual(entry.read(), b"body")
                    if entry.name == "after":
                        entry.set_descent(False)
                self.assertFalse(faults)
                self.assertEqual(len(saved), 1)
                with self.assertRaises(ValueError):
                    saved[0].read()
                self.assertEqual([f["hierarchy"] for f in faults], [[str(path), "child.tar"]])
                self.assertIn("nested_read_limit exceeded", faults[0]["message"])
                self.assertIn("source_offset=0", faults[0]["message"])

    def test_budget_is_shared_by_roots_and_reset_per_iteration(self):
        child = self.make_tar([("body", b"ok")])
        directory = self.archive_directory()
        roots = [directory / name for name in ("first.tar", "second.tar")]
        for path in roots:
            path.write_bytes(self.make_tar([("child.tar", child)]))
        traverser = archive_r.Traverser([str(path) for path in roots], formats=["tar"],
                                        nested_read="spool", nested_read_limit=len(child))
        faults = []
        archive_r.on_fault(faults.append)
        for _ in range(2):
            faults.clear()
            seen = [(entry.path_hierarchy[0], entry.read()) for entry in traverser if entry.name == "body"]
            self.assertEqual(seen, [(str(roots[0]), b"ok")])
            self.assertEqual([f["hierarchy"] for f in faults], [[str(roots[1]), "child.tar"]])
            self.assertIn("nested_read_limit exceeded", faults[0]["message"])

    def test_saved_read_reports_one_fault_per_failure(self):
        directory = self.archive_directory()
        path = directory / "outer.tar"
        child = self.make_tar([("body", b"data")])
        path.write_bytes(self.make_tar([("a.001", child[:514]), ("a.002", child[514:])]))
        saved = []
        for entry in archive_r.Traverser(str(path), formats=["tar"]):
            if entry.name.startswith("a."):
                entry.set_multi_volume_group("a")
            elif entry.name == "body":
                entry.set_descent(False)
                saved.append(entry)
        self.assertEqual(len(saved), 1)
        path.write_bytes(self.make_tar([("a.001", child[:514])]))
        faults = []
        archive_r.on_fault(faults.append)
        with self.assertRaises(ValueError):
            saved[0].read()
        self.assertEqual([f["hierarchy"] for f in faults], [[str(path), "a.002"]])
        self.assertIn("requested stream part", faults[0]["message"])

        path.write_bytes(self.make_tar([("body", b"x" * 150000)]))
        saved = []
        for entry in archive_r.Traverser(str(path), formats=["tar"]):
            if entry.name == "body":
                entry.set_descent(False)
                saved.append(entry)
        self.assertEqual(len(saved), 1)
        with path.open("r+b") as stream:
            stream.truncate(100000)
        faults.clear()
        with self.assertRaises(ValueError):
            saved[0].read()
        self.assertEqual([f["hierarchy"] for f in faults], [[str(path), "body"]])
        self.assertIn("Failed to read data", faults[0]["message"])

    def test_entry_read_full_payload(self):
        """Entry.read() without size should return the entire file payload"""
        with self.create_traverser([self.simple_archive]) as traverser:
            target = None
            for entry in traverser:
                if entry.depth >= 1 and entry.is_file and 0 < entry.size <= 4096:
                    target = entry
                    break

            self.assertIsNotNone(target, "No suitable file entry found for read() test")
            payload = target.read()
            self.assertIsInstance(payload, bytes)
            self.assertEqual(target.size, len(payload))
            self.assertEqual(b"", target.read())

    def test_entry_read_with_size_argument(self):
        """Entry.read(size) should stream in bounded chunks"""
        with self.create_traverser([self.simple_archive]) as traverser:
            target = None
            for entry in traverser:
                if entry.depth >= 1 and entry.is_file and entry.size >= 64:
                    target = entry
                    break

            self.assertIsNotNone(target, "No suitable file entry found for chunked read() test")
            chunk_size = max(1, min(target.size // 4, 64 * 1024))
            collected = bytearray()
            while True:
                chunk = target.read(chunk_size)
                self.assertIsInstance(chunk, bytes)
                if not chunk:
                    break
                self.assertLessEqual(len(chunk), chunk_size)
                collected.extend(chunk)
            self.assertEqual(target.size, len(collected))

    def test_entry_multiple_reads_exhaust_payload(self):
        """Repeated read() calls should eventually return EOF"""
        with self.create_traverser([self.simple_archive]) as traverser:
            target = None
            for entry in traverser:
                if entry.depth >= 1 and entry.is_file and entry.size >= 64:
                    target = entry
                    break

            self.assertIsNotNone(target, "No suitable file entry found for repeated read test")
            chunk1 = target.read(16)
            chunk2 = target.read(16)
            remainder = target.read()
            self.assertGreater(len(chunk1), 0)
            self.assertGreater(len(chunk2), 0)
            self.assertEqual(target.size, len(chunk1) + len(chunk2) + len(remainder))
            self.assertEqual(b"", target.read())

    def test_path_hierarchy_component_values(self):
        """Ensure path_hierarchy captures absolute archive and relative entry components"""
        archive_abs = os.path.abspath(self.simple_archive)
        with self.create_traverser([self.simple_archive]) as traverser:
            entry = next(e for e in traverser if e.depth >= 1)

        hierarchy = entry.path_hierarchy
        self.assertIsInstance(hierarchy, list)
        self.assertGreater(len(hierarchy), 1)
        self.assertEqual(archive_abs, hierarchy[0])
        self.assertEqual(entry.name, self._expected_entry_name(entry))

        self.assertEqual(entry.path, "/".join(hierarchy))
    
    def test_set_descent(self):
        """Test per-entry descent control"""
        entries_with_skip = []
        with self.create_traverser([self.simple_archive]) as traverser:
            for i, entry in enumerate(traverser):
                entries_with_skip.append(entry.path)
                if i == 0:
                    entry.set_descent(False)
        
        self.assertGreater(len(entries_with_skip), 0)
    
    def test_entry_repr(self):
        """Test Entry repr"""
        with self.create_traverser([self.simple_archive]) as traverser:
            entry = next(iter(traverser))
            repr_str = repr(entry)
            self.assertIn('Entry', repr_str)
            self.assertIn('path=', repr_str)
            self.assertIn('size=', repr_str)
            self.assertIn('depth=', repr_str)
    
    def test_list_comprehension(self):
        """Test using list comprehension"""
        paths = [entry.path for entry in self.create_traverser([self.simple_archive])]
        self.assertGreater(len(paths), 0)
        self.assertTrue(all(isinstance(p, str) for p in paths))
    
    def test_filter_files(self):
        """Test filtering files"""
        # Collect file information during iteration, not Entry objects
        files = []
        for e in self.create_traverser([self.simple_archive]):
            if e.is_file:
                files.append({'path': e.path, 'is_file': e.is_file})
        
        self.assertGreater(len(files), 0)
        self.assertTrue(all(f['is_file'] for f in files))

    def test_traverser_with_options(self):
        """Ensure optional passphrases and formats arguments are accepted"""
        traverser = self.create_traverser(
            [self.simple_archive],
            passphrases=["unused-passphrase"],
            formats=["tar"],
        )
        entries = [entry.path for entry in traverser]
        self.assertGreater(len(entries), 0)
        self.assertTrue(all(isinstance(p, str) for p in entries))

    def test_metadata_selection(self):
        """Verify metadata selection and retrieval semantics"""
        traverser = self.create_traverser(
            [self.simple_archive],
            metadata_keys=["pathname", "size"],
        )
        entry = next(e for e in traverser if e.depth >= 1)

        metadata = entry.metadata
        expected_name = self._expected_entry_name(entry)
        self.assertIn("pathname", metadata)
        self.assertEqual(metadata["pathname"], expected_name)
        self.assertEqual(entry.name, expected_name)
        self.assertIn("size", metadata)
        self.assertIsInstance(metadata["size"], int)

        missing = entry.metadata_value("uid")
        self.assertIsNone(missing)

    def test_metadata_missing_value(self):
        """Ensure requested metadata absent in archive yields None"""
        traverser = self.create_traverser(
            [self.no_uid_archive],
            metadata_keys=["pathname", "uid"],
        )
        entry = next(e for e in traverser if e.depth >= 1)

        metadata = entry.metadata
        expected_name = self._expected_entry_name(entry)
        self.assertIn("pathname", metadata)
        self.assertEqual(metadata["pathname"], expected_name)
        self.assertEqual(entry.name, expected_name)
        self.assertNotIn("uid", metadata)
        self.assertIsNone(entry.metadata_value("uid"))

    def test_stream_factory_lifetime(self):
        for mode in ("stream", "spool", "replay", "cache"):
            for completion in ("eof", "break", "exception"):
                with self.subTest(mode=mode, completion=completion):
                    self.check_stream_lifetime(mode, completion)

    def check_stream_lifetime(self, mode, completion):
        streams, handles = [], []

        class Reader(archive_r.Stream):
            def open_part_io(self, part):
                handle = open(part[0], "rb")
                handles.append(handle)
                return handle

        def factory(hierarchy):
            stream = Reader(hierarchy)
            streams.append(weakref.ref(stream))
            return stream

        def traverse():
            found = False
            with archive_r.Traverser(self.simple_archive, **self.nested_options(mode)) as reader:
                for entry in reader:
                    if entry.depth == 2:
                        self.assertIsNotNone(streams[-1]())
                        if completion == "exception":
                            raise RuntimeError("stop traversal")
                        if completion == "break":
                            break
                    if entry.name == "deep.txt":
                        self.assertEqual(entry.read(), b"deep content\n")
                        found = True
                else:
                    self.assertEqual(completion, "eof")
                    self.assertTrue(found)

        archive_r.register_stream_factory(factory)
        try:
            if completion == "exception":
                with self.assertRaisesRegex(RuntimeError, "stop traversal"):
                    traverse()
            else:
                traverse()
        finally:
            archive_r.register_stream_factory(None)
        gc.collect()
        self.assertTrue(streams)
        self.assertTrue(handles)
        self.assertTrue(all(ref() is None for ref in streams))
        self.assertTrue(all(handle.closed for handle in handles))

    def test_rejected_stream_factory_lifetime(self):
        streams = []

        def factory(hierarchy):
            stream = self.PayloadStream([hierarchy[0] + ".wrong"], b"")
            streams.append(weakref.ref(stream))
            return stream

        archive_r.register_stream_factory(factory)
        try:
            with self.assertRaisesRegex(ValueError, "hierarchy provided to the factory"):
                self._collect_paths(self.simple_archive)
        finally:
            archive_r.register_stream_factory(None)
        gc.collect()
        self.assertTrue(streams)
        self.assertTrue(all(ref() is None for ref in streams))

    def test_stream_factory_with_bytes_io(self):
        expected = self._collect_paths(self.simple_archive)
        payload = Path(self.simple_archive).read_bytes()
        calls = {"count": 0}

        def factory(hierarchy):
            calls["count"] += 1
            if hierarchy[0] == os.path.abspath(self.simple_archive):
                return self.PayloadStream(hierarchy, payload)
            return None

        archive_r.register_stream_factory(factory)
        actual = self._collect_paths(self.simple_archive)
        self.assertEqual(expected, actual)
        self.assertEqual(1, calls["count"])

    def test_stream_factory_path_override(self):
        virtual = self.simple_archive + ".virtual"
        expected = [
            path.replace(self.simple_archive, virtual, 1)
            for path in self._collect_paths(self.simple_archive)
        ]

        def factory(hierarchy):
            if hierarchy[0] == os.path.abspath(virtual):
                return self.PayloadStream(hierarchy, Path(self.simple_archive).read_bytes())
            return None

        archive_r.register_stream_factory(factory)
        actual = self._collect_paths(virtual)
        self.assertEqual(expected, actual)

    def test_stream_factory_with_custom_stream_without_seek(self):
        expected = self._collect_paths(self.simple_archive)
        payload = Path(self.simple_archive).read_bytes()
        calls = {"count": 0}

        def factory(hierarchy):
            absolute = os.path.abspath(self.simple_archive)
            if hierarchy[0] != absolute:
                return None
            calls["count"] += 1
            return self.PayloadStream(hierarchy, payload)

        archive_r.register_stream_factory(factory)
        actual = self._collect_paths(self.simple_archive)
        self.assertEqual(expected, actual)
        self.assertEqual(1, calls["count"])

    def test_stream_factory_multi_volume_custom_stream(self):
        class RecordingStream(archive_r.Stream):
            def __init__(self, hierarchy):
                super().__init__(hierarchy, supports_seek=True)
                self.requests = []

            def open_part_io(self, part_hierarchy):
                head = part_hierarchy[0]
                self.requests.append(head)
                return open(head, 'rb')

        parts_hierarchy = [[part for part in self.multi_volume_parts]]
        archive_r.register_stream_factory(None)
        expected = self._collect_paths(parts_hierarchy)

        streams = []

        def factory(hierarchy):
            head = hierarchy[0]
            self.assertIsInstance(head, list)
            stream = RecordingStream(hierarchy)
            streams.append(stream)
            return stream

        try:
            archive_r.register_stream_factory(factory)
            actual = self._collect_paths(parts_hierarchy)
            self.assertEqual(expected, actual)
            self.assertTrue(streams)
            self.assertEqual(self.multi_volume_parts, streams[0].requests)
        finally:
            archive_r.register_stream_factory(None)

    def test_stream_factory_requires_callable(self):
        """register_stream_factory should reject non-callables"""
        with self.assertRaises(TypeError):
            archive_r.register_stream_factory("invalid")

    def test_stream_factory_seekable_without_rewind(self):
        """Streams with seek/tell but no rewind should be accepted"""
        expected = self._collect_paths(self.simple_archive)
        payload = Path(self.simple_archive).read_bytes()
        streams = []

        class TrackingBuffer(io.BytesIO):
            def __init__(self, owner, data: bytes):
                super().__init__(data)
                self._owner = owner

            def seek(self, offset: int, whence: int = io.SEEK_SET) -> int:
                self._owner.seek_calls += 1
                return super().seek(offset, whence)

        class SeekableOnlyStream(archive_r.Stream):
            def __init__(self, hierarchy, data: bytes):
                super().__init__(hierarchy, supports_seek=True)
                self._data = data
                self.seek_calls = 0

            def open_part_io(self, _hierarchy):
                return TrackingBuffer(self, self._data)

        def factory(hierarchy):
            if hierarchy[0] == os.path.abspath(self.simple_archive):
                stream = SeekableOnlyStream(hierarchy, payload)
                streams.append(stream)
                return stream
            return None

        archive_r.register_stream_factory(factory)
        actual = self._collect_paths(self.simple_archive)
        self.assertEqual(expected, actual)
        self.assertTrue(streams)
        self.assertTrue(any(stream.seek_calls >= 1 for stream in streams))

    def test_stream_factory_rejects_non_file_like_results(self):
        """Stream factory results must be file-like (provide read()) or None"""

        def factory(_hierarchy):
            return object()

        try:
            archive_r.register_stream_factory(factory)
            with self.assertRaises(TypeError):
                self._collect_paths(self.simple_archive)
        finally:
            archive_r.register_stream_factory(None)

    def test_multi_volume_grouping(self):
        """Verify multi-volume archives can be grouped and traversed"""
        part_paths = []
        for entry in self.create_traverser([self.multi_volume_archive]):
            filename = Path(entry.path).name
            if self._is_multi_volume_part(filename):
                part_paths.append(entry.path)

        self.assertGreater(len(part_paths), 0)

        entries_inside = []
        for entry in self.create_traverser([self.multi_volume_archive]):
            filename = Path(entry.path).name
            if self._is_multi_volume_part(filename):
                entry.set_multi_volume_group(
                    self._multi_volume_base(filename),
                    order="given",
                )
            if entry.depth > 1:
                entries_inside.append(entry.path)

        self.assertGreater(len(entries_inside), 0)

    def test_multi_root_traversal(self):
        """Ensure multiple roots are fully traversed"""
        paths = [self.simple_archive, self.directory_path]
        entries = list(self.create_traverser(paths))
        self.assertEqual(len(entries), 21)

        counts = {self.simple_archive: 0, self.directory_path: 0}
        
        # Normalize paths for comparison to handle potential separator differences (e.g. Windows vs MSYS2)
        simple_archive_norm = os.path.normpath(self.simple_archive)
        directory_path_norm = os.path.normpath(self.directory_path)

        for entry in entries:
            root_component = os.path.normpath(entry.path_hierarchy[0])
            
            # Check simple_archive
            if root_component == simple_archive_norm or root_component.startswith(simple_archive_norm + os.sep):
                counts[self.simple_archive] += 1
            # Check directory_path
            elif root_component == directory_path_norm or root_component.startswith(directory_path_norm + os.sep):
                counts[self.directory_path] += 1
            else:
                self.fail(f"Unexpected root component: {root_component} (expected matches for {simple_archive_norm} or {directory_path_norm})")

        self.assertEqual(counts[self.simple_archive], 11)
        self.assertEqual(counts[self.directory_path], 10)

    def test_large_archive_entry_count(self):
        """Stress archive should enumerate hundreds of entries without error"""
        entries = list(self.create_traverser([self.stress_archive]))
        self.assertGreaterEqual(len(entries), 300)
        self.assertGreater(len(entries), 0)
        max_depth = max(entry.depth for entry in entries)
        self.assertGreaterEqual(max_depth, 8)

    def test_fault_callback_receives_nested_fault(self):
        """Verify faults propagate through archive_r.on_fault"""
        captured = []

        def handler(fault):
            captured.append(fault)

        archive_r.on_fault(handler)
        saw_ok = False
        try:
            for entry in self.create_traverser([self.broken_archive]):
                if entry.name == 'ok.txt':
                    saw_ok = True
        finally:
            archive_r.on_fault(None)

        self.assertTrue(saw_ok, 'Expected to enumerate ok.txt even when faults occur')
        self.assertTrue(captured, 'Fault callback did not receive any faults')
        self.assertTrue(any('corrupt_inner.tar' in fault.get('path', '') for fault in captured))


class ItemResult(unittest.TextTestResult):
    """Report subtests in place of their parent, including individual failures."""

    def startTest(self, test):
        self.has_subtests = False
        super().startTest(test)

    def record(self, test, status):
        if isinstance(test, unittest.TestCase) and hasattr(test, "test_case"):
            self.has_subtests = True
            name = test.test_case._testMethodName
            parameters = ", ".join(f"{key}={value!r}" for key, value in test.params.items())
            name += f"[{parameters}]"
        elif self.has_subtests and status == "passed":
            return
        else:
            name = test._testMethodName
        with open(os.environ["ARCHIVE_R_CASE_LOG"], "a", encoding="utf-8") as log:
            print(status, "python", name, sep="\t", file=log)

    def addSubTest(self, test, subtest, err):
        self.record(subtest, "passed" if err is None else "failed")
        super().addSubTest(test, subtest, err)

    def addSkip(self, test, reason):
        self.record(test, "skipped")
        super().addSkip(test, reason)

    def addSuccess(self, test):
        self.record(test, "passed")
        super().addSuccess(test)

    def addError(self, test, err):
        self.record(test, "failed")
        super().addError(test, err)

    def addFailure(self, test, err):
        self.record(test, "failed")
        super().addFailure(test, err)


if __name__ == '__main__':
    runner = unittest.TextTestRunner(resultclass=ItemResult) if os.getenv("ARCHIVE_R_CASE_LOG") else None
    unittest.main(testRunner=runner)

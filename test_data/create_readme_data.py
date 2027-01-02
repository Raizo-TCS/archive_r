# SPDX-License-Identifier: MIT
"""Recreate the small README input with no external archiver."""
import base64
import io
import tarfile
from pathlib import Path


# 7-Zip 23.01, Copy method, no timestamps. Only body.txt is present.
CHILD = base64.b64decode(
    "N3q8ryccAATXhKbmEgAAAAAAAAA+AAAAAAAAAJWuOiluZXN0ZWQgc2VlayBzYW1wbGUBBAYAAQkS"
    "AAcLAQABAQAMEgAICgF68TL+AAAFARETAGIAbwBkAHkALgB0AHgAdAAAABkAFQYBACCAtIEAAA==")


def main():
    with tarfile.open(Path(__file__).with_name("readme.tar"), "w", format=tarfile.USTAR_FORMAT) as archive:
        for name, data in [("notes.txt", b"find the needle"), ("docs.7z.002", CHILD[40:]), ("docs.7z.001", CHILD[:40])]:
            header = tarfile.TarInfo(name)
            header.size = len(data)
            archive.addfile(header, io.BytesIO(data))


if __name__ == "__main__":
    main()

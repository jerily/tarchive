"""Build independent TAR and ZIP fixtures and check the extracted filesystem."""
import io
import os
from pathlib import Path
import stat
import subprocess
import sys
import tarfile
import tempfile
import zipfile

shell, library = sys.argv[1:]
test = Path(__file__).with_name("archives.tcl").resolve()
contents = bytes(range(256)) * 2000
mtime = 1700000000
with tempfile.TemporaryDirectory(prefix="tarchive tests ") as temporary:
    root = Path(temporary).resolve()
    with tarfile.open(root / "example.tar.gz", "w:gz") as archive:
        for name, data in (("bundle", None), ("bundle/data.bin", contents),
                           ("single.txt", b"single"), ("bundle/~literal", b"tilde"),
                           ("bundle/café.txt", b"unicode")):
            entry = tarfile.TarInfo(name)
            entry.mtime = mtime
            entry.mode = 0o751
            if data is None:
                entry.type = tarfile.DIRTYPE
                archive.addfile(entry)
            else:
                entry.size = len(data)
                archive.addfile(entry, io.BytesIO(data))
        for name, kind, target in (("hard", tarfile.LNKTYPE, "bundle/data.bin"),
                                   ("symbolic", tarfile.SYMTYPE, "data.bin")):
            link = tarfile.TarInfo("bundle/" + name)
            link.type, link.linkname = kind, target
            archive.addfile(link)
    with zipfile.ZipFile(root / "-example.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("bundle/item.txt", b"zip")
    for name, member, link in (("bad.tar", "a/../b", None), ("bad-link.tar", "hard", "../b")):
        with tarfile.open(root / name, "w") as archive:
            entry = tarfile.TarInfo(member)
            if link:
                entry.type, entry.linkname = tarfile.LNKTYPE, link
            archive.addfile(entry)
    subprocess.run([shell, str(test), library], cwd=root, check=True, timeout=60)
    extracted = root / "out" / "data.bin"
    assert extracted.read_bytes() == contents
    assert stat.S_IMODE(extracted.stat().st_mode) == 0o751
    assert int(extracted.stat().st_mtime) == mtime
    assert (root / "out" / "hard").samefile(extracted)
    assert os.readlink(root / "out" / "symbolic") == "data.bin"
    assert (root / "out" / "~literal").read_bytes() == b"tilde"
    assert (root / "out" / "café.txt").read_bytes() == b"unicode"
    assert (root / "out" / "single.txt").read_bytes() == b"single"
    assert (root / "plain" / "bundle" / "data.bin").read_bytes() == contents
    assert (root / "zip-output" / "item.txt").read_bytes() == b"zip"
    assert not (root / "stripped" / "single.txt").exists()
    assert not (root / "bad-output" / "b").exists()

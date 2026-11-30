# tarchive

tarchive is a Tcl extension for inspecting and extracting archives with libarchive. It reads formats and compression filters supported by the linked libarchive, including TAR and ZIP.

```tcl
package require tarchive 0.1.0
foreach member [tarchive::entries release.tar.gz] {
    puts [dict get $member path]
}
tarchive::extract -stripcomponents 1 -- release.tar.gz source
```

## Commands

`tarchive::entries ?--? archive` returns a list of dictionaries in archive order. Each dictionary contains `path`, `type`, and numeric permission `mode`. It includes `size` in bytes, `mtime` in Unix seconds, and link `target` when supplied by the archive. Types include `file`, `directory`, `symlink`, `hardlink`, `fifo`, `character`, `block`, `socket`, and `unknown`.

`tarchive::extract ?options? ?--? archive directory` streams entries to disk and returns an empty string on success. It creates containing directories, preserves file modes and modification times, and supports symbolic and hard links. Both arguments name native filesystem paths.

| Option | Meaning |
| --- | --- |
| `-stripcomponents count` | Remove this many leading path components. Skip entries with no remaining name. The default is zero. |
| `-keeptoplevel boolean` | Keep single-component files and links that stripping would otherwise skip. The default is false. |
| `-onentry commandPrefix` | Before writing an entry, invoke the prefix with its archive pathname and mapped destination. A relative destination directory produces a relative callback pathname. |
| `-onwarning commandPrefix` | Invoke the prefix with the stage (`reader`, `writer`, or `data`) and libarchive's warning message. |

Callbacks run at global scope. A callback error stops extraction. Archive errors identify their category in Tcl's `-errorcode` as `TARCHIVE READ`, `TARCHIVE WRITE`, `TARCHIVE PATH`, or `TARCHIVE OPTION`. Extraction may replace existing files and can leave completed entries behind on error. Absolute member names and parent-directory components are rejected. Symbolic link targets retain their original spelling, and libarchive's secure symlink checks apply while writing members.

## Build and install

Install CMake 3.22 or newer, a C compiler, Tcl 8.6 or Tcl 9 development files, and libarchive 3.3 or newer. Build against the Tcl major version used by the application. The test suite also uses Python 3.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix "$HOME/.local"
```

The loadable extension and its `pkgIndex.tcl` install under `lib/tarchive0.1.0`. Add the installation's `lib` directory to Tcl's `auto_path` if needed. To choose a Tcl installation, set the CMake variables `TCL_INCLUDE_PATH` and `TCL_LIBRARY_DIR`.

For embedding, configure with `-DBUILD_SHARED_LIBS=OFF`, link `libtarchive.a`, Tcl and libarchive (including the codec libraries used by static libarchive), and call `Tarchive_Init(interp)` after initializing Tcl. This registers the same package and commands in that interpreter.

The package is distributed under the [MIT license](LICENSE).

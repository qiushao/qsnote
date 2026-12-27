#!/usr/bin/env bash
# Run from the repository root with the unpacked or installed /usr prefix.
set -euo pipefail

prefix=${1:?Expected installation prefix}
if grep -rInE 'GuiPrivate|QZipReader|QZipWriter|private/q(zipreader|zipwriter|fontengine|textengine)_p\.h|\bQTextEngine\b|\bQFontEngine\b|->engine\(' \
    CMakeLists.txt src/CMakeLists.txt src/core third_party/vtextedit/src third_party/vtextedit/tests/test_markdownfolding; then
    echo 'Qt private API in project sources' >&2
    exit 1
else
    test "$?" -eq 1
fi

check_imports() {
    local imports
    [[ -f "$1" ]] || { echo "Missing binary: $1" >&2; exit 1; }
    imports=$(nm -DCu "$1")
    if grep -E '@Qt_[^ ]*PRIVATE_API' <<< "$imports"; then
        echo "Qt private imports in $1" >&2
        exit 1
    else
        test "$?" -eq 1
    fi
}

check_imports "$prefix/bin/qsnote"
found=false
for lib in "$prefix"/lib{,64}/libVTextEdit.so.* "$prefix"/lib/*/libVTextEdit.so.*; do
    [[ -f "$lib" && ! -L "$lib" ]] || continue
    check_imports "$lib"
    found=true
done
if [[ "$found" == false ]]; then
    echo "Missing versioned VTextEdit library under $prefix" >&2
    exit 1
fi

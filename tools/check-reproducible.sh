#!/usr/bin/env bash
# Reproducible-build check: builds one commit twice, in two different
# directories, and compares the results byte for byte.
#
#   tools/check-reproducible.sh            # HEAD (committed state only: it clones)
#   tools/check-reproducible.sh v0.3.0     # a tag or any commit
#   KEEP=1 tools/check-reproducible.sh     # keep the build trees for diffing
#
# Compared: the .deb (CPack), and every ELF file and data file inside it.
# On a difference it prints which files differ; install diffoscope
# (apt install diffoscope) for a readable diff of the two .deb files.
#
# Linux only (the .deb and the daemon are Linux-only). Exit status 0 means
# reproducible.
set -euo pipefail

src=$(git rev-parse --show-toplevel)
commit=$(git -C "$src" rev-parse "${1:-HEAD}")
cxx=${CXX:-g++-14}
command -v "$cxx" >/dev/null || cxx=g++

# Everything that leaks into a build from the environment, pinned.
SOURCE_DATE_EPOCH=$(git -C "$src" log -1 --format=%ct "$commit")
export SOURCE_DATE_EPOCH LC_ALL=C TZ=UTC
umask 022

work=$(mktemp -d "${TMPDIR:-/tmp}/chesscpp-repro.XXXXXX")
[[ -n "${KEEP:-}" ]] || trap 'rm -rf "$work"' EXIT

# Two builds whose paths differ in name *and* length, so any embedded path shows.
dirs=("$work/one/src" "$work/second-build/nested/src")
targets=(chess_analyzerd chess_analyze chess_plugin_material chess_plugin_center chess_book)

for d in "${dirs[@]}"; do
    echo "== building $commit in $d"
    git clone -q --no-hardlinks "$src" "$d"
    git -C "$d" checkout -q "$commit"
    cmake -S "$d" -B "$d/build" -G Ninja -Wno-dev \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER="$cxx" \
        -DCHESSCPP_BUILD_APP=OFF -DCHESSCPP_HARDEN=ON -DCHESSCPP_REPRODUCIBLE=ON >"$d.configure.log"
    cmake --build "$d/build" --target "${targets[@]}" >"$d.build.log"
    (cd "$d/build" && cpack -G DEB >"$d.cpack.log")
    mkdir -p "$d.deb-root"
    dpkg-deb -x "$d"/build/*.deb "$d.deb-root"
done

a="${dirs[0]}" b="${dirs[1]}"
deb_a=$(ls "$a"/build/*.deb) deb_b=$(ls "$b"/build/*.deb)
status=0

echo
echo "== files in the package"
while IFS= read -r rel; do
    if cmp -s "$a.deb-root/$rel" "$b.deb-root/$rel"; then
        printf '  same    %s  %s\n' "$(sha256sum <"$a.deb-root/$rel" | cut -c1-16)" "$rel"
    else
        printf '  DIFFER  %s\n' "$rel"
        status=1
    fi
done < <(cd "$a.deb-root" && find . -type f | sort)

echo
echo "== the .deb itself"
sha_a=$(sha256sum <"$deb_a" | cut -d' ' -f1)
sha_b=$(sha256sum <"$deb_b" | cut -d' ' -f1)
echo "  $sha_a  $(basename "$deb_a") (build 1)"
echo "  $sha_b  $(basename "$deb_b") (build 2)"
if [[ "$sha_a" != "$sha_b" ]]; then
    status=1
    if command -v diffoscope >/dev/null; then
        diffoscope "$deb_a" "$deb_b" | head -100 || true
    else
        echo "  (the .deb files differ; apt install diffoscope for details, KEEP=1 to keep $work)"
        echo "  members, build 1:"; ar tv "$deb_a" | sed 's/^/    /'
        echo "  members, build 2:"; ar tv "$deb_b" | sed 's/^/    /'
    fi
fi

echo
if [[ $status -eq 0 ]]; then
    echo "REPRODUCIBLE: $(basename "$deb_a") sha256 $sha_a (SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH)"
else
    echo "NOT REPRODUCIBLE (KEEP=1 to keep the trees in $work)"
fi
exit $status

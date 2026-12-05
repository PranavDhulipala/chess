#!/usr/bin/env bash
# abi_check.sh: is NEW a drop-in replacement for OLD? Compares the exported
# (dynamic) symbols of two builds of a shared library.
#
#   tools/abi_check.sh [options] OLD NEW
#   tools/abi_check.sh --dump [--filter REGEX] LIB > list.symbols
#
# OLD and NEW are shared libraries (.so) or symbol lists written by --dump
# (files ending in .symbols or .txt; '#' lines are comments).
#
# Options:
#   --filter REGEX  compare only symbols whose demangled name matches REGEX
#                   (grep -E), e.g. '^chess::' to ignore std:: template
#                   instantiations that leak out of libstdc++ headers
#   --strict        additions are a failure too (exit 1). For a committed
#                   baseline: the list must match exactly, so a new export is
#                   a conscious decision (update the baseline in the same commit)
#   --nm-only       do not use abidiff even if it is installed
#   --dump          print the symbol list of the one LIB given, and exit
#
# Exit status:
#   0  compatible: nothing removed or changed (additions are fine)
#   1  breaking: symbols removed or changed (or, with --strict, any difference)
#   2  usage error, unreadable input or missing tool
#
# How it decides. With abidiff (libabigail) installed and two libraries to
# compare, it runs abidiff, which also sees type and layout changes when the
# libraries have debug info (-g). Otherwise it falls back to a sorted,
# demangled `nm -D --defined-only` list: a removed function, a changed C++
# signature (the mangled name changes) or a resized exported variable shows up
# as a removed line. What the fallback cannot see: a changed struct layout or
# a changed C function signature (C names don't encode types). That is what
# struct_size, versioned entry points and reviews are for (docs/api/versioning.md).
#
# Two git revisions: see docs/api/versioning.md, "Checking ABI compatibility".

set -u
set -o pipefail

usage() {
    sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

filter=''
strict=0
nm_only=0
dump=0
args=()
while [ $# -gt 0 ]; do
    case "$1" in
        --filter) [ $# -ge 2 ] || usage; filter="$2"; shift 2 ;;
        --strict) strict=1; shift ;;
        --nm-only) nm_only=1; shift ;;
        --dump) dump=1; shift ;;
        -h|--help) usage ;;
        --) shift; args+=("$@"); break ;;
        -*) echo "abi_check: unknown option $1" >&2; usage ;;
        *) args+=("$1"); shift ;;
    esac
done

is_list() { case "$1" in *.symbols|*.txt) return 0 ;; *) return 1 ;; esac; }

# Prints the sorted, demangled symbol list of a library or a list file.
symbols() {
    local input="$1" raw
    if [ ! -r "$input" ]; then
        echo "abi_check: cannot read $input" >&2
        return 2
    fi
    if is_list "$input"; then
        raw=$(grep -v '^[[:space:]]*#' "$input" | sed '/^[[:space:]]*$/d') || true
    else
        command -v nm >/dev/null || { echo "abi_check: nm not found (install binutils)" >&2; return 2; }
        # nm -S: "address [size] type name". Functions: just the name. Data:
        # the name plus its size, so a resized exported variable is a change.
        raw=$(nm -D --defined-only -S -C "$input" 2>/dev/null | sed -nE \
            -e 's/^[0-9a-fA-F]+ 0*([0-9a-fA-F]+) [BbDdGgRrSsVvu] (.*)$/\2 [data, size 0x\1]/p' \
            -e 't' \
            -e 's/^[0-9a-fA-F]+ ([0-9a-fA-F]+ )?[A-Za-z] (.*)$/\2/p') \
            || { echo "abi_check: nm failed on $input (not a shared library?)" >&2; return 2; }
    fi
    if [ -n "$filter" ]; then
        raw=$(printf '%s\n' "$raw" | grep -E -- "$filter") || true
    fi
    printf '%s\n' "$raw" | sed '/^$/d' | LC_ALL=C sort -u
}

if [ $dump -eq 1 ]; then
    [ ${#args[@]} -eq 1 ] || usage
    list=$(symbols "${args[0]}") || exit 2
    echo "# Exported symbols of $(basename "${args[0]}"), written by tools/abi_check.sh --dump${filter:+ --filter '$filter'}"
    printf '%s\n' "$list" | sed '/^$/d'
    exit 0
fi

[ ${#args[@]} -eq 2 ] || usage
old="${args[0]}"
new="${args[1]}"

# abidiff: only for two real libraries, and only when its answer is the one
# asked for (it knows nothing about --strict or --filter).
if [ $nm_only -eq 0 ] && [ $strict -eq 0 ] && [ -z "$filter" ] && ! is_list "$old" && ! is_list "$new" \
    && command -v abidiff >/dev/null; then
    for f in "$old" "$new"; do [ -r "$f" ] || { echo "abi_check: cannot read $f" >&2; exit 2; }; done
    abidiff "$old" "$new"
    rc=$?
    # abidiff's status is a bit mask: 1 error, 2 usage error, 4 ABI change,
    # 8 incompatible ABI change. A change that is not incompatible (an
    # added function) is compatible.
    if [ $((rc & 3)) -ne 0 ]; then exit 2; fi
    if [ $((rc & 8)) -ne 0 ]; then echo "abi_check: INCOMPATIBLE (abidiff)"; exit 1; fi
    echo "abi_check: compatible (abidiff)"
    exit 0
fi

old_list=$(symbols "$old") || exit 2
new_list=$(symbols "$new") || exit 2
removed=$(LC_ALL=C comm -23 <(printf '%s\n' "$old_list" | sed '/^$/d') <(printf '%s\n' "$new_list" | sed '/^$/d'))
added=$(LC_ALL=C comm -13 <(printf '%s\n' "$old_list" | sed '/^$/d') <(printf '%s\n' "$new_list" | sed '/^$/d'))

count() { if [ -z "$1" ]; then echo 0; else printf '%s\n' "$1" | wc -l | tr -d ' '; fi; }
n_old=$(count "$old_list")
n_removed=$(count "$removed")
n_added=$(count "$added")

echo "abi_check: $old -> $new ($n_old symbols compared${filter:+, filter '$filter'})"
if [ "$n_removed" -gt 0 ]; then
    echo "Removed or changed ($n_removed): programs linked against the old library will fail to load"
    printf '%s\n' "$removed" | sed 's/^/  - /'
fi
if [ "$n_added" -gt 0 ]; then
    echo "Added ($n_added):"
    printf '%s\n' "$added" | sed 's/^/  + /'
fi

if [ "$n_removed" -gt 0 ]; then
    echo "abi_check: BREAKING"
    exit 1
fi
if [ $strict -eq 1 ] && [ "$n_added" -gt 0 ]; then
    echo "abi_check: new exports are not in the baseline. If they are meant to be public, regenerate it:"
    echo "  tools/abi_check.sh --dump${filter:+ --filter '$filter'} <lib> > <baseline>"
    exit 1
fi
echo "abi_check: compatible"
exit 0

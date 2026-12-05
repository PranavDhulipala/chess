#!/usr/bin/env bash
# Checks the hardening properties of ELF binaries (a small checksec).
#
#   tools/check-hardening.sh build/linux-gcc-harden/stage/bin/* build/linux-gcc-harden/stage/lib/chesscpp/plugins/*.so
#   tools/check-hardening.sh --dir build/linux-gcc-harden          # every ELF executable/.so under it
#
# Per file:
#   PIE        ELF type DYN with an interpreter (executables); .so files are always position independent
#   RELRO      a GNU_RELRO segment (partial) + BIND_NOW (full)
#   NX         GNU_STACK is not executable
#   CANARY     references __stack_chk_fail (needs at least one function with a buffer)
#   FORTIFY    references a *_chk function (needs a call the compiler could check)
#   CET        .note.gnu.property says IBT and SHSTK (x86-64; all objects must have it)
#
# CANARY and FORTIFY are evidence, not proof: a program without arrays or
# string functions has nothing to protect. The script fails (exit 1) if PIE,
# full RELRO or NX is missing, and warns about the rest.
set -uo pipefail

need() { command -v "$1" >/dev/null || { echo "error: $1 not found (apt install binutils)"; exit 2; }; }
need readelf

files=()
if [[ "${1:-}" == "--dir" ]]; then
    dir="${2:?--dir needs a directory}"
    while IFS= read -r -d '' f; do
        if head -c 4 "$f" 2>/dev/null | grep -q $'\x7fELF'; then files+=("$f"); fi
    done < <(find "$dir" -type f \( -perm -u+x -o -name '*.so' \) ! -name '*.o' ! -path '*/CMakeFiles/*' -print0 | sort -z)
else
    files=("$@")
fi
[[ ${#files[@]} -gt 0 ]] || { echo "usage: $0 FILE... | --dir DIR"; exit 2; }

arch=$(uname -m)
status=0
printf '%-44s %-5s %-8s %-4s %-7s %-8s %-4s\n' FILE PIE RELRO NX CANARY FORTIFY CET
for f in "${files[@]}"; do
    hdr=$(readelf -h "$f" 2>/dev/null) || continue
    segs=$(readelf -lW "$f" 2>/dev/null)
    dyn=$(readelf -dW "$f" 2>/dev/null)
    syms=$(readelf --dyn-syms -W "$f" 2>/dev/null)
    notes=$(readelf -nW "$f" 2>/dev/null)

    type=$(awk '/Type:/ {print $2}' <<<"$hdr")
    # A PIE executable is ET_DYN (like a shared object); a non-PIE one is ET_EXEC.
    if [[ "$type" == "DYN" ]]; then pie=yes; else pie=no; fi

    if grep -q 'GNU_RELRO' <<<"$segs"; then
        if grep -Eq 'BIND_NOW|FLAGS_1.*NOW' <<<"$dyn"; then relro=full; else relro=partial; fi
    else
        relro=none
    fi

    if grep -E 'GNU_STACK' <<<"$segs" | grep -q 'RWE'; then nx=no; else nx=yes; fi
    if grep -q '__stack_chk_fail' <<<"$syms"; then canary=yes; else canary=no; fi
    if grep -Eq '__[a-z_]+_chk(@|$| )' <<<"$syms"; then fortify=yes; else fortify=no; fi
    if [[ "$arch" == "x86_64" ]]; then
        if grep -q 'IBT' <<<"$notes" && grep -q 'SHSTK' <<<"$notes"; then cet=yes; else cet=no; fi
    else
        cet=n/a
    fi

    printf '%-44s %-5s %-8s %-4s %-7s %-8s %-4s\n' "$(basename "$f")" "$pie" "$relro" "$nx" "$canary" "$fortify" "$cet"
    if [[ "$pie" != yes || "$relro" != full || "$nx" != yes ]]; then status=1; fi
done

if [[ $status -ne 0 ]]; then
    echo "FAIL: PIE, full RELRO and NX are required (build with -DCHESSCPP_HARDEN=ON)"
else
    echo "OK: PIE, full RELRO and NX everywhere"
fi
exit $status

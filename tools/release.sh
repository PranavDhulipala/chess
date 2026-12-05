#!/usr/bin/env bash
# Cuts a release: bumps the version, moves the changelog's "Unreleased"
# section under the new version, commits, and makes an annotated tag.
# Pushing the tag (by a human) starts .github/workflows/release.yml.
#
#   tools/release.sh 0.3.0              # dry run: shows what would change
#   tools/release.sh 0.3.0 --apply      # do it (commit + tag, no push)
#   git push origin main v0.3.0         # then, after a last look
#
# Semantic versioning (https://semver.org): MAJOR.MINOR.PATCH, optionally
# -PRERELEASE (e.g. 1.0.0-rc.1). The version lives in one place,
# project(ChessCpp VERSION ...) in CMakeLists.txt; everything else (version.hpp,
# the .deb, the SBOM, vcpkg.json) follows it.
set -euo pipefail

version="${1:-}"
apply="${2:-}"
semver='^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(-[0-9A-Za-z.-]+)?$'
if [[ ! "$version" =~ $semver ]]; then
    echo "usage: $0 MAJOR.MINOR.PATCH[-PRERELEASE] [--apply]" >&2
    exit 2
fi
core="${version%%-*}"  # CMake's project(VERSION) takes numbers only
tag="v$version"
root=$(git rev-parse --show-toplevel)
cd "$root"

fail() { echo "release: $*" >&2; exit 1; }

# ---- preconditions ---------------------------------------------------------
[[ -z "$(git status --porcelain --untracked-files=no)" ]] || fail "the working tree has uncommitted changes"
git rev-parse -q --verify "refs/tags/$tag" >/dev/null && fail "tag $tag already exists"
current=$(sed -nE 's/^project\(ChessCpp VERSION ([0-9.]+).*/\1/p' CMakeLists.txt | head -1)
[[ -n "$current" ]] || fail "cannot find project(ChessCpp VERSION ...) in CMakeLists.txt"
# Versions only go up. (Equal is fine: 1.0.0 after 1.0.0-rc.1; the tag check
# above stops a second 1.0.0.)
if [[ "$(printf '%s\n%s\n' "$current" "$core" | sort -V | head -1)" != "$current" ]]; then
    fail "$version is older than the current $current"
fi
grep -q '^## \[Unreleased\]' CHANGELOG.md || fail "CHANGELOG.md has no '## [Unreleased]' section"
unreleased=$(awk '/^## \[Unreleased\]/{f=1;next} /^## \[/{f=0} f' CHANGELOG.md | grep -c '^- ' || true)
[[ "$unreleased" -gt 0 ]] || fail "the Unreleased section of CHANGELOG.md is empty: nothing to release"

today=$(date -u +%Y-%m-%d)
echo "release $current -> $version ($tag), $unreleased changelog entries, $today"

# ---- the changes -----------------------------------------------------------
edit() {
    sed -i -E "s/^project\(ChessCpp VERSION [0-9.]+/project(ChessCpp VERSION $core/" CMakeLists.txt
    sed -i -E "s/\"version\": \"[^\"]+\"/\"version\": \"$core\"/" vcpkg.json
    # Keep a Changelog: a fresh empty Unreleased section above the new version,
    # and the compare links at the bottom.
    awk -v v="$version" -v d="$today" '
        /^## \[Unreleased\]/ && !done { print; print ""; print "## [" v "] - " d; done=1; next }
        { print }' CHANGELOG.md >CHANGELOG.md.new
    mv CHANGELOG.md.new CHANGELOG.md
    if grep -q '^\[Unreleased\]: ' CHANGELOG.md; then
        prev=$(sed -nE 's/^\[Unreleased\]: .*compare\/(.*)\.\.\.HEAD$/\1/p' CHANGELOG.md)
        base=$(sed -nE 's/^\[Unreleased\]: (.*)\/compare\/.*/\1/p' CHANGELOG.md)
        sed -i -E "s|^\[Unreleased\]: .*|[Unreleased]: $base/compare/$tag...HEAD\n[$version]: $base/compare/$prev...$tag|" CHANGELOG.md
    fi
}

if [[ "$apply" != "--apply" ]]; then
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    git worktree add -q --detach "$tmp/wt" HEAD
    (cd "$tmp/wt" && edit && git --no-pager diff --stat && git --no-pager diff -U1 -- CHANGELOG.md | head -40)
    git worktree remove --force "$tmp/wt"
    echo
    echo "dry run: nothing changed. Run again with --apply to commit and tag."
    exit 0
fi

edit
git add CMakeLists.txt vcpkg.json CHANGELOG.md
git commit -q -m "release: $version"
git tag -a "$tag" -m "ChessCpp $version"
echo "committed and tagged $tag. Review, then: git push origin HEAD $tag"

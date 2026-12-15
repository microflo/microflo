#!/bin/sh
#
# scripts/release.sh — cut a MicroFlo release.
#
# The one command a maintainer runs to prepare a release — everything local,
# with the versioned artifacts written and committed, and the (manual)
# tag/push/publish handed back as printed follow-ups. Mirrors the
# scripts/release.js flow of the dacar and rrcp repositories, in plain
# POSIX sh (no JS tooling in this repo):
#
#   1. preflight  — semver version valid, manifests discovered and in
#                   lockstep (library.json / CMakeLists.txt /
#                   src/microflo/version.hpp all at one version), tag not
#                   taken, working tree clean
#   2. checks     — `make test` (skip with --skip-checks)
#   3. version    — bump every manifest in lockstep (targeted text edits;
#                   library.json keeps its tab formatting)
#   4. changelog  — stamp the CHANGELOG.md `## [Unreleased]` heading to
#                   `## [<version>] - <date>` (fails loudly when the heading
#                   is missing or duplicated)
#   5. notes      — write the release section to RELEASE_NOTES.md for
#                   pasting into the GitHub release editor
#   6. commit     — one "Release <version>" commit (manifests + changelog;
#                   RELEASE_NOTES.md stays uncommitted, it is a paste buffer)
#   7. follow-ups — printed, never executed: `git tag <version>`,
#                   `git push origin <branch> <version>`, `gh release create`
#                   (--prerelease when the version carries a pre-release
#                   identifier), `pio pkg publish`
#
# The script never tags, never pushes, never publishes: cutting the tag and
# publishing are the maintainer's act.
#
# Usage:
#   scripts/release.sh <version> [--date YYYY-MM-DD] [--skip-checks]
#                      [--dry-run] [--root <dir>]

set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
DEFAULT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd -P) || exit 1

LIBJSON=library.json
CMAKELISTS=CMakeLists.txt
VERSION_HEADER=src/microflo/version.hpp
CHANGELOG=CHANGELOG.md
NOTES=RELEASE_NOTES.md

usage() {
    echo "Usage: scripts/release.sh <version> [options]

  <version>           semver to release, e.g. 2.0.0-alpha.1
  --date YYYY-MM-DD   override release date (default: today)
  --skip-checks       do not run \`make test\` before releasing
  --dry-run           plan only; no writes, no commit
  --root <dir>        repo root (default: parent of this script)

  The script stops after the release commit: tagging, pushing, the GitHub
  release, and the PlatformIO registry publish are manual follow-ups."
}

die() {
    echo "✖ $1" >&2
    exit 1
}

# --- version readers --------------------------------------------------------

# The "version": "..." value from library.json (the PlatformIO manifest; the
# first "version" key in the file, tab formatting preserved by the bump).
read_libjson_version() {
    awk 'BEGIN { FS = "\"" }
         /^[[:space:]]*"version"[[:space:]]*:/ { print $4; exit }' "$1"
}

# The full semver token of the MICROFLO_VERSION_SEMVER carrier in
# CMakeLists.txt (project(VERSION) accepts numeric components only, so the
# semver rides a set() carrier and the numeric part is derived for it).
read_cmake_version() {
    awk '/^[[:space:]]*set[[:space:]]*\([[:space:]]*MICROFLO_VERSION_SEMVER[[:space:]]*"/ &&
         match($0, /"[^"]*"/) {
             print substr($0, RSTART + 1, RLENGTH - 2)
             exit
         }' "$1"
}

# The MICROFLO_VERSION define from the committed version header — the single
# source of truth announced by the FBP 2.0 runtime handshake, compiled into
# both build systems.
read_header_version() {
    awk 'BEGIN { FS = "\"" }
         /^[[:space:]]*#define MICROFLO_VERSION[[:space:]]/ { print $2; exit }' "$1"
}

# --- version bumps (targeted text edits; verified after each) ---------------

bump_and_verify() {
    # $1 = bumped file, $2 = reader function name, $3 = expected version,
    # $4 = human label
    if ! "$2" "$1" | grep -Fxq "$3"; then
        die "$4 bump failed verification: expected \"$3\""
    fi
    echo "  $4: -> $3"
}

bump_libjson() {
    awk -v v="$2" '
        !done && /^[[:space:]]*"version"[[:space:]]*:/ {
            sub(/:[[:space:]]*"[^"]*"/, ": \"" v "\"")
            done = 1
        }
        { print }' "$1" > "$1.tmp" || die "rewrite failed: $1"
    mv "$1.tmp" "$1"
}

bump_cmake() {
    awk -v v="$2" '
        !done && /^[[:space:]]*set[[:space:]]*\([[:space:]]*MICROFLO_VERSION_SEMVER[[:space:]]*"/ {
            sub(/"[^"]*"/, "\"" v "\"")
            done = 1
        }
        { print }' "$1" > "$1.tmp" || die "rewrite failed: $1"
    mv "$1.tmp" "$1"
}

bump_header() {
    awk -v v="$2" '
        /^[[:space:]]*#define MICROFLO_VERSION[[:space:]]/ {
            sub(/"[^"]*"/, "\"" v "\"")
        }
        { print }' "$1" > "$1.tmp" || die "rewrite failed: $1"
    mv "$1.tmp" "$1"
}

# --- changelog --------------------------------------------------------------

stamp_changelog() {
    # Stamp the single `## [Unreleased]` heading to `## [<version>] - <date>`.
    count=$(grep -c '^## \[Unreleased\]$' "$1" || true)
    [ "$count" = "1" ] || die "expected exactly one \"## [Unreleased]\" heading in $1, found ${count:-0}"
    awk -v v="$2" -v d="$3" '
        /^## \[Unreleased\]$/ { print "## [" v "] - " d; next }
        { print }' "$1" > "$1.tmp" || die "rewrite failed: $1"
    mv "$1.tmp" "$1"
}

write_release_notes() {
    # Extract the release section (its heading through the next `## ` heading
    # or EOF) — the release-notes text.
    h="## [$2] - $3"
    awk -v h="$h" '
        $0 == h { on = 1; print; next }
        on && /^## / { exit }
        on { print }' "$1" > "$4" || die "notes extraction failed"
    [ -s "$4" ] || die "no \"$h\" section found in $1"
}

# --- orchestration ----------------------------------------------------------

version=
date=$(date +%Y-%m-%d)
dry_run=0
skip_checks=0
root=$DEFAULT_ROOT

while [ $# -gt 0 ]; do
    case "$1" in
        --date)
            [ $# -ge 2 ] || die "--date requires a value"
            date=$2; shift 2 ;;
        --skip-checks) skip_checks=1; shift ;;
        --dry-run) dry_run=1; shift ;;
        --root)
            [ $# -ge 2 ] || die "--root requires a value"
            root=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        -*)
            echo "Unknown option: $1" >&2
            usage
            exit 1 ;;
        *)
            if [ -z "$version" ]; then
                version=$1
            else
                echo "Unexpected argument: $1" >&2
                usage
                exit 1
            fi
            shift ;;
    esac
done
[ -n "$version" ] || { usage; exit 1; }
root=$(CDPATH= cd -- "$root" && pwd -P) || die "no such directory: $root"

printf '%s' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$' \
    || die "Invalid version \"$version\" (expected x.y.z[-pre])"
printf '%s' "$date" | grep -Eq '^[0-9]{4}-[0-9]{2}-[0-9]{2}$' \
    || die "Invalid date \"$date\" (expected YYYY-MM-DD)"

libjson_path=$root/$LIBJSON
cmake_path=$root/$CMAKELISTS
header_path=$root/$VERSION_HEADER
changelog_path=$root/$CHANGELOG
notes_path=$root/$NOTES
[ -f "$libjson_path" ] || die "no $LIBJSON at $libjson_path"
[ -f "$cmake_path" ] || die "no $CMAKELISTS at $cmake_path"
[ -f "$header_path" ] || die "no $VERSION_HEADER at $header_path"
[ -f "$changelog_path" ] || die "no $CHANGELOG at $changelog_path"

# Version lockstep across the three manifests.
v_lib=$(read_libjson_version "$libjson_path")
v_cmake=$(read_cmake_version "$cmake_path")
v_header=$(read_header_version "$header_path")
[ -n "$v_lib" ] || die "$LIBJSON carries no version"
[ -n "$v_cmake" ] || die "$CMAKELISTS project() carries no VERSION"
[ -n "$v_header" ] || die "$VERSION_HEADER carries no MICROFLO_VERSION"
current=$v_lib
[ "$v_cmake" = "$current" ] || die "version lockstep broken: $CMAKELISTS is at $v_cmake, expected $current"
[ "$v_header" = "$current" ] || die "version lockstep broken: $VERSION_HEADER is at $v_header, expected $current"

[ "$current" != "$version" ] || die "Version $version == current $current; nothing to release"
if git -C "$root" rev-parse -q --verify "refs/tags/$version" >/dev/null 2>&1; then
    die "Git tag $version already exists"
fi
if [ "$dry_run" = 0 ]; then
    [ -z "$(git -C "$root" status --porcelain)" ] \
        || die "Working tree is dirty. Commit or stash before releasing."
fi

echo "Release $current -> $version ($date)$( [ "$dry_run" = 1 ] && echo '  [DRY-RUN]')"
echo

# 2. checks
if [ "$dry_run" = 0 ] && [ "$skip_checks" = 0 ]; then
    echo "Checks:"
    echo "  \$ make test"
    make -C "$root" test || die "make test failed"
    echo
fi

# 3. version bump
echo "Version bump:"
if [ "$dry_run" = 0 ]; then
    bump_libjson "$libjson_path" "$version"
    bump_cmake "$cmake_path" "$version"
    bump_header "$header_path" "$version"
    bump_and_verify "$libjson_path" read_libjson_version "$version" "$LIBJSON"
    bump_and_verify "$cmake_path" read_cmake_version "$version" "$CMAKELISTS"
    bump_and_verify "$header_path" read_header_version "$version" "$VERSION_HEADER"
else
    echo "  $LIBJSON: -> $version"
    echo "  $CMAKELISTS: -> $version"
    echo "  $VERSION_HEADER: -> $version"
fi
echo

# 4. changelog stamp
echo "Changelog:"
echo "  ## [Unreleased] -> ## [$version] - $date"
[ "$dry_run" = 1 ] || stamp_changelog "$changelog_path" "$version" "$date"
echo

# 5. release notes
if [ "$dry_run" = 1 ]; then
    echo "Release notes (would write to $notes_path):"
    h="## [$version] - $date"
    awk -v h="$h" '
        $0 == h { on = 1; print; next }
        on && /^## / { exit }
        on { print }' "$changelog_path" | sed -e 's/^/  | /'
    echo
else
    write_release_notes "$changelog_path" "$version" "$date" "$notes_path"
    echo "Wrote release notes -> $notes_path (paste into the GitHub release editor)"
    echo
fi

# 6. commit (never the notes — they are a paste buffer)
if [ "$dry_run" = 1 ]; then
    echo "Would commit: Release $version"
    echo "  $LIBJSON $CMAKELISTS $VERSION_HEADER $CHANGELOG"
else
    git -C "$root" add -- "$LIBJSON" "$CMAKELISTS" "$VERSION_HEADER" "$CHANGELOG" \
        || die "git add failed"
    git -C "$root" commit -m "Release $version" || die "git commit failed"
    echo
fi

# 7. follow-ups — printed, never executed. Cutting the tag, the GitHub
#    release, and the PlatformIO registry publish are the maintainer's act.
branch=$(git -C "$root" rev-parse --abbrev-ref HEAD 2>/dev/null || echo "<branch>")
prerelease=""
case "$version" in
    *-*) prerelease=" --prerelease" ;;
esac
echo "── Manual follow-ups ──"
echo "  git tag $version"
echo "  git push origin $branch $version"
echo "  gh release create $version$prerelease --notes-file $NOTES"
echo "  pio pkg publish   # PlatformIO registry, from $LIBJSON"

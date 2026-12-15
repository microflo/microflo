#!/bin/sh
#
# scripts/release.test.sh — smoketest for scripts/release.sh.
#
# Runs the release cutter against a minimal fixture repository in a temp dir
# and asserts the pure text transformations and the git orchestration: the
# lockstep preflight, the dry-run no-mutation guarantee, the manifest bumps,
# the changelog stamp, the release-notes extraction, the release commit, and
# the failure paths (invalid semver, broken lockstep, taken tag, duplicated
# or missing Unreleased heading, dirty tree). The real `make test` gate and
# the manual follow-ups (tag/push/publish) are the maintainer's release act,
# not exercised here.

set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 1
RELEASE=$SCRIPT_DIR/release.sh

tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT INT TERM

pass=0
fail=0

ok() {
    pass=$((pass + 1))
}

notok() {
    fail=$((fail + 1))
    echo "FAIL: $1"
    [ $# -ge 2 ] && echo "$2" | sed -e 's/^/      /'
}

assert_contains() {
    # assert_contains <haystack> <needle> <desc>
    case "$1" in
        *"$2"*) ok ;;
        *) notok "$3 (missing: $2)" "$1" ;;
    esac
}

assert_file_contains() {
    # assert_file_contains <file> <needle> <desc>
    if [ ! -f "$1" ]; then
        notok "$3 (no file: $1)"
        return
    fi
    if grep -Fq -- "$2" "$1"; then
        ok
    else
        notok "$3 (missing: $2 in $1)" "$(cat "$1")"
    fi
}

assert_not_file_contains() {
    # assert_not_file_contains <file> <needle> <desc>
    if [ ! -f "$1" ]; then
        notok "$3 (no file: $1)"
        return
    fi
    if grep -Fq -- "$2" "$1"; then
        notok "$3 (unexpected: $2 in $1)"
    else
        ok
    fi
}

assert_eq() {
    # assert_eq <got> <want> <desc>
    if [ "$1" = "$2" ]; then
        ok
    else
        notok "$3 (got: $1, want: $2)"
    fi
}

make_fixture() {
    # make_fixture <dir> [<cmake-version>]
    dir=$1
    v=${2:-1.2.3}
    mkdir -p "$dir/src/microflo"
    cat >"$dir/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.15)
set(MICROFLO_VERSION_SEMVER "$v")
project(Fixture LANGUAGES C CXX VERSION ${v%%-*})
EOF
    cat >"$dir/library.json" <<EOF
{
	"name": "Fixture",
	"version": "$v",
	"description": "A fixture with \"quotes\" and tabs",
	"dependencies": []
}
EOF
    cat >"$dir/src/microflo/version.hpp" <<EOF
#define MICROFLO_VERSION "$v"
EOF
    cat >"$dir/CHANGELOG.md" <<'EOF'
# Changelog

## [Unreleased]

### Added

- new thing.

### Fixed

- a fix.

## [1.2.3] - 2026-01-01

- earlier release.
EOF
    git -C "$dir" init -q
    git -C "$dir" add -A
    git -C "$dir" -c user.email=test@example -c user.name=test commit -qm fixture
}

run_release() {
    # run_release <dir> <args...> — prints stdout+stderr, exit status in $?
    dir=$1
    shift
    sh "$RELEASE" --root "$dir" "$@" 2>&1
}

# --- invalid semver ---------------------------------------------------------
d=$tmp/semver
make_fixture "$d"
out=$(run_release "$d" "not-semver")
if [ $? -eq 0 ]; then notok "invalid semver accepted"; else
    assert_contains "$out" "Invalid version" "invalid semver fails loudly"
fi

# --- broken lockstep --------------------------------------------------------
d=$tmp/lockstep
make_fixture "$d"
sed -i 's/MICROFLO_VERSION_SEMVER "1\.2\.3"/MICROFLO_VERSION_SEMVER "1.2.9"/' "$d/CMakeLists.txt"
out=$(run_release "$d" 1.2.4)
if [ $? -eq 0 ]; then notok "broken lockstep accepted"; else
    assert_contains "$out" "lockstep broken" "lockstep mismatch fails loudly"
    assert_contains "$out" "1.2.9" "lockstep error names the diverging manifest"
fi

# --- dry-run: plan printed, no mutations -------------------------------------
d=$tmp/dryrun
make_fixture "$d"
out=$(run_release "$d" 1.2.4 --dry-run)
if [ $? -ne 0 ]; then
    notok "dry-run failed" "$out"
else
    assert_contains "$out" "DRY-RUN" "dry-run announces itself"
    assert_contains "$out" "-> 1.2.4" "dry-run prints the version plan"
    assert_contains "$out" "Would commit: Release 1.2.4" "dry-run prints the commit plan"
    assert_contains "$out" "git tag 1.2.4" "dry-run prints the tag follow-up"
    assert_contains "$out" "pio pkg publish" "dry-run prints the publish follow-up"
    assert_file_contains "$d/library.json" '"version": "1.2.3",' "dry-run leaves library.json"
    assert_file_contains "$d/CMakeLists.txt" 'MICROFLO_VERSION_SEMVER "1.2.3"' "dry-run leaves CMakeLists.txt"
    assert_file_contains "$d/src/microflo/version.hpp" 'MICROFLO_VERSION "1.2.3"' "dry-run leaves the version header"
    assert_file_contains "$d/CHANGELOG.md" "## [Unreleased]" "dry-run leaves the changelog"
    if [ -f "$d/RELEASE_NOTES.md" ]; then
        notok "dry-run wrote RELEASE_NOTES.md"
    else
        ok
    fi
fi

# --- full run: bumps, stamp, notes, commit -----------------------------------
d=$tmp/full
make_fixture "$d"
out=$(run_release "$d" 1.2.4 --skip-checks --date 2026-01-02)
if [ $? -ne 0 ]; then
    notok "full release run failed" "$out"
else
    assert_file_contains "$d/library.json" '"version": "1.2.4",' "library.json bumped, tab + comma kept"
    assert_file_contains "$d/CMakeLists.txt" 'MICROFLO_VERSION_SEMVER "1.2.4"' "CMakeLists.txt version carrier bumped"
    assert_file_contains "$d/CMakeLists.txt" 'project(Fixture LANGUAGES C CXX VERSION 1.2.3)' "CMakeLists numeric project() line untouched"
    assert_file_contains "$d/CMakeLists.txt" "cmake_minimum_required(VERSION 3.15)" "CMakeLists minimum required untouched"
    assert_file_contains "$d/src/microflo/version.hpp" 'MICROFLO_VERSION "1.2.4"' "version header bumped"
    assert_file_contains "$d/CHANGELOG.md" "## [1.2.4] - 2026-01-02" "changelog stamped"
    assert_not_file_contains "$d/CHANGELOG.md" "## [Unreleased]" "Unreleased heading consumed"
    assert_file_contains "$d/RELEASE_NOTES.md" "## [1.2.4] - 2026-01-02" "release notes carry the heading"
    assert_file_contains "$d/RELEASE_NOTES.md" "- new thing." "release notes carry the section body"
    assert_not_file_contains "$d/RELEASE_NOTES.md" "earlier release" "release notes stop at the next heading"
    assert_contains "$out" "Wrote release notes" "run reports the notes file"
    assert_contains "$out" "gh release create 1.2.4 --notes-file" "stable version gets no --prerelease flag"

    # Prerelease flag for pre-release identifiers.
    out=$(run_release "$d" 1.3.0-beta.1 --dry-run)
    assert_contains "$out" "gh release create 1.3.0-beta.1 --prerelease --notes-file" "prerelease follow-up for a pre-release version"

    subject=$(git -C "$d" log -1 --pretty=%s)
    assert_eq "$subject" "Release 1.2.4" "release commit created"
    status=$(git -C "$d" status --porcelain)
    assert_eq "$status" "?? RELEASE_NOTES.md" "tree clean except the notes paste buffer"

    # Prerelease flag only for pre-release identifiers.
    assert_contains "$(run_release "$d" 1.3.0 --dry-run 2>&1)" \
        "gh release create 1.3.0 --notes-file" "stable version gets no --prerelease flag"
fi

# --- tag already taken --------------------------------------------------------
d=$tmp/tag
make_fixture "$d"
git -C "$d" tag 9.9.9
out=$(run_release "$d" 9.9.9)
if [ $? -eq 0 ]; then notok "taken tag accepted"; else
    assert_contains "$out" "already exists" "taken tag fails loudly"
fi

# --- duplicated Unreleased heading -------------------------------------------
d=$tmp/dup
make_fixture "$d"
awk '/^## \[1\.2\.3\]/ && !done { print "## [Unreleased]"; print ""; done = 1 }
     { print }' "$d/CHANGELOG.md" > "$d/CHANGELOG.md.tmp" && mv "$d/CHANGELOG.md.tmp" "$d/CHANGELOG.md"
git -C "$d" add CHANGELOG.md
git -C "$d" -c user.email=test@example -c user.name=test commit -qm churn
out=$(run_release "$d" 1.2.4 --skip-checks)
if [ $? -eq 0 ]; then notok "duplicated Unreleased accepted"; else
    assert_contains "$out" "found 2" "duplicated Unreleased fails loudly"
fi

# --- missing Unreleased heading ----------------------------------------------
d=$tmp/missing
make_fixture "$d"
sed -i '/^## \[Unreleased\]$/d' "$d/CHANGELOG.md"
git -C "$d" add CHANGELOG.md
git -C "$d" -c user.email=test@example -c user.name=test commit -qm churn
out=$(run_release "$d" 1.2.4 --skip-checks)
if [ $? -eq 0 ]; then notok "missing Unreleased accepted"; else
    assert_contains "$out" "found 0" "missing Unreleased fails loudly"
fi

# --- dirty tree ----------------------------------------------------------------
d=$tmp/dirty
make_fixture "$d"
echo stray >"$d/stray.txt"
out=$(run_release "$d" 1.2.4)
if [ $? -eq 0 ]; then notok "dirty tree accepted"; else
    assert_contains "$out" "dirty" "dirty tree fails loudly"
fi

# --- summary -----------------------------------------------------------------
echo
echo "release.test: $pass passed, $fail failed"
[ "$fail" -eq 0 ] || exit 1

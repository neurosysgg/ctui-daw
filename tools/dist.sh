#!/bin/sh
# ctui-daw-VERSION.tar.gz in the repo's root: HEAD and its submodules' pinned
# commits, nothing else. GitHub's "Source code" archives have empty vendor/
# folders, so a release attaches this one.
set -eu
root=$(git rev-parse --show-toplevel)
cd "$root"
version=$(sed -n 's/^#define DAW_VERSION "\(.*\)"/\1/p' src/version.h)
name=ctui-daw-$version
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git archive --prefix="$name/" HEAD | tar -x -C "$tmp"
git submodule foreach --quiet --recursive \
  "git archive --prefix=\"$name/\$displaypath/\" HEAD | tar -x -C '$tmp'"
tar -C "$tmp" --sort=name --owner=0 --group=0 --numeric-owner \
  -czf "$root/$name.tar.gz" "$name"
echo "$name.tar.gz"

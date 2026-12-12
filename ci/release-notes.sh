#!/bin/bash
#
# Print the release notes for a tag: its commits since the previous tag, one
# per line.  The release job in .github/workflows/build.yml passes them to
# `gh release create --notes-file`, along with --generate-notes, which only
# lists merged pull requests.  Needs the full history and tags.
#
#   ci/release-notes.sh 0.9.14
#

set -eu

tag=${1:?usage: ci/release-notes.sh TAG}

if previous=$(git describe --tags --abbrev=0 "$tag^" 2>/dev/null)
then
	echo "## Changes since $previous"
	range=$previous..$tag
else
	echo "## Changes"
	range=$tag
fi
echo
git log --no-merges --format='- %s (%h)' "$range"

#!/bin/bash
#
# Open an issue for each new release tag of the vendored submodules, so that
# they get bumped by hand. Run monthly by .github/workflows/submodule-updates.yml.
#
# Run it from the repository root. With DRY_RUN=1 it only prints what it would
# do, and it needs `gh` and a GitHub token (GH_TOKEN) to open issues.
#
# A submodule is up to date when its pinned commit is the one its latest
# release tag points at. Dependabot can't do this, as it moves a submodule to
# the latest commit of a branch, not to a new tag. dwarfstack isn't here: it
# tracks a branch of the maintainer's fork, so it has no release tags.
#

set -eu

# path, upstream URL, and an extended regex for the release tags
SUBMODULES="
thirdparty/zlib https://github.com/madler/zlib ^v[0-9]+(\.[0-9]+)*$
thirdparty/libdwarf https://github.com/davea42/libdwarf-code ^libdwarf-[0-9]+(\.[0-9]+)*$
thirdparty/zstd https://github.com/facebook/zstd ^v[0-9]+(\.[0-9]+)*$
"

DRY_RUN=${DRY_RUN:-0}

# Issues already opened, open or closed, so a closed one isn't reopened for
# the same release, and the open ones, as "number<TAB>title"
existing_titles=
open_issues=
if [ "$DRY_RUN" != 1 ]
then
	existing_titles=$(gh issue list --state all --limit 1000 --json title --jq '.[].title')
	open_issues=$(gh issue list --state open --limit 1000 --json number,title --jq '.[] | "\(.number)\t\(.title)"')
fi

while read -r path url pattern
do
	[ -n "$path" ] || continue

	# The commit the superproject pins
	pinned=$(git ls-tree HEAD "$path" | awk '{ print $3 }')
	if [ -z "$pinned" ]
	then
		echo "error: $path is not a submodule in HEAD" 1>&2
		exit 1
	fi

	# Map each release tag to the commit it points at. Annotated tags also
	# list their peeled commit, as name^{}, which is the one that counts.
	tags=$(git ls-remote --tags "$url" | PAT="$pattern" awk '
		{
			sha = $1
			name = $2
			sub(/^refs\/tags\//, "", name)
			if (name ~ /\^\{\}$/) {
				sub(/\^\{\}$/, "", name)
				peeled[name] = sha
			} else {
				direct[name] = sha
			}
		}
		END {
			for (name in direct) {
				if (name ~ ENVIRON["PAT"]) {
					commit = (name in peeled) ? peeled[name] : direct[name]
					print name, commit
				}
			}
		}')

	if [ -z "$tags" ]
	then
		echo "error: no release tags matching $pattern in $url" 1>&2
		exit 1
	fi

	latest=$(printf '%s\n' "$tags" | awk '{ print $1 }' | sort -V | tail -n 1)
	latest_commit=$(printf '%s\n' "$tags" | awk -v t="$latest" '$1 == t { print $2 }')
	current=$(printf '%s\n' "$tags" | awk -v c="$pinned" '$2 == c { print $1 }')

	if [ "$latest_commit" = "$pinned" ]
	then
		echo "$path: up to date at $latest"
		continue
	fi

	# Only a tag newer than the pinned one counts. A pin that doesn't match any
	# tag (e.g., a development commit) is reported.
	if [ -n "$current" ] && [ "$(printf '%s\n%s\n' "$current" "$latest" | sort -V | tail -n 1)" != "$latest" ]
	then
		echo "$path: pinned at $current, newer than the latest tag $latest"
		continue
	fi

	if [ -n "$current" ]
	then
		title="$path: update from $current to $latest"
	else
		title="$path: update to $latest (pinned commit is not a release)"
	fi

	if printf '%s\n' "$existing_titles" | grep -qxF "$title"
	then
		echo "$path: already reported ($latest)"
		continue
	fi

	body="The submodule $path is pinned at ${current:-$pinned}.

$url has release $latest.

To update:

    git -C $path fetch --depth 1 origin tag $latest
    git -C $path checkout FETCH_HEAD
    git add $path
    # then build, and test, as in AGENTS.md

This issue was opened by ci/check-submodule-updates.sh. Close it once the update is done, or if you decide to skip this release."

	# Keep one open issue per submodule: if there is one, point it at the
	# newest release rather than opening a second
	open_number=$(printf '%s\n' "$open_issues" | awk -F'\t' -v p="$path: " 'index($2, p) == 1 { print $1; exit }')

	if [ "$DRY_RUN" = 1 ]
	then
		echo "would open issue: $title"
	elif [ -n "$open_number" ]
	then
		gh issue edit "$open_number" --title "$title" --body "$body"
		echo "$path: updated open issue #$open_number to $latest"
	else
		gh issue create --title "$title" --body "$body"
	fi
done <<EOF
$SUBMODULES
EOF

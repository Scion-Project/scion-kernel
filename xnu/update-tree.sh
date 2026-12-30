#!/bin/bash
# SPDX-License-Identifier: MIT-0
# Move an existing kernel tree to the commit the OS profile pins (fork_commit), when the pin has moved since the tree was made:
# after a `git pull` here, the drivers of drivers/ are new and call what only the fork's new commit has. `make kernel` runs this
# before every build; xnu/apply.sh makes a tree that is not there yet.
# usage: xnu/update-tree.sh [DIR]        (default: $XNU_SRC, else the OS profile's tree)
# env:   XNU_FORK_URL   where to fetch the fork from (as for xnu/apply.sh)
#        XNU_TREE_KEEP  1: leave the tree at the commit it is at
# Nothing of yours is lost: a tree with commits of your own is left where it is, with a note; an edit that is not committed is
# carried over, and if it is in a file the new commit changes, git refuses and the build stops with the edit still there.
set -e
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
DIR=${1:-${XNU_SRC:-$HERE/../$(OS_PROFILE_QUIET=1 python3 "$HERE/../tools/os-profile.py" get src)}}
. "$HERE/fork.sh"
[ -d "$DIR" ] || { echo "update-tree: no kernel tree at $DIR (xnu/apply.sh makes it)" >&2; exit 1; }
cd "$DIR"
if [ "$(git rev-parse --show-toplevel 2>/dev/null)" != "$(pwd -P)" ]; then
	echo "update-tree: $DIR is not a clone of the fork: left as it is (the profile pins ${FORK_COMMIT:0:12})"
	exit 0
fi
AT=$(git rev-parse HEAD)
if [ "$AT" = "$FORK_COMMIT" ]; then
	fork_record
	exit 0
fi
if [ "${XNU_TREE_KEEP:-0}" = 1 ]; then
	echo "update-tree: the tree stays at ${AT:0:12} (XNU_TREE_KEEP=1); the profile pins ${FORK_COMMIT:0:12}"
	exit 0
fi
# Is it the commit a script here checked out? That is recorded; in a tree from before the record it is the one commit that was
# fetched (--depth 1: git names it in .git/shallow), on the branch "hakios". Anything else was put there by you.
GITDIR=$(git rev-parse --git-dir)
ours=0
if [ -f "$GITDIR/scion-fork-commit" ]; then
	if [ "$(cat "$GITDIR/scion-fork-commit")" = "$AT" ]; then ours=1; fi
elif grep -qx "$AT" "$GITDIR/shallow" 2>/dev/null && [ "$(git symbolic-ref -q --short HEAD)" = hakios ]; then
	ours=1
fi
if [ "$ours" = 0 ]; then
	echo "update-tree: the tree is at ${AT:0:12}, a commit of your own: left there. The profile pins ${FORK_COMMIT:0:12};"
	echo "update-tree: if a driver misses something, bring that commit in (git fetch origin $FORK_COMMIT, then merge or rebase)"
	exit 0
fi
if [ -n "$(_scion_profile_get fork_stage || true)$(_scion_profile_get fork_copy || true)" ]; then
	echo "update-tree: the pin moved to ${FORK_COMMIT:0:12}, and this profile stages files into its tree: move $DIR away, then xnu/apply.sh" >&2
	exit 1
fi
url=${XNU_FORK_URL:-$(_scion_profile_get xnu_fork)}
git fetch -q --depth 1 "$url" "$FORK_COMMIT" || {
	echo "update-tree: the tree is at ${AT:0:12}, the profile pins ${FORK_COMMIT:0:12}, and it could not be fetched from $url" >&2
	echo "update-tree: XNU_TREE_KEEP=1 builds the tree as it is" >&2
	exit 1
}
# What every build writes into tracked files (tools/make-kernel.sh writes it again) must not count as an edit of yours
python3 "$HERE/generated-edits.py" || exit 1
git checkout -q -B hakios "$FORK_COMMIT" || {
	echo "update-tree: the profile pins ${FORK_COMMIT:0:12} now, and $DIR has edits it would overwrite (named above): the tree is still at ${AT:0:12}" >&2
	echo "update-tree: commit or stash them there and build again, or XNU_TREE_KEEP=1 to build the tree as it is" >&2
	exit 1
}
fork_record
echo "update-tree: $DIR: ${AT:0:12} -> ${FORK_COMMIT:0:12}, the commit the profile pins"

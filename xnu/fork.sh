# SPDX-License-Identifier: MIT-0
# xnu/fork.sh: sourced by xnu/apply.sh and xnu/apply-series.sh (HERE set). The kernel tree comes from Scion-Project/xnu, a fork
# of Apple's repository, where Scion's changes are ordinary commits on Apple's tags (docs/xnu-fork.md): the profile names the
# fork, its branch and the commit a build takes (profiles/*.conf: xnu_fork, fork_branch, fork_commit). What may not be in git
# (the Kernel Debug Kit's headers) is staged at build time by the profile's fork_stage scripts.
#   XNU_FORK_URL               where to fetch the fork from (default the profile's xnu_fork; a clone that has the commit will do)
# A profile that names no fork_commit does not build.
_scion_profile_get() { OS_PROFILE_QUIET=1 python3 "$HERE/../tools/os-profile.py" get "$1" 2>/dev/null; }
FORK_COMMIT=$(_scion_profile_get fork_commit || true)
[ -n "$FORK_COMMIT" ] || { echo "fork: the profile $(OS_PROFILE_QUIET=1 python3 "$HERE/../tools/os-profile.py" name) names no fork_commit: the kernel tree is a commit of Scion-Project/xnu (docs/xnu-fork.md)" >&2; exit 1; }
# fork_record: note in the tree ($PWD) that its commit was checked out by a script here, not put there by its owner
# (xnu/update-tree.sh moves only such a tree)
fork_record() { git rev-parse HEAD > "$(git rev-parse --git-dir)/scion-fork-commit"; }
# fork_checkout DIR: DIR is the fork at the profile's commit, on the branch "hakios", and the current directory
fork_checkout() {
	local url=${XNU_FORK_URL:-$(_scion_profile_get xnu_fork)} branch=$(_scion_profile_get fork_branch || true) s
	git init -q "$1"
	cd "$1"
	git remote add origin "$url"
	git fetch -q --depth 1 origin "$FORK_COMMIT"
	git checkout -q -b hakios FETCH_HEAD
	[ "$(git rev-parse HEAD)" = "$FORK_COMMIT" ] || { echo "fork: $url gave $(git rev-parse HEAD), expected $FORK_COMMIT" >&2; return 1; }
	fork_record
	echo 'BUILD/' >> .git/info/exclude
	for s in $(_scion_profile_get fork_stage || true); do
		MACHINE_CONFIG=$(_scion_profile_get machine) MACOS_VERSION=${MACOS_VERSION:-26.5} bash "$HERE/../$s" ||
			{ echo "fork: $s failed" >&2; return 1; }
		git ls-files --others --exclude-standard | sed 's|^|/|' >> .git/info/exclude   # staged, not the fork's: kept out of git status
	done
	# this repository's files the tree takes (fork_copy: "SOURCE TARGET [ATTRIBUTE]" lines): shared drivers that live here,
	# not in the fork. A line with an attribute (a .c the fork's list does not name) is put into the tree's conf/files
	# (tools/fork-conf-files.py; docs/architecture.md, "A driver of several files").
	s=$(_scion_profile_get fork_copy || true)
	if [ -n "$s" ]; then
		grep -v '^#' "$HERE/../$s" | while read -r src dst attr; do
			[ -n "$src" ] || continue
			mkdir -p "$(dirname "$dst")" && cp -p "$HERE/../$src" "$dst" || { echo "fork: copy $src $dst failed" >&2; exit 1; }
			echo "/$dst" >> .git/info/exclude
		done || return 1
		python3 "$HERE/../tools/fork-conf-files.py" "$HERE/../$s" . || { echo "fork: $s's build lines not taken" >&2; return 1; }
	fi
	echo "fork: $1: $url ${branch:-?} at ${FORK_COMMIT:0:12}"
}

# fork_add_drivers CALLER: copy drivers/map and external-files into the checked-out tree ($PWD) and exclude generated config files; sets NDRIVERS.
# Every step ends in `|| return 1`: errexit inside a function exits the shell without the caller's ERR trap (no `set -E`
# in the callers), and that trap is what removes the incomplete tree. A failure here returns 1, so the trap runs once.
fork_add_drivers() {
	local caller=${1:-fork.sh} sub tree src files
	NDRIVERS=0
	while read -r sub tree _; do
		case "$sub" in ''|'#'*) continue ;; esac
		[ -f "$HERE/../drivers/$sub/$(basename "$tree")" ] || {
			echo "$caller: drivers/$sub/$(basename "$tree") is in drivers/map but missing" >&2
			return 1
		}
		mkdir -p "$(dirname "$tree")" || return 1
		cp -p "$HERE/../drivers/$sub/$(basename "$tree")" "$tree" || return 1
		NDRIVERS=$((NDRIVERS + 1))
	done < "$HERE/../drivers/map"
	# the drivers of the SoC and device repositories checked out (socs/*/drivers/, devices/*/drivers/)
	files=$(python3 "$HERE/../tools/hakios-config.py" external-files) || { echo "$caller: hakios-config.py external-files failed" >&2; return 1; }
	while IFS="$(printf '\t')" read -r src tree; do
		[ -n "$src" ] || continue
		mkdir -p "$(dirname "$tree")" || return 1
		cp -p "$src" "$tree" || return 1
	done <<EOF2
$files
EOF2
	# which of them are built is the configuration's (drivers/*/conf, CONFIG_HAKIOS_*): put into the tree as XNU reads it.
	# What that writes is made again for every build, so it is kept out of git status.
	printf '%s\n' config/MASTER.hakios bsd/dev/hakios.drivers.h >> .git/info/exclude || return 1
}

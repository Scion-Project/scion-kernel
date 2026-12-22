# SPDX-License-Identifier: MIT-0
# tools/wave6/mutate.sh: what the tests of the shared codec headers have in common (sourced by tools/vcodec-test.sh,
# vcodec-stream-test.sh, mfc-vcodec-test.sh and wave6-*-test.sh, from the repository's root). A header is run through
# its test as it is, and then with one rule at a time broken on purpose.
#
#   sources   the test's .c files
#   subject   the header under test
#   includes  -I for what is not in the three codec folders
set -e
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
name=$(basename "$0" .sh)
caught=0
missed=0
includes=

# build the test with $1 before every other include directory. A source that does not read the subject is the same for every
# variant of it: compiled once, the first time (the clean headers are then in $1, or no header is)
build() {
	objects=
	for source in $sources; do
		# shellcheck disable=SC2086 # lists on purpose
		set -- "$1" -Wall -Wextra -Werror -Wno-unused-const-variable -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable \
		    -Wno-unused-but-set-variable -I "$1" -I drivers/media/codec -I drivers/media/mfc -I drivers/media/wave6 -I tools $includes
		object="$tmp/$(basename "$subject").$(basename "$source").o"
		if [ ! -f "$object.keep" ]; then
			(shift; cc -O0 -g -fsanitize=address,undefined -fno-sanitize-recover=all "$@" -MMD -MF "$object.d" -c "$source" -o "$object") || return 1
			grep -q "/$(basename "$subject")" "$object.d" || : > "$object.keep"
		fi
		objects="$objects $object"
	done
	# shellcheck disable=SC2086
	cc -fsanitize=address,undefined $objects -o "$tmp/test"
}

# once strictly, as the kernel's warnings are, and run
run() {
	# shellcheck disable=SC2086
	cc -Wall -Wextra -Werror -Wno-unused-const-variable -fsyntax-only \
	    -I drivers/media/codec -I drivers/media/mfc -I drivers/media/wave6 -I tools $includes $sources
	mkdir -p "$tmp/m"
	build "$tmp/m"
	"$tmp/test"
}

mutant() { # name, sed expression on the subject
	rm -rf "$tmp/m"
	mkdir -p "$tmp/m"
	# a quoted include looks beside the file it is in first: the subject alone is replaced, so its neighbours come along
	cp drivers/media/codec/*.h drivers/media/mfc/*.h drivers/media/wave6/*.h drivers/media/lga/*.h "$tmp/m/"
	sed "$2" "$subject" > "$tmp/m/$(basename "$subject")"
	if cmp -s "$subject" "$tmp/m/$(basename "$subject")"; then
		echo "$name: the broken variant '$1' changed nothing: its sed expression is stale"
		missed=$((missed + 1))
		return 0
	fi
	if ! build "$tmp/m" >"$tmp/m.log" 2>&1; then
		echo "$name: the broken variant '$1' does not compile"
		head -5 "$tmp/m.log"
		missed=$((missed + 1))
		return 0
	fi
	if timeout 60 "$tmp/test" >"$tmp/m.log" 2>&1; then
		echo "$name: NOT CAUGHT: $1"
		missed=$((missed + 1))
		return 0
	fi
	caught=$((caught + 1))
}

done_all() {
	if [ "$missed" -ne 0 ]; then
		echo "$name: $missed broken variants not caught, stale or not built; $caught caught"
		exit 1
	fi
	echo "$name: all of $caught broken variants caught"
}

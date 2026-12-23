#!/bin/sh
# SPDX-License-Identifier: MIT-0
# scion-phoned's library in iOS's programs (userland/src/phone/ios), on a Mac: the calls' and the texts' part, each between a made-up
# daemon and stand-ins for iOS's own classes. They show that the library does what it means to; not that iOS's classes do as the
# stand-ins do. Not in the checks of a pull request, which run on Linux. usage: tools/phone-ios-test.sh
set -e
cd "$(dirname "$0")/.."
[ "$(uname)" = Darwin ] || { echo "phone-ios-test: needs a Mac" >&2; exit 2; }
S=userland/src/phone/ios
tmp=$(mktemp -d /tmp/phone-ios.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
for t in calls:callservicesd texts:imagent; do
	clang -g -O1 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-objc-method-access -fobjc-arc -fsanitize=address,undefined \
		-fno-sanitize-recover=undefined -DPHONE_SOCKET="\"$tmp/s\"" -DPHONE_BLASTDOOR="\"$tmp/b\"" -I $S -framework Foundation \
		-o "$tmp/${t#*:}" "tools/phone/ios/${t%:*}_lib_test.m" $S/phone_lib.m $S/calls_provider.m $S/calls_screen.m $S/texts.m
	"$tmp/${t#*:}"
done

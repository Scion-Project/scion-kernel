#!/bin/bash
# ca-software-step-test.sh : steps.d/84-ca-software.sh on a synthetic root (no phone, no Apple files)
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
export PY=${PY:-python3}; P=$T/System/Library/xpc/launchd.plist; mkdir -p "$(dirname "$P")"
put() { "$PY" -c 'import plistlib,sys; plistlib.dump({"LaunchDaemons": {"/a": {"Label": "com.apple."+sys.argv[2], "EnvironmentVariables": {"X": "1"}}, "/b": {"Label": "other"}}}, open(sys.argv[1], "wb"))' "$P" "$1"; }
is() { "$PY" -c 'import plistlib,sys; j=plistlib.load(open(sys.argv[1], "rb"))["LaunchDaemons"]; want=eval(sys.argv[2]); sys.exit(j["/a"].get("EnvironmentVariables") != want or j["/b"] != {"Label": "other"})' "$P" "$1" && echo "ok   $2" || { echo "FAIL $2"; exit 1; }; }
S=$H/steps.d/84-ca-software.sh
put backboardd; bash "$S" "$T" >/dev/null;                            is '{"X": "1"}' "the S9: nothing changed"
DEVICE=frankel bash "$S" "$T" >/dev/null;                             is '{"X": "1", "CA_DISABLE_ASYNCHRONOUS": "1"}' "frankel: the switch is set"
DEVICE=frankel bash "$S" "$T" >/dev/null;                             is '{"X": "1", "CA_DISABLE_ASYNCHRONOUS": "1"}' "again: the same"
DEVICE=frankel CA_SOFTWARE=0 bash "$S" "$T" >/dev/null;               is '{"X": "1"}' "CA_SOFTWARE=0: taken out"
if DEVICE=frankel CA_SOFTWARE=x bash "$S" "$T" >/dev/null 2>&1; then echo "FAIL a bad value is taken"; exit 1; fi; echo "ok   a bad value is refused"
put nobody; if DEVICE=frankel bash "$S" "$T" >/dev/null 2>&1; then echo "FAIL no such job, and no word"; exit 1; fi; echo "ok   no such job: the step stops"
echo "ca-software-step-test: all passed"

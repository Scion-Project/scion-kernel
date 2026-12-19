#!/bin/bash
# Host test of gate/channel/daytime-gate.sh:
#   - refuses late afternoon / night launches with insufficient headroom before 21:00 Europe/Dublin
#   - refuses when phone lock is HELD and cleans up lock back to FREE on completion
#   - refuses BOOT flash when 3/3 daily flashes are already used (unless --installed)
#   - runs promote.sh on a full PASS and refuses to promote on FAIL or --quick
set -eu
G=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

FAKE_G=$T/gate
cp -r "$G" "$FAKE_G"
mkdir -p "$T/home/s9/channels/candidate" "$T/home/s9/channels/runs"
printf "PHONE=fake; SERIAL=f00; LOCK=%s/phone.lock; PB=%s/pb; ADB=true\n" "$T" "$T" > "$FAKE_G/phones/fake.conf"
echo "FREE" > "$T/phone.lock"
echo "name=cand-main" > "$T/home/s9/channels/candidate/MANIFEST"

cat > "$FAKE_G/gate.sh" <<'EOF'
#!/bin/bash
tag=
quick=0
while [ $# -gt 0 ]; do
	case "$1" in
	--tag) tag=$2; shift 2 ;;
	--quick) quick=1; shift ;;
	--phone|--channel) shift 2 ;;
	--installed|--make-refs) shift ;;
	*) shift ;;
	esac
done
mkdir -p "$HOME/s9/channels/runs/$tag"
if [ "${MOCK_FAIL:-0}" = 1 ]; then
	echo '{"verdict":"FAIL"}' > "$HOME/s9/channels/runs/$tag/report.json"
	exit 1
fi
v=PASS; [ "$quick" = 1 ] && v=PASS-QUICK
printf '{"verdict":"%s"}\n' "$v" > "$HOME/s9/channels/runs/$tag/report.json"
EOF
cat > "$FAKE_G/channel/promote.sh" <<'EOF'
#!/bin/bash
echo "$1" > "$HOME/promoted.txt"
EOF
chmod +x "$FAKE_G/gate.sh" "$FAKE_G/channel/promote.sh" "$FAKE_G/channel/daytime-gate.sh"

fails=0
ck() {
	if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails + 1)); fi
}

export HOME="$T/home"
export GATE_FLASH_STATE="$T/flashes"

# 1. Headroom / quiet hours check: 17:30 has 3.5h left (< 4h full default) -> must refuse (exit 10)
rc=0
GATE_NOW_HM=17:30 bash "$FAKE_G/channel/daytime-gate.sh" --phone fake --channel "$T/home/s9/channels/candidate" >/dev/null 2>&1 || rc=$?
ck "refuses 17:30 full gate start (<4h before 21:00)" "[ $rc -eq 10 ]"

rc=0
GATE_NOW_HM=07:59 bash "$FAKE_G/channel/daytime-gate.sh" --phone fake --channel "$T/home/s9/channels/candidate" >/dev/null 2>&1 || rc=$?
ck "refuses 07:59 before 08:00 window" "[ $rc -eq 10 ]"

# 2. Flash cap check: 3/3 refuses fresh flash (exit 11), allows --installed
echo 3 > "$T/flashes"
rc=0
GATE_NOW_HM=09:00 bash "$FAKE_G/channel/daytime-gate.sh" --phone fake --channel "$T/home/s9/channels/candidate" >/dev/null 2>&1 || rc=$?
ck "refuses install when 3/3 daily flashes used" "[ $rc -eq 11 ]"

rc=0
GATE_NOW_HM=09:00 bash "$FAKE_G/channel/daytime-gate.sh" --phone fake --channel "$T/home/s9/channels/candidate" --installed --tag t-inst --promote >/dev/null 2>&1 || rc=$?
ck "allows --installed at 3/3 flashes, runs full PASS and promotes" "[ $rc -eq 0 ] && grep -q 't-inst' '$T/home/promoted.txt'"

# 3. Lock check: HELD lock refuses (exit 12), and normal run leaves FREE top line
rm -f "$T/home/promoted.txt"
echo "HELD by another-agent" > "$T/phone.lock"
rc=0
GATE_NOW_HM=09:00 bash "$FAKE_G/channel/daytime-gate.sh" --phone fake --installed >/dev/null 2>&1 || rc=$?
ck "refuses when lock is HELD" "[ $rc -eq 12 ]"

echo "FREE" > "$T/phone.lock"
echo 0 > "$T/flashes"
rc=0
MOCK_FAIL=1 GATE_NOW_HM=09:00 bash "$FAKE_G/channel/daytime-gate.sh" --phone fake --channel "$T/home/s9/channels/candidate" --tag t-fail --promote >/dev/null 2>&1 || rc=$?
ck "FAIL verdict does not promote, increments flash counter, restores FREE lock" "[ $rc -eq 1 ] && [ ! -e '$T/home/promoted.txt' ] && [ \$(cat '$T/flashes') = 1 ] && head -n 1 '$T/phone.lock' | grep -q '^FREE'"

# 4. --quick never promotes
rc=0
GATE_NOW_HM=20:00 bash "$FAKE_G/channel/daytime-gate.sh" --phone fake --quick --tag t-quick --promote >/dev/null 2>&1 || rc=$?
ck "--quick at 20:00 passes window check yet refuses promotion" "[ $rc -eq 1 ] && [ ! -e '$T/home/promoted.txt' ]"

echo "daytime_gate_test: $fails failed"
[ "$fails" -eq 0 ]

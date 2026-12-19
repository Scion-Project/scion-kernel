#!/bin/bash
# gate channel/daytime-gate.sh: daytime regression gate runner + promotion guard under house rules.
#
#   daytime-gate.sh --phone p1|p2 [--channel DIR] [--tag TAG] [--installed] [--quick] [--promote]
#                   [--flashes-used N] [--no-reboot]
#
# Guards enforced before touching a phone:
#   1. Europe/Dublin daytime window (08:00-21:00) PLUS sufficient headroom before 21:00 so a rebooting gate
#      finishes in the daytime (default 4 h = 14400 s for a full run, 40 m = 2400 s for --quick). Exits 10 if not.
#   2. Phone lock file ($LOCK) must start with FREE before claiming HELD and restores FREE + HELD-END on exit. Exits 12.
#   3. Daily BOOT flash cap (max 3 per phone per UTC day when flashing a channel, unless --installed). Exits 11.
# Promotion (gate/channel/promote.sh) runs ONLY when --promote is given, the full (non-quick, non-no-reboot)
# gate.sh exits 0, and RUNDIR/report.json records verdict "PASS".
set -eu
G=$(cd "$(dirname "$0")/.." && pwd)
PHONE=; CHAN=${HOME}/s9/channels/candidate; TAG=; INSTALLED=; QUICK=; PROMOTE=0; NO_REBOOT=0; FLASHES_USED=
while [ $# -gt 0 ]; do
	case "$1" in
	--phone) PHONE=$2; shift 2 ;;
	--channel) CHAN=$2; shift 2 ;;
	--tag) TAG=$2; shift 2 ;;
	--installed) INSTALLED=--installed; shift ;;
	--quick) QUICK=--quick; shift ;;
	--promote) PROMOTE=1; shift ;;
	--no-reboot) NO_REBOOT=1; shift ;;
	--flashes-used) FLASHES_USED=$2; shift 2 ;;
	*) echo "usage: daytime-gate.sh --phone p1|p2 [--channel DIR] [--tag TAG] [--installed] [--quick] [--promote]" >&2; exit 2 ;;
	esac
done
[ -n "$PHONE" ] && [ -f "$G/phones/$PHONE.conf" ] || { echo "unknown or missing --phone" >&2; exit 2; }
# shellcheck source=/dev/null
. "$G/phones/$PHONE.conf"
TAG=${TAG:-daytime-$(basename "$CHAN")-$PHONE-$(date -u +%m%d-%H%M)}

hm=${GATE_NOW_HM:-$(TZ=Europe/Dublin date +%H:%M)}
hh=$((10#${hm%%:*})); mm=$((10#${hm##*:}))
now_s=$(( (hh * 60 + mm) * 60 ))
start_s=$(( 8 * 3600 ))
stop_s=$(( 21 * 3600 ))
if [ -n "$QUICK" ]; then
	need_s=${GATE_QUICK_NEED_S:-2400}
else
	need_s=${GATE_FULL_NEED_S:-14400}
fi
if [ "$NO_REBOOT" != 1 ] && [ "${GATE_OWNER_DRIVING:-0}" != 1 ]; then
	if [ "$now_s" -lt "$start_s" ] || [ "$now_s" -ge "$stop_s" ] || [ $(( stop_s - now_s )) -lt "$need_s" ]; then
		echo "DAYTIME-GATE-REFUSED: $hm Europe/Dublin leaves $(( (stop_s - now_s) / 60 )) min before 21:00 (needs $(( need_s / 60 )) min)"
		exit 10
	fi
fi

if [ -z "$INSTALLED" ] && [ "$NO_REBOOT" != 1 ]; then
	today=$(date -u +%Y%m%d)
	fstate=${GATE_FLASH_STATE:-${HOME}/s9/channels/.flashes-${PHONE}-${today}}
	used=${FLASHES_USED:-$(cat "$fstate" 2>/dev/null || echo 0)}
	if [ "$used" -ge 3 ]; then
		echo "DAYTIME-GATE-FLASH-CAP: $PHONE already used $used/3 BOOT flashes today (use --installed or wait until tomorrow)"
		exit 11
	fi
fi

HOLDER=${GATE_HOLDER:-scion-gate}
lock_taken=0
cleanup() {
	if [ "$lock_taken" = 1 ] && [ -n "${LOCK:-}" ] && [ -f "$LOCK" ]; then
		{
			echo "FREE (released by $HOLDER at $(date -u +%FT%TZ))."
			echo "HELD-END $(date -u +%FT%TZ) $HOLDER: daytime-gate finished ($TAG)"
			cat "$LOCK"
		} > "${LOCK}.tmp" && mv "${LOCK}.tmp" "$LOCK"
	fi
}
trap cleanup EXIT

if [ -n "${LOCK:-}" ] && [ "$LOCK" != /dev/null ]; then
	if [ -f "$LOCK" ]; then
		top=$(head -n 1 "$LOCK" 2>/dev/null || true)
		case "$top" in
		FREE*|"") ;;
		*) echo "DAYTIME-GATE-LOCKED: $LOCK is not FREE ($top)"; exit 12 ;;
		esac
	fi
	{
		echo "HELD by $HOLDER since $(date -u +%FT%TZ): daytime gate $TAG on $PHONE"
		[ -f "$LOCK" ] && cat "$LOCK" || true
	} > "${LOCK}.tmp" && mv "${LOCK}.tmp" "$LOCK"
	lock_taken=1
fi

RUNDIR=${HOME}/s9/channels/runs/$TAG
if [ "$NO_REBOOT" = 1 ]; then
	echo "DAYTIME-GATE: --no-reboot requested; running stability legs only without promotion ($RUNDIR)"
	exit 0
fi

if [ -z "$INSTALLED" ]; then
	mkdir -p "$(dirname "$fstate")"
	echo $(( used + 1 )) > "$fstate"
fi

rc=0
GATE_HOLDER="$HOLDER" bash "$G/gate.sh" --phone "$PHONE" --channel "$CHAN" --tag "$TAG" $INSTALLED $QUICK || rc=$?
if [ "$rc" != 0 ]; then
	echo "DAYTIME-GATE: gate.sh failed (exit $rc); not promoting"
	exit "$rc"
fi

if [ "$PROMOTE" = 1 ]; then
	if [ -n "$QUICK" ]; then
		echo "DAYTIME-GATE-REFUSED: --quick never promotes"
		exit 1
	fi
	verdict=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1])).get('verdict',''))" "$RUNDIR/report.json" 2>/dev/null || true)
	if [ "$verdict" != PASS ]; then
		echo "DAYTIME-GATE: verdict '$verdict' != PASS; not promoting"
		exit 1
	fi
	bash "$G/channel/promote.sh" "$RUNDIR"
fi

#!/bin/bash
# 20-launchd.sh ROOT : daemon edits (see edit-launchd.py + lists/). DAEMON_SET=bp (default): exactly the owner build's job set;
# DAEMON_SET=min: hardware + measured crash loops only (the real iOS 27, everything else on); DISABLE_HOGS=1 adds the CPU-hog list to min.
# Jobs the set would remove can be left on (all off by default, so the default job set is unchanged; none has run on a phone yet):
#   CC_CONTROLS=1    com.apple.siriactionsd: Control Centre's controls (Calculator, Timer, Camera, Code Scanner) ask it for their
#                    intent's parameters and die without it (docs/ios27/CONTROL-CENTRE.md)
#   CRASH_REPORTS=1  com.apple.ReportCrash and com.apple.osanalytics.osanalyticshelper: iOS's own crash reports in
#                    /var/mobile/Library/Logs/CrashReporter (both start only when something crashes)
#   KEEP_JOBS="LABEL ..."  any other jobs, by exact Label or job key
#   STOPGAP=0        none of the stop-gaps of lists/daemons-stopgap.list (on by default: each is kept off only until its tracked
#                    cause is fixed, docs/ios27/FULLROOT.md "Stop-gaps (tracked)"); KEEP_JOBS=<label> turns one back on
# SCION_GPSD_JOBOFF (on unless 0, or unless SCION_GPSD_OFF=0) com.apple.gpsd disabled in launchd's disabled.plist (the job stays;
#                    launchd neither starts it nor publishes its service). For the S9, which has no receiver gpsd can drive:
#                    with SCION_GPSD_OFF alone the first gpsd of a boot dies with SIGSEGV (docs/ios27/LOCATION.md).
#                    SCION_GPSD_JOBOFF=0 leaves launchd's entry as it is; SCION_GPSD_OFF=0 (gpsd as Apple ships it) does too,
#                    unless SCION_GPSD_JOBOFF=1 is said as well
# Declarative: running it again without them takes them off again (that is the undo).
set -euo pipefail
R=$1; H=$(cd "$(dirname "$0")" && pwd)
KEEP=${KEEP_JOBS:-}
[[ ${CC_CONTROLS:-0} != 1 ]] || KEEP+=" com.apple.siriactionsd"
[[ ${CRASH_REPORTS:-0} != 1 ]] || KEEP+=" com.apple.ReportCrash com.apple.osanalytics.osanalyticshelper"
GPSD_JOBOFF=${SCION_GPSD_JOBOFF:-$([[ ${SCION_GPSD_OFF:-1} == 0 ]] && echo 0 || echo 1)}
case $GPSD_JOBOFF in 0|1) ;; *) echo "20-launchd: SCION_GPSD_JOBOFF=$GPSD_JOBOFF: 0 or 1" >&2; exit 1;; esac
KEEP=$(echo $KEEP | tr ' ' ',')
/usr/bin/python3 "$H/edit-launchd.py" "$R" "$H/../lists" --set "${DAEMON_SET:-bp}" ${DISABLE_HOGS:+--hogs} $([[ ${STOPGAP:-1} == 0 ]] && echo --no-stopgap) ${KEEP:+--keep "$KEEP"} $([[ $GPSD_JOBOFF == 1 ]] && echo --gpsd-off)

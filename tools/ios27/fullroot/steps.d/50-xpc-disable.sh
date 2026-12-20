#!/bin/bash
# 50-xpc-disable.sh ROOT : XPC services that can only crash on this port are renamed, not deleted.
#   MessagesBlastDoorService.xpc  SIGTRAP loop (spawned via imagent/IMCore).
#   IDSBlastDoorService.xpc       Swift assertion "BlastDoor cannot run unsandboxed." in its main (BlastDoor/Sandbox.swift;
#                                 read from the 20 Dec 2026 crash: pc in swift's _assertionFailure, x0 the message). The guest
#                                 has no sandbox, so every start is a crash, a crash report and a relaunch by
#                                 identityservicesd: 8 in the first 7 minutes of a boot, then about one a minute.
# The real fix is a sandbox answer for these services; until then they are never spawned. Safe to run again, and on a
# base pulled from a phone (gate/channel/mkroot.sh's bases).
set -euo pipefail
P=$1/System/Library/PrivateFrameworks
for s in MessagesBlastDoorSupport/MessagesBlastDoorService IDSBlastDoorSupport/IDSBlastDoorService; do
	X=$P/${s%%/*}.framework/XPCServices; n=${s##*/}
	if [[ -d $X/$n.xpc ]]; then mv "$X/$n.xpc" "$X/$n.xpc.disabled"; echo "$n.xpc disabled"; else echo "$n.xpc already disabled/absent"; fi
done

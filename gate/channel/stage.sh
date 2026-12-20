#!/bin/bash
# gate channel/stage.sh NAME BOOT.img ROOT.img|none SK_COMMIT XNU_COMMIT "NOTE": make ~/s9/channels/candidate from an image:
#   boot.img, root.img (APFS clones: no extra disk), root.chunks (the JSON list root_chunks_sha256 is the sha256 of:
#   scion-xnu-recovery's Wi-Fi install checks each chunk against it), MANIFEST (name, hashes, the sources, the BOOT command line),
#   NOTES. An existing candidate is moved to ~/s9/channels/history/ first. Nothing outside ~/s9/channels is changed.
#   The staged root.img is grown to fill the phones' USERDATA (channel/fitroot.sh: phones/*.conf USERDATA_BYTES, the
#   smallest, less the 64 MiB console-log tail) BEFORE it is hashed, so root_chunks_sha256 is what install writes.
#   KEEP_SIZE=1 stages it as it is. Only the clone is grown; ROOT.img is not touched.
#   An image whose line has haptics=1 (the motor) is refused unless GATE_HAPTICS=1 (test phones stay silent).
set -eu; CHS=$HOME/s9/channels; N=$1; B=$2; R=$3; SK=$4; XNU=$5; NOTE=${6:-}
# a channel image is a test image: it must not drive the motor (haptics=2 or none; make-boot-image.sh without USER_IMAGE=1)
if strings -n 20 "$B" | grep -m1 -E 'sweet|starlte|hakios' | tr ' ' '\n' | grep -q -x -E 'haptics=(1|0x1)' && [ "${GATE_HAPTICS:-0}" != 1 ]; then
  echo "STAGE-REFUSED: $B boots with haptics=1 (the motor); a test channel image has haptics=2: make it again without USER_IMAGE=1 (GATE_HAPTICS=1: an owner-present haptics run)"; exit 1; fi
D=$CHS/candidate; mkdir -p $CHS/history
[ -e $D ] && mv $D $CHS/history/$(grep -m1 '^name=' $D/MANIFEST | cut -d= -f2)-$(date -u +%m%d%H%M)
G=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p $D; cp -c "$B" $D/boot.img; [ "$R" = none ] || { cp -c "$R" $D/root.img; $G/channel/fitroot.sh $D/root.img; }
tree=${SK_TREE:-$(cd $G/.. && git rev-parse -q --verify "$SK^{tree}" 2>/dev/null || gh api repos/Scion-Project/scion-kernel/commits/$SK -q .commit.tree.sha 2>/dev/null || echo unknown)}
{ echo "# Scion channel image (gate/channel/stage.sh $(date -u +%FT%TZ))"
  echo "name=$N"; echo "boot_sha256=$(shasum -a 256 $D/boot.img | cut -c1-64)"
  [ -e $D/root.img ] && echo "root_chunks_sha256=$(python3 $G/channel/hashroot.py $D/root.img $D/root.chunks)" || echo "root_chunks_sha256=none (BOOT only; USERDATA as on the phone)"
  echo "sk_commit=$SK"; echo "sk_tree=$tree"; echo "xnu_commit=$XNU"
  echo "boot_cmdline=$(strings -n 20 $D/boot.img | grep -m1 -E 'sweet|starlte|hakios' | cut -c1-600)"
  echo "note=$NOTE"; } > $D/MANIFEST
cat $D/MANIFEST

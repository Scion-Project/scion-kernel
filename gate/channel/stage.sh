#!/bin/bash
# gate channel/stage.sh NAME BOOT.img ROOT.img|none SK_COMMIT XNU_COMMIT "NOTE": make ~/s9/channels/candidate from an image:
#   boot.img, root.img (APFS clones: no extra disk), MANIFEST (name, hashes, the sources, the BOOT command line),
#   NOTES. An existing candidate is moved to ~/s9/channels/history/ first. Nothing outside ~/s9/channels is changed.
#   The staged root.img is grown to fill the phones' USERDATA (channel/fitroot.sh: phones/*.conf USERDATA_BYTES, the
#   smallest, less the 64 MiB console-log tail) BEFORE it is hashed, so root_chunks_sha256 is what install writes.
#   KEEP_SIZE=1 stages it as it is. Only the clone is grown; ROOT.img is not touched.
set -eu; CHS=$HOME/s9/channels; N=$1; B=$2; R=$3; SK=$4; XNU=$5; NOTE=${6:-}
D=$CHS/candidate; mkdir -p $CHS/history
[ -e $D ] && mv $D $CHS/history/$(grep -m1 '^name=' $D/MANIFEST | cut -d= -f2)-$(date -u +%m%d%H%M)
G=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p $D; cp -c "$B" $D/boot.img; [ "$R" = none ] || { cp -c "$R" $D/root.img; $G/channel/fitroot.sh $D/root.img; }
tree=${SK_TREE:-$(cd $G/.. && git rev-parse -q --verify "$SK^{tree}" 2>/dev/null || gh api repos/Scion-Project/scion-kernel/commits/$SK -q .commit.tree.sha 2>/dev/null || echo unknown)}
{ echo "# Scion channel image (gate/channel/stage.sh $(date -u +%FT%TZ))"
  echo "name=$N"; echo "boot_sha256=$(shasum -a 256 $D/boot.img | cut -c1-64)"
  [ -e $D/root.img ] && echo "root_chunks_sha256=$(python3 $G/channel/hashroot.py $D/root.img)" || echo "root_chunks_sha256=none (BOOT only; USERDATA as on the phone)"
  echo "sk_commit=$SK"; echo "sk_tree=$tree"; echo "xnu_commit=$XNU"
  echo "boot_cmdline=$(strings -n 20 $D/boot.img | grep -m1 -E 'sweet|starlte|hakios' | cut -c1-600)"
  echo "note=$NOTE"; } > $D/MANIFEST
cat $D/MANIFEST

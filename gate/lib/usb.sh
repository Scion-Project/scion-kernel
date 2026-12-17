# gate lib/usb.sh (sourced after common.sh): which mini USB port is THIS phone (by serial), and the console-stall cure.
# In iOS both phones' consoles say USB serial "0", so a port is tied to a serial only while the phone is in TWRP/adb
# (USB serial = the phone's serial): usb_pin records "SERIAL LOC time" in $PB/usbloc (lib/install.sh calls it in TWRP).
# usb_loc prints the pinned port only when that record is for this phone's SERIAL and no other phone conf claims it.
usb_loc_of_serial() { ioreg -p IOUSB -l -w0 | awk -v s="$1" '/"locationID" = /{loc=$NF} /"USB Serial Number" = /{gsub(/"/,"",$NF); if ($NF==s) {print loc; exit}}'; }
usb_pin() { local l=$(usb_loc_of_serial $SERIAL); [ -n "$l" ] || { echo "usb_pin: $SERIAL not on USB"; return 1; }
 echo "$SERIAL $(printf '0x%08x' $l) $(date -u +%FT%TZ)" > $PB/usbloc; echo "usb_pin: $SERIAL at $(printf '0x%08x' $l)"; }
usb_loc() { local s l t; read s l t < $PB/usbloc 2>/dev/null || return 1; [ "$s" = "$SERIAL" ] || return 1
 for c in $GATE/phones/*.conf; do ( . $c; [ "$SERIAL" != "$s" ] && [ -f "$PB/usbloc" ] && [ "$(awk '{print $2}' $PB/usbloc)" = "$l" ] ) && return 1; done
 echo $l; }
# usb_reenum: re-enumerate this phone's pinned port (host side only). Refuses a port that is not a HakiOS console now.
usb_reenum() { local l=$(usb_loc) b=$GATE/tools/reenum; [ -n "$l" ] || { echo "REFUSED: no port pinned to $SERIAL ($PB/usbloc)"; return 1; }
 ioreg -p IOUSB -l -w0 | awk -v want=$((l)) '/^[ |+-]*o /{n=$0} /"locationID" = /{if ($NF==want) print n}' | grep -q "HakiOS kernel log and console" \
  || { echo "REFUSED: $l is not a HakiOS console now"; return 1; }
 [ -x $b ] || clang -O1 -o $b $GATE/tools/reenum.c -framework IOKit -framework CoreFoundation || return 1
 $b $l; }

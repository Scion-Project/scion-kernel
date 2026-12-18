# gate lib/quiet-hours.sh (sourced; lib/common.sh and channel/revert.sh): no reboot or flash at night.
# Samsung's bootloader and TWRP vibrate the phone at every power-on (nothing here can turn that off), and the phones are
# in a family home. So between 21:00 and 08:00 Europe/Dublin every gate helper that reboots or flashes a phone
# (lib/install.sh, channel/revert.sh, gate.sh) refuses with a QUIET-HOURS line and exit 10, unless GATE_OWNER_DRIVING=1
# (the owner, in person). Console-only commands (x, Cs, shots, quiet_motor) are not affected.
# GATE_NOW_HOUR overrides the hour, for tests/quiet_motor_test.sh only.
quiet_hours() { local h=${GATE_NOW_HOUR:-$(TZ=Europe/Dublin date +%H)}; h=$((10#$h))
 [ $h -ge 21 ] || [ $h -lt 8 ] || return 0
 [ "${GATE_OWNER_DRIVING:-0}" = 1 ] && { echo "QUIET-HOURS: $(printf %02d $h):xx Europe/Dublin, $1 allowed: GATE_OWNER_DRIVING=1 (the owner drives it)" >&2; return 0; }
 echo "QUIET-HOURS: $(printf %02d $h):xx Europe/Dublin; $1 reboots or flashes the phone, which vibrates at power-on: not between 21:00 and 08:00 (GATE_OWNER_DRIVING=1: the owner, in person)"
 return 10; }

/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's two speaker amplifiers for whoever makes their port run (hakios.lga_amp.c; the caller is
 * ../../aoc/hakios.lga_sound.c). The caps of hakios.cs35l43.h hold whatever is asked here. From one thread; each may sleep.
 */
#ifndef _HAKIOS_LGA_AMP_H_
#define _HAKIOS_LGA_AMP_H_

/*
 * Both in reset, whatever the boot loader left them in, and seen to be so at the pad: to be asked before the port runs for the first time, also by who does
 * not want them on. NULL, or why that is not known to be so. Refused while lga_amp= has the chips.
 */
const char *hakios_lga_amps_hold(void);
/*
 * Both out of reset, set up, locked to the port's bit clock, and only then both outputs open, at a volume in eighths of a dB:
 * CS35L43_VOLUME_MIN to CS35L43_VOLUME_MAX, or CS35L43_MUTE. The port's clock has to run by then. NULL, or why not with both off.
 * Refused while lga_amp= has the chips.
 */
const char *hakios_lga_amps_on(int eighths);
/* NULL while no protection has tripped, the clock is there and both chips still have their limits; to be asked while they play */
const char *hakios_lga_amps_check(void);
/* silent, off, and both in reset, whatever goes wrong on the way; best while the clock still runs */
void hakios_lga_amps_off(void);

#endif /* _HAKIOS_LGA_AMP_H_ */

#define HAKIOS_SOC_FIXED
/*
 * Bluetooth for the BCM4361 on the Galaxy S9 (starlte, Exynos 9810): the chip on UART_BT, brought up only when the
 * boot-arg bt=N is given (1 to 7, each step adding to the last; nothing is touched without it). The chip is patched,
 * raised to 4 Mbaud with flow control, and kept powered for the USB console ("bt", "bt scan") and for user space as
 * /dev/cu.bluetooth and com.apple.uart.bluetooth, with a "bluetooth" registry entry (hakios.bt_node.cpp). This file is
 * this phone's half: the UART, the power and wake lines, where the patch and the address are. From step 5 on it is
 * drivers/bluetooth/bcm (hakios.bcm_bt.h), shared with other phones. There is no host stack in the kernel. The POCO's
 * bt=N is drivers/bluetooth/hakios.bt.c, which is not in this kernel. Not in QEMU, which has no such UART or expander:
 * bt=N must not be given there.
 *
 * Hardware, from Samsung's device tree for the S9 (exynos9810-starlte_eur_open_26.dts) and its drivers:
 *   UART_BT      0x10840000  uart@10840000 (dts 9480-9495): Samsung's "uart1", /dev/ttySAC1 to Android
 *                            (init.samsungexynos9810.rc:637), the port bcm43xx.c's low-power code names (BT_UPORT 1,
 *                            bcm43xx.c:46). Not a USI block: its clocks are PERIC1's UART_BT (below), but the serial
 *                            driver treats it as "usi-serial-v2" (USI_CON 0xC4, USI_OPTION 0xC8). A 256-byte FIFO.
 *                            The boot loader leaves it held in reset: USI_CON reads 1 at bt=1 on the phone (as on the
 *                            Tab Active3's mainline port, exynos-linux/samsung-gtactive3wifi 0068/0073), and nothing of
 *                            it works until bt=3 writes USI_CON 1 then 0 and USI_OPTION 2
 *                            Its interrupt (SPI 422) is not used: this polls.
 *   CMU_PERIC1   0x10800000  UART_BT's clocks (cmucal-sfr.c): gates GATE_CLK_PERIC1_UART_BT +0x2034 (1612),
 *                            RSTNSYNC_CLK_PERIC1_UART_BT +0x201C (1571), UART_BT_IPCLK +0x20C4 (1601), UART_BT_PCLK
 *                            +0x20C8 (1541) -- bit 20 manual, bit 21 on (6655-6656); its Q-channel +0x3028 (1641; bit 0
 *                            enable, bit 1 clock request, 6958-6959); its divider DIV_CLK_PERIC1_UART_BT +0x1814 (1577,
 *                            [3:0], 6762) after MUX_CLKCMU_PERIC1_IP_USER +0x0120 (1593, bit 4, 6809). Android leaves
 *                            the divider at 1 from a 400 MHz CLKCMU_PERIC1_IP (cmucal-vclklut.c:533-534, 1905-1907,
 *                            2074-2075): 200 MHz, the rate the baud divisor is worked out from (boot-arg bt_uart_mhz)
 *   the UART's pins  gpq0-0 RXD, -1 TXD, -2 RTS, -3 CTS of ALIVE's GPIO (0x14050000, bank at +0xA0, pinctrl-exynos.c:1934):
 *                            function 2, pull-up (pud 3), "uart1-bus" and "uart1-bus-rxd" (dts 268-282). gpq0-4 and -5
 *                            are the PMIC's SPEEDY bus: nothing here writes their bits
 *   BT_EN        pin 7 (port 0, bit 7) of the PCAL6524 GPIO expander at 0x22 on hsi2c@10930000 (the bluetooth node's first
 *                            gpio, <76 7 0>, dts 13866-13872; pcal6524@22, dts 6767-6786; bcm43xx.c:272 takes it as bt_en).
 *                            This is BT_REG_ON. It is not shared with Wi-Fi: WLAN_REG_ON is gpg0-5 of the SoC (bcmdhd's
 *                            dhd_custom_exynos.c:222-236, "cfg_wlanen", dts 2670), driven by drivers/wifi/brcmfmac/hakios.exynos_pcie.c
 *                            (wifi_pcie=2); the BCM4361 has the two lines apart, and bcmdhd's one BT/WLAN REG_ON workaround,
 *                            si_pmu_wlan_bt_reg_on_war() (hndpmu.c:680-710), is for the 4389 alone (PMU rev 40)
 *   the expander's registers  INPUT 0x00, DAT_OUT 0x04, CONFIG 0x0C (+ port; a CONFIG bit 1 is an input), one byte each
 *                            (include/linux/i2c/pcal6524.h:8-11); an output is set by its DAT_OUT bit first, then its
 *                            CONFIG bit cleared (gpio-pcal6524.c, pcal6524_gpio_direction_output()). The same port holds
 *                            the DisplayPort switch (pins 1, 4) and the fingerprint sensor's sleep pin (6); port 1 the
 *                            NFC (9, 11) and wireless charging (8): every write here is a read-modify-write of bit 7 of
 *                            port 0's two registers, read back
 *   the expander's bus  hsi2c@10930000 (dts 6747-6766): USI10_I2C of PERIC1, clocks GATE_USI10_I2C and PERIC1_USI_I2C
 *                            (dt-bindings exynos9810.h:122, 144; clk-exynos9810.c:348, 456): gates GATE_CLK_PERIC1_USI_I2C
 *                            +0x2050 (1613), RSTNSYNC_USI10_I2C +0x20A8 (1592), USI10_I2C_IPCLK +0x210C (1610),
 *                            USI10_I2C_PCLK +0x2110 (1564), Q-channel +0x304C (1650), divider +0x1830 (1578); its input
 *                            clock 200 MHz (the node's default-clk). Pins gpp6-2 and -3 of PERIC1's GPIO, function 3
 *                            ("hsi2c25-bus", dts 2969-2975; gpp6 at +0x40, pinctrl-exynos.c:2001). USI10's mode word
 *                            (SYSREG_PERIC1 0x1081103C, usi@1081103C, dts 5612) is I2C (4, usi_v2.c:18-36) under Android,
 *                            for USI10's own I2C (the flashlight's bus, hakios.s2mpb02_torch.c), which leaves the block's
 *                            pins 2 and 3 to USI10_I2C; the word USI10_I2C would have, 0x10811040, is disabled in the tree
 *                            and not written. The bus runs at 100 kHz.
 *   the expander's reset  gpg3-6 of PERIC1's GPIO (0x10830000, bank at +0xC0, pinctrl-exynos.c:2005): output, high to run
 *                            ("expander_reset_active", dts 3405-3412; Android pulses it at probe, gpio-pcal6524.c:418-445)
 *   BT_WAKE      gpg2-0 of PERIC0's GPIO (0x10430000, +0xC0, pinctrl-exynos.c:1994): output, the host's "stay awake" to
 *                            the chip ("bt-btwake", dts 2691-2699), set low at probe and high whenever the UART sends
 *                            (bcm43xx.c:318, 131)
 *   BT_HOST_WAKE gpa2-3 of ALIVE's GPIO (+0x60, pinctrl-exynos.c:1932): the chip's to the host, read only here
 *                            ("bt-hostwake", dts 531-537)
 *   UART registers (include/linux/serial_s3c.h:32-49, 111, 170, 214-267): ULCON 0x00, UCON 0x04 (bit 5 loopback, [3:2] and
 *                            [1:0] the TX and RX modes, 1 = by the CPU), UFCON 0x08 (bit 0 FIFO on, 1 and 2 reset RX
 *                            and TX), UMCON 0x0C (bit 4 auto flow control), UTRSTAT 0x10, UERSTAT 0x14, UFSTAT 0x18 (RX
 *                            count [7:0], RX full bit 8, TX count [23:16], TX full bit 24), UMSTAT 0x1C (bit 0 CTS),
 *                            UTXH 0x20, URXH 0x24, UBRDIV 0x28, UFRACVAL 0x2C, UINTP 0x30, UINTSP 0x34, UINTM 0x38. USI_CON
 *                            is written 1 then 0, USI_OPTION 2 (CLKREQ on), all interrupts masked and cleared
 *                            (samsung.c:1555-1571, 1730-1737). The divisor: hakios.bcm4361_uart.h, as samsung.c works it out.
 *
 * The HCI sequence follows Linux's Broadcom drivers (btbcm.c, hci_bcm.c, bcm43xx.c of the S9's kernel). The chip starts
 * at 115200 baud, 8N1, with RTS/CTS (hci_bcm.c:817 init_speed; samsung.c:1268-1274). HCI_Reset (0x0C03, btbcm.c:173),
 * then Read Local Version (0x1001). The patch: Download Minidriver (0xFC2E), 50 ms, the .hcd's records sent one by one as
 * commands, each answered before the next, then 250 ms after the last, Launch_RAM (btbcm.c:106-167); then HCI_Reset and
 * Read Local Version again. Then (bt=7) the rate: hci_bcm.c's bcm_set_baudrate() sends 0xFC45 (the UART clock at 48 MHz)
 * above 3 Mbaud. This module's BCM4347B2 refuses that (status 01, unknown command) and does not need it, so the code
 * sends 0xFC18 with 4000000, answered at the old rate, then sets the UART to 4 Mbaud (UBRDIV 2, UFRACVAL 2 from 200 MHz:
 * exact). BT_EN high and 100 ms before the first byte (bcm43xx.c:96-99); low to power it off (112).
 *
 *   bt=1   a look, reading only: UART_BT's clocks and pins, BT_WAKE, BT_HOST_WAKE, the expander's reset pin and bus as
 *          found; UART_BT's registers if its clocks are open (a block whose clock is off can stop the bus)
 *   bt=2   ... the expander's bus (its clocks on, USI10 to I2C, its two pins), and the expander read: its three ports' input,
 *          output and direction, BT_EN's among them. With the expander held in reset (gpg3-6 low) it stops there, unless
 *          bt_expander_reset=1, which lets it go as Android's pinctrl does (gpg3-6 output high)
 *   bt=3   ... UART_BT set up (clocks, pins, 115200 8N1 from its clock) and tried in its internal loopback: 16 bytes out
 *          and back with no chip involved; then flow control on
 *   bt=4   ... the chip powered: BT_WAKE high, BT_EN output low (Android's probe), 10 ms, BT_EN high, 100 ms; each expander
 *          write read back. What the chip says on its own (nothing is expected), BT_HOST_WAKE and CTS logged
 *   bt=5   ... HCI over H4: HCI_Reset, Read Local Version (Broadcom is manufacturer 0x000F), Read Local Name: the chip's ROM
 *   bt=6   ... the patch: fw/<bt_hcd> of the small image (default bcm4361B2.hcd: fw-bt/ of the build, the phone's own
 *          /vendor/firmware/bcm4361B2_murata.hcd or _semco.hcd, whichever its module is, devices/starlte/BLUETOOTH.md),
 *          read through and checked first (hakios.bcm_hci.h), then sent; HCI_Reset, Read Local Version and Name again:
 *          the LMP subversion and the name now the patch's
 *   bt=7   ... the rate raised (bt_baud=, default 4000000; if the chip does not answer at it, it is started and patched
 *          again and kept at 115200), the address read, and the chip kept powered: the USB console's "bt" (its state) and
 *          "bt scan" (Set Event Mask with LE Meta, Write Inquiry Mode 2, a general inquiry of 7.7 s, an active LE scan of
 *          5 s, every device heard listed once, with its RSSI and name), /dev/cu.bluetooth (also uart.bluetooth and
 *          tty.bluetooth; bt_tty=0 leaves them out), the kernel control com.apple.uart.bluetooth (the UART as iOS's
 *          BlueTool and bluetoothd open it) and the "bluetooth" registry entry for iOS's bluetoothd
 *   bt_scan=1        at bt=7, one scan as soon as the chip is up, before the console has it
 *   bt_addr=<a>      at bt=7, the chip's address, "xx:xx:xx:xx:xx:xx" (default: the phone's own, the text of
 *                    /bluetooth/bt_addr in its EFS partition, read only, as Samsung's Android gives it to the chip;
 *                    bt_addr=0: the chip keeps Broadcom's default 43:61:b2:...)
 *   bt_addr_efs=1    xnu-12377: the phone's own address from EFS:/bluetooth/bt_addr as above (read only, through the
 *                    modem's ext4 reader), when no bt_addr= is given; without it the chip keeps Broadcom's default, which
 *                    every S9 then shares. Off by default; not yet run on a phone
 *   bt_vsc=1         at bt=7, Apple's vendor commands this chip does not know answered for iOS's bluetoothd as the table of
 *                    hakios.bt_vsc.h says (a whole reply, true of this chip; nothing but vendor commands is touched);
 *                    "log": the chip's rejections of vendor commands said only. Off by default; not yet run on a phone
 *   bt_vsc_ok=LIST   (tests only) at bt=7, the status of the chip's rejection of a listed vendor command (hex opcodes, ',';
 *                    "all", "-OPCODE" to leave one out) set to 00, nothing else: malformed for commands with return
 *                    parameters (bluetoothd aborts on 0xFDDA's). Off by default
 *   bt_trace=N       at bt=7, the H4 packets on com.apple.uart.bluetooth, both ways, on the console: at most N lines a
 *                    second (each: the direction, the type, the opcode, event or handle, the length, the first bytes);
 *                    the packets beyond that are counted and the count said with the next line
 *   bt_census=N      at bt=7, counts of what passes on com.apple.uart.bluetooth (discovery reports, an RSSI histogram,
 *                    discovery/connection/pairing commands and events, SMP codes), said every N s while they change and
 *                    when the client closes; never an address, name or key (hakios.bt_census.h). Off by default
 *   bt_keep=1        leave the chip powered at the end (default: BT_EN and BT_WAKE low once the steps are done or one fails)
 *   bt_hcd=<name>    the patch file's name in fw/ (default bcm4361B2.hcd); without it, the phone's own from VENDOR
 *   bt_module=<m>    murata or semco: which patch (bcm4361B2_<m>.hcd; default: the module Wi-Fi read in OTP, else a guess)
 *   bt_otp_wait=<s>  seconds to wait for Wi-Fi's reading of the module in OTP when both patches are on the root (120)
 *                    (xnu-12377: the root build puts both there; then the module's own is taken; 0: Murata's first at
 *                    once, as before). Only with brcmfmac=2 and up; with one patch on the root that one is taken at once
 *   bt_vendor=0      never read the patch from the phone's VENDOR partition (default: read it there with ufs=2)
 *   bt_vendor_part=<name>  the partition the patch is read from (default VENDOR)
 *   bt_expander_reset=1  at bt=2 and up, take the expander out of reset if it is held there
 *   bt_uart_mhz=<n>  UART_BT's clock in MHz, if bt=1 shows the divider or mux not as Android leaves them (default 200)
 * Each step logs what it is about to do before it does it.
 *
 * Sources (Samsung's GPL kernel for the S9, Scion-Project/android_kernel_samsung_exynos9810 at e5906667068e, read for
 * these facts, not copied): drivers/bluetooth/bcm43xx.c, btbcm.c, hci_bcm.c, include/net/bluetooth/hci.h,
 * drivers/tty/serial/samsung.c, include/linux/serial_s3c.h, drivers/gpio/gpio-pcal6524.c, include/linux/i2c/pcal6524.h,
 * drivers/pinctrl/samsung/pinctrl-exynos.c, drivers/soc/samsung/usi_v2.c, drivers/soc/samsung/cal-if/exynos9810/
 * (cmucal-sfr.c, cmucal-vclklut.c, cmucal-node.c), drivers/clk/samsung/clk-exynos9810.c, include/dt-bindings/clock/
 * exynos9810.h, drivers/net/wireless/broadcom/bcmdhd_101_12/dhd_custom_exynos.c and hndpmu.c,
 * arch/arm64/boot/dts/exynos/exynos9810-starlte_eur_open_26.dts; LineageOS's device_samsung_exynos9810-common
 * (init.samsungexynos9810.rc, proprietary-files.txt: the two .hcd files).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.input.h>
#include <sys/systm.h>
#include <sys/fcntl.h>
#include <sys/proc.h>
#include <sys/hakios.exynos_soc.h>
#include "hakios.bcm4361_uart.h"
#include "hakios.pcal6524.h"
#include "hakios.bcm_bt.h"
#if __has_include(<vm/vm_kern_xnu.h>)   /* xnu-12377 (ios-27): vnode file reader */
#include <sys/vnode.h>
#include <sys/vnode_internal.h>
#include <kern/kalloc.h>
#include "hakios.ext4ro.h"
#endif
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_gpio.h"
#ifdef EXYNOS_BT_RTCBUF_REG
#include <sys/hakios.exynos_acpm.h>
#endif

#define UART_PA                 EXYNOS_UART_BT_PA
#define CMU_PERIC1_PA           EXYNOS_CMU_PERIC1_PA
#define CMU_PERIC1_SIZE         0x4000UL
#define GPIO_ALIVE_PA           EXYNOS_GPIO_ALIVE_PA
#define GPIO_PERIC0_PA          EXYNOS_GPIO_PERIC0_PA
#define GPIO_PERIC1_PA          EXYNOS_GPIO_PERIC1_PA

/* UART_BT's clocks in CMU_PERIC1 */
#define GATE_MANUAL             (1u << 20)
#define GATE_ON                 (1u << 21)
#ifdef EXYNOS_BT_UART_GATE_UCLK
static const struct { uint16_t off; const char *name; } uart_gates[] = {
	{ EXYNOS_BT_UART_GATE_UCLK, "UART_BT UCLK" }, { EXYNOS_BT_UART_GATE_PCLK, "UART_BT PCLK" },
};
#else
static const struct { uint16_t off; const char *name; } uart_gates[] = {
	{ 0x2034, "GATE_CLK_UART_BT" }, { 0x201C, "RSTNSYNC" }, { 0x20C4, "IPCLK" }, { 0x20C8, "PCLK" },
};
#endif
#define UART_QCH                0x3028
#define UART_DIV                0x1814
#define PERIC1_IP_USER_MUX      0x0120  /* bit 4: 1 = CLKCMU_PERIC1_IP from CMU_TOP, 0 = the oscillator */

/* the UART */
#define ULCON                   0x00
#define UCON                    0x04
#define  UCON_LOOPBACK          (1u << 5)
#define  UCON_CPU_MODES         0x5u    /* TX [3:2] and RX [1:0] by the CPU (interrupt or polling) */
#define UFCON                   0x08
#define  UFCON_FIFO             (1u << 0)
#define  UFCON_RESET_BOTH       (3u << 1)
#define UMCON                   0x0C
#define  UMCON_AFC              (1u << 4)
#define UTRSTAT                 0x10
#define  UTRSTAT_TX_EMPTY       (1u << 2)
#define UERSTAT                 0x14
#define UFSTAT                  0x18
#define  UFSTAT_RX_COUNT        0xffu
#define  UFSTAT_RX_FULL         (1u << 8)
#define  UFSTAT_TX_FULL         (1u << 24)
#define  UFSTAT_TX_COUNT(v)     (((v) >> 16) & 0xffu)
#define UMSTAT                  0x1C
#define  UMSTAT_CTS             (1u << 0)
#define UTXH                    0x20
#define URXH                    0x24
#define UBRDIV                  0x28
#define UFRACVAL                0x2C
#define UINTP                   0x30
#define UINTSP                  0x34
#define UINTM                   0x38
#define USI_CON                 0xC4
#define USI_OPTION              0xC8
#define  USI_CLKREQ_ON          (1u << 1)
#define ULCON_8N1               0x3u
#define BAUD                    115200

/* pins: banks of 4-bit CON (+0), 1-bit DAT (+4), 4-bit PUD (+8) */
#define BANK_GPQ0               0x0A0   /* ALIVE */
#define BANK_GPA2               0x060   /* ALIVE */
#define BANK_GPG2               0x0C0   /* PERIC0 */
#define BANK_GPG3               0x0C0   /* PERIC1 */
#define BANK_GPP6               0x040   /* PERIC1 */
#define PIN_BT_WAKE             0       /* gpg2 */
#define PIN_HOST_WAKE           3       /* gpa2 */
#define PIN_EXP_RESET           6       /* gpg3 */
#define UART_PINS_MASK          0xffffu /* gpq0-0..3; -4 and -5 are SPEEDY's */
#define UART_PINS_CON           0x2222u
#define UART_PINS_PUD           0x3333u
#ifdef EXYNOS_BT_EN_PIN
/*
 * The Exynos 8895 (scion-greatlte): no expander. BT_EN and BT_WAKE are pins of FSYS1's first GPIO bank (with Wi-Fi's),
 * BT_HOST_WAKE is gpa2-3 of ALIVE, the UART's four pins are 1 to 4 of ALIVE's bank at 0x0A0, and UART_BT is a plain UART
 * (no USI) in CMU_PERIC1 with its own gates, Q-channel and user mux. The names above stay; their places are the 8895's.
 */
#undef GPIO_PERIC0_PA
#define GPIO_PERIC0_PA          EXYNOS_GPIO_FSYS1_PA
#undef GPIO_PERIC1_PA
#define GPIO_PERIC1_PA          EXYNOS_GPIO_FSYS1_PA
#undef BANK_GPG2
#define BANK_GPG2               EXYNOS_BT_PIN_BANK
#undef PIN_BT_WAKE
#define PIN_BT_WAKE             EXYNOS_BT_WAKE_PIN
#undef BANK_GPA2
#define BANK_GPA2               EXYNOS_BT_HOST_WAKE_BANK
#undef UART_PINS_MASK
#define UART_PINS_MASK          EXYNOS_BT_UART_PINS_MASK
#undef UART_PINS_CON
#define UART_PINS_CON           EXYNOS_BT_UART_PINS_CON
#undef UART_PINS_PUD
#define UART_PINS_PUD           EXYNOS_BT_UART_PINS_PUD
#undef UART_QCH
#define UART_QCH                EXYNOS_BT_UART_QCH
#undef PERIC1_IP_USER_MUX
#define PERIC1_IP_USER_MUX      EXYNOS_BT_UART_MUX
#endif

/* the expander */
#define EXPANDER                0x22
#define PCAL_INPUT              0x00
#define PCAL_DAT_OUT            0x04
#define PCAL_CONFIG             0x0C
#define BT_EN_BIT               7       /* port 0 */

#define BT_POWER_MS             100     /* bcm43xx.c:99 */

#ifndef EXYNOS_BT_EN_PIN
static struct hakios_hsi2c bus = {
	.name = "bt-i2c",
	.regs_pa = EXYNOS_PERIC1_USI10_HSI2C1_PA,                  /* hsi2c@10930000: USI10_I2C of PERIC1 */
	.usi_mode_pa = EXYNOS_PERIC1_USI10_MODE_PA,              /* USI10's mode word: I2C, as Android leaves it (the header) */
	.cmu_pa = CMU_PERIC1_PA, .cmu_size = CMU_PERIC1_SIZE,
	.gates = { 0x2050, 0x20A8, 0x210C, 0x2110 }, .ngates = 4,
	.qch = 0x304C, .div = 0x1830, .mux = 0x0120,
	.pins_pa = GPIO_PERIC1_PA + BANK_GPP6,  /* gpp6-2 SCL, gpp6-3 SDA: [15:8] */
	.pins_mask = 0xff00u, .pins_want = 0x3300u,
	.ipclk_mhz = 200, .bus_hz = 100000,
};
#endif

static vm_offset_t uart, cmu, alive, peric0, peric1;
static uint32_t uart_mhz = 200;
static bool powered;                    /* BT_EN driven high by this run */
static bool i2c_up;
static uint32_t rx_errors;

static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static uint64_t
deadline_ms(uint32_t ms)
{
	uint64_t interval;

	nanoseconds_to_absolutetime((uint64_t)ms * NSEC_PER_MSEC, &interval);
	return mach_absolute_time() + interval;
}

static uint32_t
pin_con(vm_offset_t gpio, uint32_t bank, unsigned pin)
{
	return (rd(gpio, bank) >> (4 * pin)) & 0xf;
}

static uint32_t
pin_dat(vm_offset_t gpio, uint32_t bank, unsigned pin)
{
	return (rd(gpio, bank + 4) >> pin) & 1;
}

/*
 * The pins are changed through hakios.exynos_gpio.h (a bank by its physical address, under the bank's lock): a bank has
 * no set or clear register, and BT_WAKE's (GPG2 of PERIC0) is the flashlight's and the cameras' resets' too.
 * hakios_exynos_gpio_out() sets the level first, then the function (so the pin never drives the other one). The mappings
 * (alive, peric0, peric1) are for reading the pins.
 */

#ifdef EXYNOS_BT_EN_PIN
static void
look_pins(const char *when)
{
	say("bt: %s: UART pins (ALIVE %#x) CON %08x PUD %08x DAT %02x (RXD TXD RTS CTS want function 2, pull-up: %08x, %08x "
	    "of %08x)\n", when, BANK_GPQ0, rd(alive, BANK_GPQ0), rd(alive, BANK_GPQ0 + 8), rd(alive, BANK_GPQ0 + 4), UART_PINS_CON,
	    UART_PINS_PUD, UART_PINS_MASK);
	say("bt: %s: BT_WAKE (FSYS1 pin %u) function %x level %u; BT_HOST_WAKE (ALIVE %#x pin %u) function %x level %u\n", when,
	    PIN_BT_WAKE, pin_con(peric0, BANK_GPG2, PIN_BT_WAKE), pin_dat(peric0, BANK_GPG2, PIN_BT_WAKE), BANK_GPA2,
	    PIN_HOST_WAKE, pin_con(alive, BANK_GPA2, PIN_HOST_WAKE), pin_dat(alive, BANK_GPA2, PIN_HOST_WAKE));
}
#else
static void
look_pins(const char *when)
{
	say("bt: %s: UART pins gpq0 CON %08x PUD %08x DAT %02x (RXD TXD RTS CTS want function 2, pull-up: [15:0] %04x, %04x)\n",
	    when, rd(alive, BANK_GPQ0), rd(alive, BANK_GPQ0 + 8), rd(alive, BANK_GPQ0 + 4), UART_PINS_CON, UART_PINS_PUD);
	say("bt: %s: BT_WAKE gpg2-0 function %x level %u; BT_HOST_WAKE gpa2-3 function %x level %u; expander reset gpg3-6 "
	    "function %x level %u (1, 1 is running)\n", when, pin_con(peric0, BANK_GPG2, PIN_BT_WAKE),
	    pin_dat(peric0, BANK_GPG2, PIN_BT_WAKE), pin_con(alive, BANK_GPA2, PIN_HOST_WAKE),
	    pin_dat(alive, BANK_GPA2, PIN_HOST_WAKE), pin_con(peric1, BANK_GPG3, PIN_EXP_RESET),
	    pin_dat(peric1, BANK_GPG3, PIN_EXP_RESET));
}
#endif

/* a gate is open while hardware runs it (manual clear) or it is forced on */
static bool
uart_clocks_open(void)
{
	bool open = true;

	for (unsigned i = 0; i < sizeof(uart_gates) / sizeof(uart_gates[0]); i++) {
		uint32_t g = rd(cmu, uart_gates[i].off);

		if ((g & GATE_MANUAL) && !(g & GATE_ON)) {
			open = false;
		}
	}
	return open;
}

static void
look_clocks(void)
{
	uint32_t div = rd(cmu, UART_DIV), mux = rd(cmu, PERIC1_IP_USER_MUX);

	say("bt: UART_BT's clock: PERIC1_IP_USER mux %08x (bit 4: %s), divider %08x (ratio %u: %u MHz if the input is "
	    "Android's 400; %u assumed), Q-channel %08x\n", mux, (mux & (1u << 4)) ? "CMU_TOP's" : "the oscillator, 26 MHz",
	    div, (div & 0xf) + 1, 400 / ((div & 0xf) + 1), uart_mhz, rd(cmu, UART_QCH));
	for (unsigned i = 0; i < sizeof(uart_gates) / sizeof(uart_gates[0]); i++) {
		say("bt:   gate %s %08x\n", uart_gates[i].name, rd(cmu, uart_gates[i].off));
	}
}

static void
look_uart(const char *when)
{
	say("bt: %s: ULCON %x UCON %x UFCON %x UMCON %x UTRSTAT %x UFSTAT %x UMSTAT %x UBRDIV %x UFRACVAL %x UINTM %x "
	    "USI_CON %x USI_OPTION %x\n", when, rd(uart, ULCON), rd(uart, UCON), rd(uart, UFCON), rd(uart, UMCON),
	    rd(uart, UTRSTAT), rd(uart, UFSTAT), rd(uart, UMSTAT), rd(uart, UBRDIV), rd(uart, UFRACVAL), rd(uart, UINTM),
	    rd(uart, USI_CON), rd(uart, USI_OPTION));
}

static void
fifo_reset(void)
{
	uint64_t until = deadline_ms(10);

	wr(uart, UFCON, UFCON_FIFO | UFCON_RESET_BOTH);
	while ((rd(uart, UFCON) & UFCON_RESET_BOTH) && mach_absolute_time() < until) {
	}
	wr(uart, UFCON, UFCON_FIFO);
}

static bool
bt_uart_setup(void)
{
	struct exynos_uart_div d;

#ifdef EXYNOS_BT_CMU_TOP_GATE
	{
		/* the 8895's UART_BT clock (scion-greatlte): CMU_TOP's PERIC1 IP clock on, PLL_SHARED2 / 2 / 2, 200 MHz, then
		 * CMU_PERIC1's user mux to it */
		vm_offset_t top = ml_io_map(EXYNOS_CMU_TOP_PA, 0x4000);

		if (top != 0) {
			wr(top, EXYNOS_BT_CMU_TOP_GATE, rd(top, EXYNOS_BT_CMU_TOP_GATE) | GATE_MANUAL | GATE_ON);
			wr(top, EXYNOS_BT_CMU_TOP_MUX, (rd(top, EXYNOS_BT_CMU_TOP_MUX) & ~0x3u) | EXYNOS_BT_CMU_TOP_MUX_SEL);
			for (unsigned w = 0; w < 1000 && (rd(top, EXYNOS_BT_CMU_TOP_MUX) & (1u << 16)); w++) {
				delay(1);
			}
			wr(top, EXYNOS_BT_CMU_TOP_DIV, (rd(top, EXYNOS_BT_CMU_TOP_DIV) & ~0xfu) | EXYNOS_BT_CMU_TOP_DIV_RATIO);
			for (unsigned w = 0; w < 1000 && (rd(top, EXYNOS_BT_CMU_TOP_DIV) & (1u << 16)); w++) {
				delay(1);
			}
		}
		wr(cmu, PERIC1_IP_USER_MUX, rd(cmu, PERIC1_IP_USER_MUX) | (1u << 4));
		for (unsigned w = 0; w < 1000 && (rd(cmu, PERIC1_IP_USER_MUX) & (1u << 7)); w++) {
			delay(1);
		}
	}
#endif
	if (!exynos_uart_divisor(uart_mhz * 1000000u, BAUD, &d)) {
		say("bt: 3: no divisor for %u baud from %u MHz\n", BAUD, uart_mhz);
		return false;
	}
	say("bt: 3: UART_BT's clocks forced on and its Q-channel enabled; gpq0-0..3 to the UART, pulled up\n");
	for (unsigned i = 0; i < sizeof(uart_gates) / sizeof(uart_gates[0]); i++) {
		wr(cmu, uart_gates[i].off, rd(cmu, uart_gates[i].off) | GATE_MANUAL | GATE_ON);
	}
	wr(cmu, UART_QCH, rd(cmu, UART_QCH) | 3);
	(void)hakios_exynos_gpio_field(GPIO_ALIVE_PA + BANK_GPQ0, EXYNOS_GPIO_PUD, UART_PINS_MASK, UART_PINS_PUD);
	(void)hakios_exynos_gpio_field(GPIO_ALIVE_PA + BANK_GPQ0, EXYNOS_GPIO_CON, UART_PINS_MASK, UART_PINS_CON);
	say("bt: 3: the UART: out of USI reset, interrupts masked, FIFOs on and emptied, 8N1, UBRDIV %u UFRACVAL %u "
	    "(%u baud from %u MHz)\n", d.ubrdiv, d.fracval, d.actual, uart_mhz);
#ifndef EXYNOS_BT_UART_NO_USI
	wr(uart, USI_CON, 1);
	delay(1);
	wr(uart, USI_CON, 0);
	delay(1);
	wr(uart, USI_OPTION, USI_CLKREQ_ON);
#endif
	wr(uart, UINTM, 0xf);
	wr(uart, UINTP, 0xf);
	wr(uart, UINTSP, 0xf);
	wr(uart, UCON, 0);
	wr(uart, UMCON, 0);
	fifo_reset();
	wr(uart, ULCON, ULCON_8N1);
	wr(uart, UBRDIV, d.ubrdiv);
	wr(uart, UFRACVAL, d.fracval);
	(void)rd(uart, UERSTAT);
	look_uart("3: set up");
	return true;
}

/* bytes out, waiting while the FIFO is full (with flow control on, while the chip holds CTS) */
static bool
bt_write(const uint8_t *b, size_t n, uint32_t timeout_ms)
{
	uint64_t until = deadline_ms(timeout_ms);

	for (size_t i = 0; i < n; i++) {
		while (rd(uart, UFSTAT) & UFSTAT_TX_FULL) {
			if (mach_absolute_time() > until) {
				say("bt: sending stopped at byte %zu of %zu: UFSTAT %x UMSTAT %x (CTS %s)\n", i, n, rd(uart, UFSTAT),
				    rd(uart, UMSTAT), (rd(uart, UMSTAT) & UMSTAT_CTS) ? "asserted" : "not asserted");
				return false;
			}
		}
		wr(uart, UTXH, b[i]);
	}
	return true;
}

/* one byte in, or -1 when there is none */
static int
bt_getc(void)
{
	uint32_t st = rd(uart, UFSTAT);

	if ((st & UFSTAT_RX_COUNT) == 0 && !(st & UFSTAT_RX_FULL)) {
		return -1;
	}
	if (rd(uart, UERSTAT) & 0xf) {
		rx_errors++;
	}
	return (int)(rd(uart, URXH) & 0xff);
}

static bool
bt_uart_loopback(void)
{
	static const char probe[] = "HakiOS BT loop!";
	uint8_t got[sizeof(probe)];
	size_t n = 0;
	uint64_t until;

	say("bt: 3: the UART's internal loopback (no chip involved): %zu bytes out and back\n", sizeof(probe));
	wr(uart, UCON, UCON_LOOPBACK | UCON_CPU_MODES);
	fifo_reset();
	if (!bt_write((const uint8_t *)probe, sizeof(probe), 100)) {
		wr(uart, UCON, UCON_CPU_MODES);
		return false;
	}
	until = deadline_ms(50);
	while (n < sizeof(probe) && mach_absolute_time() < until) {
		int c = bt_getc();

		if (c >= 0) {
			got[n++] = (uint8_t)c;
		}
	}
	wr(uart, UCON, UCON_CPU_MODES);
	fifo_reset();
	if (n != sizeof(probe) || memcmp(got, probe, sizeof(probe)) != 0) {
		say("bt: 3: loopback: %zu of %zu bytes came back%s: the UART is not running (UFSTAT %x)\n", n, sizeof(probe),
		    n == sizeof(probe) ? ", not the same" : "", rd(uart, UFSTAT));
		return false;
	}
	say("bt: 3: loopback: all %zu bytes came back\n", n);
	return true;
}

#ifdef EXYNOS_BT_EN_PIN
/*
 * The Exynos 8895's BT_EN is a GPIO (scion-greatlte), not the expander's P0_7: an output's level is its DAT_OUT, and its
 * direction (CONFIG) is set along with it. Step 2 has no expander to bring up; it turns on the PMIC's 32 kHz buffer for
 * the chip's sleep clock (ACPM).
 */
static bool
pcal_bt_en_bit(uint8_t reg, bool on)
{
	if (reg == PCAL_DAT_OUT) {
		(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + EXYNOS_BT_PIN_BANK, EXYNOS_BT_EN_PIN, on);
	}
	return true;
}

static bool
look_expander(const char *when)
{
	say("bt: %s: BT_EN (pin %u of FSYS1's bank) function %x level %u\n", when, EXYNOS_BT_EN_PIN,
	    pin_con(peric0, EXYNOS_BT_PIN_BANK, EXYNOS_BT_EN_PIN), pin_dat(peric0, EXYNOS_BT_PIN_BANK, EXYNOS_BT_EN_PIN));
	return true;
}

static bool
expander_up(void)
{
#ifdef EXYNOS_BT_RTCBUF_REG
	uint8_t was = 0, now = 0;

	if (hakios_acpm_init(say) && hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, EXYNOS_BT_RTCBUF_REG, &was) == 0 &&
	    hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, EXYNOS_BT_RTCBUF_REG, EXYNOS_BT_RTCBUF_ON, EXYNOS_BT_RTCBUF_ON) == 0 &&
	    hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, EXYNOS_BT_RTCBUF_REG, &now) == 0) {
		say("bt: 2: no expander on this SoC; the PMIC's 32 kHz buffer (%#x) %#x, now %#x\n", EXYNOS_BT_RTCBUF_REG, was, now);
	} else {
		say("bt: 2: no expander on this SoC; the PMIC's 32 kHz buffer could not be set through ACPM\n");
	}
#endif
	return look_expander("2");
}
#else
static bool
pcal_get(uint8_t reg, uint8_t *value)
{
	uint32_t e = hakios_hsi2c_read_reg(&bus, EXPANDER, reg, value, 1);

	if (e != 0) {
		say("bt: the expander's register %02x could not be read (%x)\n", reg, e);
		return false;
	}
	return true;
}

/* The expander is shared: the fingerprint reader's reset is on it too (hakios_pcal6524_p0). One read, change and write at a time. */
static LCK_GRP_DECLARE(pcal_lock_group, "hakios-pcal6524");
static LCK_MTX_DECLARE(pcal_lock, &pcal_lock_group);

/* one bit of port 0's DAT_OUT or CONFIG, and nothing else; read back. With pcal_lock held */
static bool
pcal_p0_bit(uint8_t reg, unsigned bit, bool on)
{
	uint8_t now, want, back = 0, buf[2];

	if ((reg != PCAL_DAT_OUT && reg != PCAL_CONFIG) || !pcal_get(reg, &now)) {
		return false;
	}
	want = pcal_with_bit(now, bit, on);
	buf[0] = reg;
	buf[1] = want;
	if (want != now && hakios_hsi2c_message(&bus, EXPANDER, false, buf, 2, true) != 0) {
		say("bt: the expander's register %02x could not be written\n", reg);
		return false;
	}
	if (!pcal_get(reg, &back) || back != want) {
		say("bt: the expander's register %02x: %02x written over %02x, %02x read back\n", reg, want, now, back);
		return false;
	}
	return true;
}

static bool
pcal_bt_en_bit(uint8_t reg, bool on)
{
	bool ok;

	lck_mtx_lock(&pcal_lock);
	ok = pcal_p0_bit(reg, BT_EN_BIT, on);
	lck_mtx_unlock(&pcal_lock);
	return ok;
}

static bool
look_expander(const char *when)
{
	uint8_t in[3], out[3], cfg[3];
	bool ok = true;

	lck_mtx_lock(&pcal_lock);
	for (unsigned p = 0; ok && p < 3; p++) {
		ok = pcal_get((uint8_t)(PCAL_INPUT + p), &in[p]) && pcal_get((uint8_t)(PCAL_DAT_OUT + p), &out[p]) &&
		    pcal_get((uint8_t)(PCAL_CONFIG + p), &cfg[p]);
	}
	lck_mtx_unlock(&pcal_lock);
	if (!ok) {
		return false;
	}
	say("bt: %s: the expander: input %02x %02x %02x, output %02x %02x %02x, direction %02x %02x %02x (1 an input); "
	    "BT_EN (P0_7) %s, driving %u, reads %u\n", when, in[0], in[1], in[2], out[0], out[1], out[2], cfg[0], cfg[1], cfg[2],
	    (cfg[0] >> BT_EN_BIT) & 1 ? "an input" : "an output", (out[0] >> BT_EN_BIT) & 1, (in[0] >> BT_EN_BIT) & 1);
	return true;
}

/* with pcal_lock held */
static bool
expander_bus_up(void)
{
	if (!i2c_up) {
		say("bt: 2: the expander's bus: USI10_I2C's clocks on, USI10's mode I2C (Android's), gpp6-2/3 function 3, "
		    "the controller reset, %u kHz\n", bus.bus_hz / 1000);
		hakios_hsi2c_power(&bus);
		hakios_hsi2c_reset(&bus);
		i2c_up = true;
	}
	if (pin_con(peric1, BANK_GPG3, PIN_EXP_RESET) != 1 || pin_dat(peric1, BANK_GPG3, PIN_EXP_RESET) != 1) {
		uint32_t release = 0;

		PE_parse_boot_argn("bt_expander_reset", &release, sizeof(release));
		if (release != 1) {
			say("bt: 2: the expander is held in reset (gpg3-6 not an output high): it is left so; "
			    "bt_expander_reset=1 lets it go as Android does\n");
			return false;
		}
		say("bt: 2: the expander out of reset: gpg3-6 an output, high (bt_expander_reset=1), then 10 ms\n");
		(void)hakios_exynos_gpio_out(GPIO_PERIC1_PA + BANK_GPG3, PIN_EXP_RESET, true);
		sleep_ms(10);
	}
	return true;
}

static bool
expander_up(void)
{
	bool ok;

	lck_mtx_lock(&pcal_lock);
	ok = expander_bus_up();
	lck_mtx_unlock(&pcal_lock);
	return ok && look_expander("2");
}

/*
 * For another driver: a pin of the expander's port 0 made an output at a level (the level first, so it never drives the other
 * one). Not BT_EN's. Works with bt=0 too. False if the expander does not answer or is held in reset.
 */
bool
hakios_pcal6524_p0(unsigned bit, bool high)
{
	bool ok;

	if (bit >= BT_EN_BIT) {
		return false;
	}
	lck_mtx_lock(&pcal_lock);
	if (!peric1) {
		peric1 = ml_io_map(GPIO_PERIC1_PA, 0x1000);
	}
	ok = peric1 && (bus.regs || hakios_hsi2c_map(&bus, say)) && expander_bus_up() && pcal_p0_bit(PCAL_DAT_OUT, bit, high) &&
	    pcal_p0_bit(PCAL_CONFIG, bit, false);
	lck_mtx_unlock(&pcal_lock);
	return ok;
}
#endif

static void
power_off(const char *why)
{
	if (powered) {
		say("bt: the chip off (%s): BT_EN low, BT_WAKE low\n", why);
		if (!pcal_bt_en_bit(PCAL_DAT_OUT, false)) {
			say("bt: BT_EN could not be brought low: the chip may still be powered until the phone restarts\n");
		}
		powered = false;
	}
	if (peric0 && pin_con(peric0, BANK_GPG2, PIN_BT_WAKE) == 1) {
		(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + BANK_GPG2, PIN_BT_WAKE, false);
	}
}

static bool
power_on(void)
{
	say("bt: 4: BT_WAKE (gpg2-0) an output, high\n");
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + BANK_GPG2, PIN_BT_WAKE, true);
	say("bt: 4: BT_EN (expander P0_7) an output, low, as Android's probe leaves it; 10 ms\n");
	if (!pcal_bt_en_bit(PCAL_DAT_OUT, false) || !pcal_bt_en_bit(PCAL_CONFIG, false)) {
		return false;
	}
	sleep_ms(10);
	say("bt: 4: BT_EN high: the chip powered; %u ms\n", BT_POWER_MS);
	powered = true;
	if (!pcal_bt_en_bit(PCAL_DAT_OUT, true)) {
		return false;
	}
	sleep_ms(BT_POWER_MS);
	look_expander("4");
	look_pins("4");
	say("bt: 4: UMSTAT %x (CTS %s), UFSTAT %x\n", rd(uart, UMSTAT), (rd(uart, UMSTAT) & UMSTAT_CTS) ? "asserted" : "not "
	    "asserted", rd(uart, UFSTAT));
	{
		int c, n = 0;

		while ((c = bt_getc()) >= 0 && n < 64) {
			if (n++ == 0) {
				say("bt: 4: the chip sent on its own:");
			}
			say(" %02x", c);
		}
		say(n ? "\n" : "bt: 4: nothing from the chip on its own (as expected)\n");
	}
	return true;
}

#if __has_include(<vm/vm_kern_xnu.h>)   /* xnu-12377 (ios-27): read .hcd from iOS root filesystem */
/*
 * Starbite port: the patch from the iOS root filesystem (the header's note). A file of at most 1 MB, a regular one,
 * read whole into memory and kept (bt=7 may patch the chip a second time). 0 or an errno.
 */
#define HCD_DIR                 "/private/var/hakios/bt/"
#define HCD_MAX                 (1u << 20)

static int
root_file(const char *path, uint64_t max, uint8_t **data, uint64_t *size)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	off_t len = 0;
	int e, resid = 0;
	uint8_t *buf;

	if (rootvnode == NULLVP) {
		return EAGAIN;
	}
	if ((e = vnode_open(path, FREAD, 0, 0, &vp, ctx)) != 0) {
		return e;
	}
	if (vnode_vtype(vp) != VREG) {
		e = EFTYPE;
	} else if ((e = vnode_size(vp, &len, ctx)) == 0 && (len <= 0 || (uint64_t)len > max)) {
		e = EFBIG;
	}
	if (e == 0) {
		buf = kalloc_data((vm_size_t)len, Z_WAITOK | Z_ZERO);
		if (buf == NULL) {
			e = ENOMEM;
		} else if ((e = vn_rdwr(UIO_READ, vp, (caddr_t)buf, (int)len, 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx),
		    &resid, current_proc())) != 0 || resid != 0) {
			kfree_data(buf, (vm_size_t)len);
			e = e != 0 ? e : EIO;
		} else {
			*data = buf;
			*size = (uint64_t)len;
		}
	}
	(void)vnode_close(vp, FREAD, ctx);
	return e;
}

/* is there a file at path (the root filesystem mounted)? */
static bool
root_has(const char *path)
{
	vnode_t vp = NULLVP;

	if (rootvnode == NULLVP || vnode_lookup(path, 0, &vp, vfs_context_kernel()) != 0) {
		return false;
	}
	vnode_put(vp);
	return true;
}

static uint8_t *hcd_data;
static uint64_t hcd_size;
static char hcd_file[128];

/* the candidates in turn, each second, until one is read or bt_hcd_wait seconds have gone */
static const uint8_t *
module_patch(char *file, size_t room, uint64_t *size)
{
	char arg[96] = "", module[16] = "", paths[2][128];
	unsigned npaths = 0;
	uint32_t wait_s = 180, otp_wait = 120, wifi_steps = 0;
	bool guessed = false;
	int last[2] = { 0, 0 };

	if (hcd_data != NULL) {
		strlcpy(file, hcd_file, room);
		*size = hcd_size;
		return hcd_data;
	}
	PE_parse_boot_argn("bt_hcd_wait", &wait_s, sizeof(wait_s));
	PE_parse_boot_argn("bt_otp_wait", &otp_wait, sizeof(otp_wait));
	PE_parse_boot_argn("brcmfmac", &wifi_steps, sizeof(wifi_steps));
	if (wifi_steps < 2) {
		otp_wait = 0;           /* nobody reads the chip's OTP in this run */
	}
	if (PE_parse_boot_arg_str("bt_hcd", arg, sizeof(arg)) && arg[0] != 0) {
		snprintf(paths[npaths++], sizeof(paths[0]), "%s%s", arg[0] == '/' ? "" : HCD_DIR, arg);
	} else if (PE_parse_boot_arg_str("bt_module", module, sizeof(module)) && module[0] != 0) {
		snprintf(paths[npaths++], sizeof(paths[0]), HCD_DIR "bcm4361B2_%s.hcd", module);
	} else {
		guessed = true;
		snprintf(paths[npaths++], sizeof(paths[0]), HCD_DIR "bcm4361B2_murata.hcd");
		snprintf(paths[npaths++], sizeof(paths[0]), HCD_DIR "bcm4361B2_semco.hcd");
	}
	say("bt: 6: the patch from the root filesystem: %s%s%s (waiting up to %u s for it)\n", paths[0],
	    npaths > 1 ? ", else " : "", npaths > 1 ? paths[1] : "", wait_s);
	for (uint32_t waited = 0; ; waited++) {
		/*
		 * Both modules' patches on the root and nobody said which: the module's own, as Wi-Fi read it from the chip's OTP
		 * (brcmfmac=2 and up, after wifi_delay=), waited for up to bt_otp_wait seconds while both are there; then Murata's
		 * first, as before. One patch on the root is taken at once, as before.
		 */
		if (guessed && npaths == 2) {
			const char *read = hakios_bcm4361_module();

			if (read != NULL && (strcmp(read, "murata") == 0 || strcmp(read, "semco") == 0)) {
				snprintf(paths[0], sizeof(paths[0]), HCD_DIR "bcm4361B2_%s.hcd", read);
				npaths = 1;
				guessed = false;
				say("bt: 6: the module is %s's, as Wi-Fi read it from the chip's OTP: %s\n", read, paths[0]);
			} else if (waited < otp_wait && root_has(paths[0]) && root_has(paths[1])) {
				if (waited % 30 == 0) {
					say("bt: 6: both patches are on the root: waiting up to %u s for Wi-Fi to read the module from the "
					    "chip's OTP (bt_otp_wait=, bt_module=)\n", otp_wait);
				}
				sleep_ms(1000);
				continue;
			}
		}
		for (unsigned k = 0; k < npaths; k++) {
			uint8_t *d = NULL;
			uint64_t s = 0;

			last[k] = root_file(paths[k], HCD_MAX, &d, &s);
			if (last[k] == 0) {
				hcd_data = d;
				hcd_size = s;
				strlcpy(hcd_file, paths[k], sizeof(hcd_file));
				strlcpy(file, paths[k], room);
				*size = s;
				say("bt: 6: the patch is %s%s\n", paths[k], guessed ? ": A GUESS of the module (bt_module=murata or "
				    "semco says which)" : "");
				return hcd_data;
			}
		}
		if (waited >= wait_s) {
			break;
		}
		if (waited % 30 == 0) {
			say("bt: 6: %s (%s, errno %d)%s: waiting\n", paths[0], rootvnode == NULLVP ? "no root filesystem yet" :
			    "not read", last[0], npaths > 1 ? " and the other" : "");
		}
		sleep_ms(1000);
	}
	snprintf(file, room, "%s", paths[0]);
	say("bt: 6: %s not read (errno %d%s) after %u s\n", paths[0], last[0], rootvnode == NULLVP ? ", no root filesystem" :
	    "", wait_s);
	return NULL;
}
#else   /* xnu-8796: image file and VENDOR partition */
/*
 * The patch from fw/ under its vendor name (devices/starlte/firmware/bt/, DEVICE=starlte), else from the phone's own
 * VENDOR partition, read at run time (drivers/storage/hakios.ext4.c, with ufs=2), so that
 * no image carries it: /vendor/firmware/bcm4361B2_<module>.hcd (LineageOS) or /vendor/etc/bluetooth/ (Samsung's Android,
 * looked in second). Which module the phone has (Murata or SEMCO): bt_module=murata or semco says it; else what Wi-Fi
 * read from the chip's OTP in this run (hakios_bcm4361_module(), with brcmfmac=2 and up, waited for up to 30 s); else
 * Murata's is taken first and the log says that it is a guess (the patch's own description, logged below,
 * names its module: Murata's "Crown 1QW", SEMCO's "Crown E32A"; Wi-Fi's NVRAM is chosen by the same module). For each
 * module in turn fw/bcm4361B2_<module>.hcd first, then VENDOR's; bt_vendor=0 leaves VENDOR alone. `file` gets the name
 * used, for the log.
 */
static const uint8_t *
module_patch(char *file, size_t room, uint64_t *size)
{
	static const char *const dirs[] = { "/firmware/", "/etc/bluetooth/" };
	char module[16] = "", partition[24] = "VENDOR", path[96];
	const char *modules[2] = { "murata", "semco" };
	const uint8_t *data = NULL;
	uint32_t enabled = 1;
	bool guessed;

	PE_parse_boot_argn("bt_vendor", &enabled, sizeof(enabled));
	PE_parse_boot_arg_str("bt_vendor_part", partition, sizeof(partition));
	guessed = !PE_parse_boot_arg_str("bt_module", module, sizeof(module)) || module[0] == 0;
	if (guessed) {
		uint32_t wifi_steps = 0;
		const char *read = hakios_bcm4361_module();

		/* Wi-Fi reads the module's ID in the chip's OTP at brcmfmac=2 and up: wait for it, if it is on its way */
		PE_parse_boot_argn("brcmfmac", &wifi_steps, sizeof(wifi_steps));
		for (int waited = 0; read == NULL && wifi_steps >= 2 && waited < 30; waited++) {
			if (waited == 0) {
				say("bt: 6: waiting up to 30 s for Wi-Fi to read which module the chip is (brcmfmac=%u)\n", wifi_steps);
			}
			sleep_ms(1000);
			read = hakios_bcm4361_module();
		}
		if (read != NULL) {
			strlcpy(module, read, sizeof(module));
			guessed = false;
			say("bt: 6: the module is %s's, as Wi-Fi read it from the chip's OTP\n", module);
		}
	}
	if (!guessed) {
		modules[0] = module;
		modules[1] = NULL;
	}
	for (unsigned m = 0; m < 2 && modules[m] != NULL && data == NULL; m++) {
		char name[48];

#ifdef EXYNOS_BT_HCD_B0
		snprintf(name, sizeof(name), "bcm4361B0_%s.hcd", modules[m]);
#else
		snprintf(name, sizeof(name), "bcm4361B2_%s.hcd", modules[m]);
#endif
		if ((data = hakios_image_file("fw", name, size, NULL)) != NULL) {
			snprintf(file, room, "fw/%s", name);
			say("bt: 6: the patch is fw/%s of the small image%s\n", name, guessed ? ": A GUESS of the module (bt_module="
			    "murata or semco says which)" : "");
			break;
		}
		for (unsigned d = 0; d < sizeof(dirs) / sizeof(dirs[0]) && data == NULL && enabled != 0; d++) {
#ifdef EXYNOS_BT_HCD_B0
			snprintf(path, sizeof(path), "%sbcm4361B0_%s.hcd", dirs[d], modules[m]);
#else
			snprintf(path, sizeof(path), "%sbcm4361B2_%s.hcd", dirs[d], modules[m]);
#endif
			if (hakios_partition_file(partition, "/vendor", path, 1u << 20, &data, size) != 0) {
				data = NULL;
			} else {
				snprintf(file, room, "%s:%s", partition, path);
				say("bt: 6: the patch is the phone's %s%s\n", path, guessed ? ": A GUESS of the module (bt_module=murata "
				    "or semco says which)" : "");
			}
		}
	}
	return data;
}
#endif   /* __has_include(<vm/vm_kern_xnu.h>) / module_patch */

/* the patch for the shared half: from the image, the root or VENDOR, whichever this kernel reads */
static const uint8_t *
find_patch(char *name, size_t cap, uint64_t *patch_size)
{
#ifdef EXYNOS_BT_HCD_B0
	char file[128] = "bcm4361B0.hcd";
#else
	char file[128] = "bcm4361B2.hcd";
#endif
	const uint8_t *data = NULL;
	uint64_t size = 0;

	/* note: for xnu-8796 the file name default is "bcm4361B2.hcd" (see declaration above); for 12377 it is "" */
#if __has_include(<vm/vm_kern_xnu.h>)   /* xnu-12377: patch from iOS root filesystem */
	data = module_patch(file, sizeof(file), &size);
	if (data == NULL) {
		say("bt: 6: SKIPPED: no patch (put the phone's own bcm4361B2_<module>.hcd, from its VENDOR partition, in "
		    HCD_DIR ", or name one with bt_hcd=<path>)\n");
#else   /* xnu-8796: image file first, then VENDOR */
	PE_parse_boot_arg_str("bt_hcd", file, sizeof(file));
	for (int tries = 0; tries < 10 && data == NULL; tries++) {
		data = hakios_image_file("fw", file, &size, NULL);
		if (data == NULL) {
			sleep_ms(500);
		}
	}
	if (data != NULL) {
		char shown[sizeof(file)];

		snprintf(shown, sizeof(shown), "fw/%s", file);
		strlcpy(file, shown, sizeof(file));
	} else {
		data = module_patch(file, sizeof(file), &size);
	}
	if (data == NULL) {
		say("bt: 6: no patch: neither fw/%s of the small image nor the phone's VENDOR (/firmware/bcm4361B2_<module>.hcd, "
		    "with ufs=2; devices/starlte/BLUETOOTH.md)\n", file);
#endif   /* __has_include(<vm/vm_kern_xnu.h>) / patch loading */
		return NULL;
	}
	strlcpy(name, file, cap);
	*patch_size = size;
	return data;
}

/* the UART's rate, once what it is sending has gone */
static bool
uart_set_baud(uint32_t baud)
{
	struct exynos_uart_div d;
	uint64_t until = deadline_ms(50);

	if (!exynos_uart_divisor(uart_mhz * 1000000u, baud, &d)) {
		say("bt: no divisor for %u baud from %u MHz\n", baud, uart_mhz);
		return false;
	}
	while (!(rd(uart, UTRSTAT) & UTRSTAT_TX_EMPTY) && mach_absolute_time() < until) {
	}
	wr(uart, UBRDIV, d.ubrdiv);
	wr(uart, UFRACVAL, d.fracval);
	say("bt: the UART at %u baud: UBRDIV %u UFRACVAL %u (%u from %u MHz)\n", baud, d.ubrdiv, d.fracval, d.actual, uart_mhz);
	return true;
}

/* "xx:xx:xx:xx:xx:xx" (text, upper or lower case) into HCI's order (last byte first), or false */
static bool
addr_parse(const char *t, size_t n, uint8_t out[6])
{
	unsigned at = 0;

	for (int i = 5; i >= 0; i--) {
		uint8_t v = 0;

		for (int k = 0; k < 2; k++, at++) {
			char c = at < n ? t[at] : 0;

			v = (uint8_t)(v << 4);
			if (c >= '0' && c <= '9') {
				v |= (uint8_t)(c - '0');
			} else if (c >= 'a' && c <= 'f') {
				v |= (uint8_t)(c - 'a' + 10);
			} else if (c >= 'A' && c <= 'F') {
				v |= (uint8_t)(c - 'A' + 10);
			} else {
				return false;
			}
		}
		out[i] = v;
		if (i > 0 && (at >= n || t[at++] != ':')) {
			return false;
		}
	}
	return (out[0] | out[1] | out[2] | out[3] | out[4] | out[5]) != 0;
}

/*
 * The phone's own address for the chip, as Samsung's Android gives it: the text in /efs/bluetooth/bt_addr (the EFS
 * partition, read here and never written: drivers/storage/hakios.ext4.c, the phone's storage up as for the patch),
 * sent with Broadcom's Write_BD_ADDR (0xFC01, the address in HCI's order: btbcm.c:93 btbcm_set_bdaddr()). Without it the
 * chip keeps Broadcom's default, 43:61:b2:00:1f:ac, and two devices with the same address can be confused for one
 * another by a peer (two phones near each other, or a headset paired with both). bt_addr=<a> gives an address;
 * bt_addr=0 keeps the default.
 */
#if __has_include(<vm/vm_kern_xnu.h>)   /* xnu-12377: EFS through the modem's read-only ext4 reader */
static int
efs_read(__unused void *ctx, uint64_t off, void *dst, uint32_t len)
{
	return hakios_ufs_read_partition("EFS", off, dst, len, NULL);
}

/* bt_addr_efs=1: the text of EFS:/bluetooth/bt_addr (hakios.ext4ro.h: no write path; EFS is not mounted). Not yet run */
static bool
efs_addr(uint8_t want[6])
{
	struct ext4ro fs = { .read = efs_read, .ctx = NULL };
	uint8_t text[64];
	uint64_t got = 0;
	bool ok = false;

	if (ext4ro_open(&fs) != 0 || fs.block_size == 0 || fs.block_size > 65536) {
		return false;
	}
	fs.blk = kalloc_data(fs.block_size, Z_WAITOK);
	fs.blk2 = kalloc_data(fs.block_size, Z_WAITOK);
	if (fs.blk != NULL && fs.blk2 != NULL && ext4ro_read_file(&fs, "/bluetooth/bt_addr", text, sizeof(text), &got) == 0) {
		ok = addr_parse((const char *)text, (size_t)got, want);
	}
	if (fs.blk != NULL) {
		kfree_data(fs.blk, fs.block_size);
	}
	if (fs.blk2 != NULL) {
		kfree_data(fs.blk2, fs.block_size);
	}
	return ok;
}
#endif

/* the address for the chip: bt_addr=, or the phone's own */
static bool
own_address(uint8_t want[6], const char **from)
{
	char arg[24] = "";
#if !__has_include(<vm/vm_kern_xnu.h>)   /* xnu-8796: EFS reader variables */
	const uint8_t *data = NULL;
	uint64_t size = 0;
#endif

	if (PE_parse_boot_arg_str("bt_addr", arg, sizeof(arg)) && arg[0] != 0) {
		if (strcmp(arg, "0") == 0) {
			say("bt: 7: bt_addr=0: the chip keeps its default address\n");
			return false;
		}
		if (!addr_parse(arg, strlen(arg), want)) {
			say("bt: 7: bt_addr=%s is not an address (xx:xx:xx:xx:xx:xx): the chip keeps its own\n", arg);
			return false;
		}
		*from = "bt_addr=";
	} else {
#if __has_include(<vm/vm_kern_xnu.h>)   /* xnu-12377: EFS read only with bt_addr_efs=1 (efs_addr() below) */
		uint32_t efs = 0;

		if (!PE_parse_boot_argn("bt_addr_efs", &efs, sizeof(efs)) || efs == 0 || !efs_addr(want)) {
			say("bt: 7: no bt_addr=<a>%s: the chip keeps its default\n", efs ? ", and EFS:/bluetooth/bt_addr not read or "
			    "not an address" : " (bt_addr_efs=1 reads the phone's own from EFS:/bluetooth/bt_addr)");
			return false;
		}
		*from = "the phone's EFS:/bluetooth/bt_addr (bt_addr_efs=1)";
#else   /* xnu-8796: read address from EFS partition */
		if (hakios_partition_file("EFS", "/efs", "/bluetooth/bt_addr", 64, &data, &size) == 0 && data != NULL &&
		    addr_parse((const char *)data, (size_t)size, want)) {
			*from = "the phone's EFS:/bluetooth/bt_addr";
		} else {
			say("bt: 7: no address of the phone's own (EFS:/bluetooth/bt_addr not read, or not an address): the chip keeps "
			    "its default\n");
			return false;
		}
#endif   /* __has_include(<vm/vm_kern_xnu.h>) / EFS reader */
	}
	return true;
}

static void
uart_state(char *out, size_t cap)
{
	snprintf(out, cap, "UFSTAT %x UMSTAT %x", rd(uart, UFSTAT), rd(uart, UMSTAT));
}

static uint32_t
uart_errors(void)
{
	return rx_errors;
}

static bool
clear_to_send(void)
{
	return (rd(uart, UMSTAT) & UMSTAT_CTS) != 0;
}

static bool
passed(uint64_t deadline)
{
	return mach_absolute_time() >= deadline;
}

static const struct bcm_link_ops link_ops = {
	.log = say, .getc = bt_getc, .write = bt_write, .fifo_reset = fifo_reset, .set_baud = uart_set_baud, .state = uart_state,
	.errors = uart_errors, .sleep_ms = sleep_ms, .deadline_ms = deadline_ms, .passed = passed,
};
/* 0xFC45 above 3 Mbaud, as hci_bcm.c's bcm_set_baudrate() */
static struct hakios_bcm_bt_port port = {
	.link = { .ops = &link_ops, .clock48_above = 3000000, .baud = BAUD },
	.power_on = power_on, .power_off = power_off, .clear_to_send = clear_to_send, .patch = find_patch, .address = own_address,
};

static void
bt_thread(void *arg, wait_result_t wr_unused)
{
	uint32_t steps = (uint32_t)(uintptr_t)arg, keep = 0;

	(void)wr_unused;
	PE_parse_boot_argn("bt_keep", &keep, sizeof(keep));
	PE_parse_boot_argn("bt_uart_mhz", &uart_mhz, sizeof(uart_mhz));
	if (uart_mhz < 26 || uart_mhz > 400) {
		uart_mhz = 200;
	}
	uart = ml_io_map(UART_PA, 0x1000);
	cmu = ml_io_map(CMU_PERIC1_PA, CMU_PERIC1_SIZE);
	alive = ml_io_map(GPIO_ALIVE_PA, 0x1000);
	peric0 = ml_io_map(GPIO_PERIC0_PA, 0x1000);
#ifdef EXYNOS_BT_EN_PIN
	peric1 = ml_io_map(GPIO_PERIC1_PA, 0x1000);
	if (!uart || !cmu || !alive || !peric0 || !peric1) {
		say("bt: a block could not be mapped: off\n");
		goto out;
	}
	say("bt: bt=%u: the BCM4361's Bluetooth on UART_BT (%#lx), BT_EN on pin %u of FSYS1's GPIO\n", steps, UART_PA,
	    EXYNOS_BT_EN_PIN);
#else
	bool mapped;

	lck_mtx_lock(&pcal_lock);
	peric1 = ml_io_map(GPIO_PERIC1_PA, 0x1000);
	mapped = hakios_hsi2c_map(&bus, say);
	lck_mtx_unlock(&pcal_lock);
	if (!uart || !cmu || !alive || !peric0 || !peric1 || !mapped) {
		say("bt: a block could not be mapped: off\n");
		goto out;
	}
	say("bt: bt=%u: the BCM4361's Bluetooth on UART_BT (0x10840000), BT_EN on the PCAL6524 at 0x22 of hsi2c@10930000\n",
	    steps);
#endif
	say("bt: 1: a look, reading only\n");
	look_clocks();
	look_pins("1");
	if (uart_clocks_open()) {
		look_uart("1");
	} else {
		say("bt: 1: a gate of UART_BT is forced off: its registers are not read\n");
	}
	if (steps < 2) {
		goto out;
	}
	if (!expander_up() || steps < 3) {
		goto out;
	}
	if (!bt_uart_setup() || !bt_uart_loopback()) {
		goto out;
	}
	say("bt: 3: flow control on (RTS/CTS, as Android's)\n");
	wr(uart, UMCON, UMCON_AFC);
	if (steps < 4) {
		goto out;
	}
	if (!power_on() || steps < 5) {
		goto done;
	}
	if (hakios_bcm_bt_run(&port, steps)) {
		goto out;
	}
done:
	if (keep == 1 && powered) {
		say("bt: bt_keep=1: the chip left powered\n");
	} else {
		power_off("the steps are done");
	}
out:
	say("bt: done (%u receive errors, %u bytes not a packet)\n", rx_errors, port.link.rx.dropped_bytes);
	thread_terminate(current_thread());
}

void
hakios_bcm4361_bt_init(void)
{
	uint32_t steps = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("bt", &steps, sizeof(steps)) || steps == 0) {
		return;
	}
	if (pe_arm_get_soc_base_phys() != EXYNOS_SOC_BASE_PA) {
		return;                 /* not the Exynos 9810's (the POCO's bt=N is hakios.bt.c's) */
	}
	if (steps > 7) {
		steps = 7;
	}
	if (kernel_thread_start(bt_thread, (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

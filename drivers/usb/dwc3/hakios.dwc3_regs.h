/* SPDX-License-Identifier: MIT-0 */
/*
 * The DesignWare DWC3's registers and fields, its endpoint commands, TRBs and events, as the USB gadget driver uses them
 * (hakios.dwc3.c; hakios.dwc3_tune.h for the ones a SoC has a say in). Numbers only, plain C.
 */
#ifndef _HAKIOS_DWC3_REGS_H_
#define _HAKIOS_DWC3_REGS_H_

/* DWC3 registers and fields: drivers/usb/dwc3/core.h of the BSP, line numbers given */
#define GSBUSCFG0               0xc100u         /* :83 */
#define  GSBUSCFG0_INCRBRSTEN   (1u << 0)       /* :161 */
#define  GSBUSCFG0_INCR4BRSTEN  (1u << 1)       /* mainline core.h:194 */
#define  GSBUSCFG0_INCR16BRSTEN (1u << 3)       /* :164 */
#define  GSBUSCFG0_BURST_MASK   0xffu           /* mainline core.h:196 */
#define  GSBUSCFG0_REQINFO      ((2u << 16) | (2u << 20) | (2u << 24) | (2u << 28))    /* :169-172 */
#define GSBUSCFG1               0xc104u         /* :84 */
#define  GSBUSCFG1_BREQLIMIT(n) ((n) << 8)      /* :177 */
#define GCTL                    0xc110u         /* :87 */
#define  GCTL_DSBLCLKGTNG       (1u << 0)       /* :227 */
#define  GCTL_SCALEDOWN_MASK    (3u << 4)       /* :222-223 */
#define  GCTL_SOFITPSYNC        (1u << 10)      /* :207, 221 */
#define  GCTL_PRTCAPDIR_MASK    (3u << 12)      /* :215, 218 */
#define  GCTL_PRTCAP_DEVICE     (2u << 12)      /* :215, 217 */
#define GSTS                    0xc118u         /* :89 */
#define GSNPSID                 0xc120u         /* :91; 0x5533xxxx DWC_usb3, 0x3331xxxx DWC_usb31 (core.c:804-807) */
#define GUCTL                   0xc12cu         /* :94 */
#define  GUCTL_USBHSTINAUTORETRYEN (1u << 14)   /* :231 */
#define  GUCTL_REFCLKPER_MASK   (0x3ffu << 22)  /* :229-230 */
#define  GUCTL_REFCLKPER(n)     ((n) << 22)
#define GHWPARAMS0              0xc140u         /* :99 */
#define GHWPARAMS1              0xc144u         /* :100 */
#define GHWPARAMS3              0xc14cu         /* :102 */
#define GDBGEPINFO0             0xc178u         /* mainline core.h :178; per-endpoint debug state, read raw */
#define GDBGEPINFO1             0xc17cu         /* :17c */
#define GHWPARAMS7              0xc15cu         /* mainline core.h:113; the two FIFO RAMs' depths, 16 bits each */
#define  GHWPARAMS7_RAM1_DEPTH(x) ((x) & 0xffffu)
#define  GHWPARAMS7_RAM2_DEPTH(x) (((x) >> 16) & 0xffffu)
#define GDBGFIFOSPACE           0xc160u         /* mainline core.h:114; pick a queue by number and type, read its free space */
#define  GDBGFIFOSPACE_NUM(n)   ((n) & 0x1fu)
#define  GDBGFIFOSPACE_TYPE_TX  (0u << 5)       /* mainline core.h:198-204: TXFIFO 0, RXFIFO 1, then the queues */
#define  GDBGFIFOSPACE_TYPE_RX  (1u << 5)
#define  GDBGFIFOSPACE_SPACE(x) (((x) >> 16) & 0xffffu)
#define GTXFIFOSIZ(n)           (0xc300u + ((n) * 0x04u))   /* mainline core.h:137; two TX FIFOs per register */
#define  GTXFIFOSIZ_TXFSTADDR(x) ((x) & 0xffffu)
#define  GTXFIFOSIZ_TXFDEP(x)   (((x) >> 16) & 0xffffu)
#define GRXFIFOSIZ(n)           (0xc380u + ((n) * 0x04u))   /* mainline core.h:138; the RX FIFOs' sizes */
#define  GRXFIFOSIZ_RXFDEP(x)   ((x) & 0xffffu)
#define GUSB2PHYCFG             0xc200u         /* :118, port 0 */
#define  GUSB2_PHYSOFTRST       (1u << 31)      /* :235 */
#define  GUSB2_U2_FREECLK_EXISTS (1u << 30)     /* :236 */
#define  GUSB2_SUSPHY           (1u << 6)       /* :237 */
#define  GUSB2_ENBLSLPM         (1u << 8)       /* :239 */
#define GUSB3PIPECTL            0xc2c0u         /* :123, port 0 */
#define GEVNTADRLO              0xc400u         /* :128, buffer 0 */
#define GEVNTADRHI              0xc404u         /* :129 */
#define GEVNTSIZ                0xc408u         /* :130 */
#define  GEVNTSIZ_INTMASK       (1u << 31)      /* :281 */
#define GEVNTCOUNT              0xc40cu         /* :131 */
#define  GEVNTCOUNT_MASK        0xfffcu         /* :68 */
#define GFLADJ                  0xc630u         /* this and its fields: mainline core.h:155, 413-418 */
#define  GFLADJ_30MHZ_MASK      0x3fu
#define  GFLADJ_30MHZ_SDBND_SEL (1u << 7)
#define  GFLADJ_REFCLK_FLADJ_MASK (0x3fffu << 8)
#define  GFLADJ_REFCLK_LPM_SEL  (1u << 23)
#define  GFLADJ_240MHZDECR_MASK (0xffu << 24)   /* [30:24] the half, bit 31 the odd one ("PLS1") */
#define DCFG                    0xc700u         /* :137 */
#define  DCFG_SPEED_MASK        7u              /* :345 */
#define  DCFG_HIGHSPEED         0u              /* :348 */
#define  DCFG_FULLSPEED         1u              /* :349 */
#define  DCFG_DEVADDR_MASK      (0x7fu << 3)    /* :342-343 */
#define  DCFG_DEVADDR(a)        ((uint32_t)(a) << 3)
#define  DCFG_LPM_CAP           (1u << 22)      /* :356 */
#define DCTL                    0xc704u         /* :138 */
#define  DCTL_RUN_STOP          (1u << 31)      /* :359 */
#define  DCTL_CSFTRST           (1u << 30)      /* :360 */
#define  DCTL_KEEP_CONNECT      (1u << 19)      /* :381 */
#define  DCTL_U1U2_MASK         (0xfu << 9)     /* :386-389: INITU2ENA, ACCEPTU2ENA, INITU1ENA, ACCEPTU1ENA */
#define DEVTEN                  0xc708u         /* :139 */
#define  DEVTEN_DISCONNEVTEN    (1u << 0)       /* :416 */
#define  DEVTEN_USBRSTEN        (1u << 1)       /* :415 */
#define  DEVTEN_CONNECTDONEEN   (1u << 2)       /* :414 */
#define  DEVTEN_ULSTCNGEN       (1u << 3)       /* :413 */
#define DSTS                    0xc70cu         /* :140 */
#define  DSTS_CONNECTSPD        7u              /* :439; 0 high, 1 full (and 3), 4 super (:442-444) */
#define  DSTS_USBLNKST(v)       (((v) >> 18) & 0xfu)   /* :431-432 */
#define  DSTS_DEVCTRLHLT        (1u << 22)      /* :429 */
#define DALEPENA                0xc720u         /* :143; bit n: physical endpoint n (:498) */
#define DEP_BASE(n)             (0xc800u + (n) * 0x10u)        /* :145 */
#define  DEPCMDPAR2             0x00u           /* :146 */
#define  DEPCMDPAR1             0x04u           /* :147 */
#define  DEPCMDPAR0             0x08u           /* :148 */
#define  DEPCMD                 0x0cu           /* :149 */
#define  DEPCMD_PARAM(x)        ((uint32_t)(x) << 16)  /* :475-476 */
#define  DEPCMD_RSC_IDX(x)      (((x) >> 16) & 0x7fu)  /* :477 */
#define  DEPCMD_STATUS(x)       (((x) >> 12) & 0xfu)   /* :478 */
#define  DEPCMD_HIPRI_FORCERM   (1u << 11)      /* :479 */
#define  DEPCMD_CMDACT          (1u << 10)      /* :481 */
#define  CMD_SETEPCONFIG        0x01u           /* :495 */
#define  CMD_SETTRANSFRESOURCE  0x02u           /* :494 */
#define  CMD_GETEPSTATE         0x03u           /* mainline core.h: DWC3_DEPCMD_GETEPSTATE; msc6: the endpoint's hardware state, answers in DEPCMD */
#define  CMD_SETSTALL           0x04u           /* :489 */
#define  CMD_CLEARSTALL         0x05u           /* :488 */
#define  CMD_STARTTRANSFER      0x06u           /* :487 */
#define  CMD_ENDTRANSFER        0x08u           /* :485 */
#define  CMD_DEPSTARTCFG        0x09u           /* :484 */
/* DEPCFG's parameters (gadget.h) */
#define DEPCFG_EP_TYPE(t)       (((t) & 3u) << 1)              /* gadget.h:44 */
#define DEPCFG_MPS(n)           (((n) & 0x7ffu) << 3)          /* gadget.h:45 */
#define DEPCFG_FIFO_NUMBER(n)   (((n) & 0x1fu) << 17)          /* gadget.h:46 */
#define DEPCFG_ACTION_INIT      (0u << 30)                     /* gadget.h:52 */
#define DEPCFG_ACTION_MODIFY    (2u << 30)                     /* gadget.h:54 */
#define DEPCFG_XFER_COMPLETE_EN (1u << 8)                      /* gadget.h:32 */
#define DEPCFG_XFER_IN_PROGRESS_EN (1u << 9)                   /* gadget.h:33 */
#define DEPCFG_XFER_NOT_READY_EN (1u << 10)                    /* gadget.h:34 */
#define DEPCFG_BINTERVAL_M1(n)  (((n) & 0xffu) << 16)          /* gadget.h:37 */
#define DEPCFG_EP_NUMBER(n)     (((n) & 0x1fu) << 25)          /* gadget.h:39 */
#define DEPXFERCFG_NUM_XFER_RES(n) ((n) & 0xffffu)             /* gadget.h:57 */
/* the TRB (core.h:676-710) */
#define TRB_SIZE_MASK           0x00ffffffu     /* :682 */
#define TRB_SIZE_TRBSTS(s)      (((s) >> 28) & 0xfu)   /* :685; SETUP_PENDING 2 (:689) */
#define TRB_CTRL_HWO            (1u << 0)       /* :693 */
#define TRB_CTRL_LST            (1u << 1)       /* :694 */
#define TRB_CTRL_ISP_IMI        (1u << 10)      /* :698 */
#define TRB_CTRL_IOC            (1u << 11)      /* :699 */
#define TRBCTL_NORMAL           (1u << 4)       /* :697, 703-707 */
#define TRBCTL_CONTROL_SETUP    (2u << 4)
#define TRBCTL_CONTROL_STATUS2  (3u << 4)
#define TRBCTL_CONTROL_STATUS3  (4u << 4)
#define TRBCTL_CONTROL_DATA     (5u << 4)
#define TRBSTS_SETUP_PENDING    2u
/* events (core.h:52-66, 1095-1205): bit 0 clear, an endpoint's: [5:1] the endpoint, [9:6] the event, [15:12] status */
#define DEPEVT_XFERCOMPLETE     1u              /* :1103 */
#define DEPEVT_XFERNOTREADY     3u              /* :1105 */
#define DEPEVT_STATUS_CONTROL_DATA   1u         /* :1150 */
#define DEPEVT_STATUS_CONTROL_STATUS 2u         /* :1151 */
#define DEVT_DISCONNECT         0u              /* :56-59 */
#define DEVT_RESET              1u
#define DEVT_CONNECT_DONE       2u
#define DEVT_LINK_STATUS_CHANGE 3u

#endif /* _HAKIOS_DWC3_REGS_H_ */

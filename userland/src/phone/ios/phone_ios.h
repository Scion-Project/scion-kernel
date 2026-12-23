/* SPDX-License-Identifier: MIT-0 */
/* phone_ios.h: the names scion-phoned, its library in iOS's programs and the audio side share */
#ifndef SCION_PHONE_IOS_H
#define SCION_PHONE_IOS_H

#ifndef PHONE_SOCKET                                            /* (a test on a Mac has its own) */
#define PHONE_SOCKET            "/var/run/scion-phoned.sock"
#endif

#ifndef PHONE_BLASTDOOR                                         /* reads every text for Messages; this root has it switched off */
#define PHONE_BLASTDOOR         "/System/Library/PrivateFrameworks/MessagesBlastDoorSupport.framework/XPCServices/MessagesBlastDoorService.xpc"
#endif

/* notify(3) names whose state says how things are: read with notify_get_state(), posted at each change */
#define PHONE_NOTE_CALLS        "org.scion.phone.calls"         /* the bits below; 0: no call that needs sound */
#define PHONE_NOTE_TALKS        1u                              /* a call is up: speech both ways */
#define PHONE_NOTE_RINGS_THERE  2u                              /* it rings at the other end: the network's tones come as speech */
#define PHONE_NOTE_SPEAKER      "org.scion.phone.speaker"       /* 1: the loudspeaker, 0: the receiver, as picked on the call's screen */

#endif /* SCION_PHONE_IOS_H */

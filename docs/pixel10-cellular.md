# The Pixel 10's calls, texts and mobile data: the way into iOS

The Pixel 10 (`frankel`) has a Samsung S5400 modem that speaks **SIT**, Samsung's own messages. The kernel's driver starts it and
carries its channels (docs/pixel10-modem.md, with that driver). This page is about what is above it: who holds the conversation
with the modem, and how iOS gets its calls, texts, signal bars and data. **None of it has been run on a Pixel 10, and nothing here
has spoken to a real modem or network.** What is tested is tested on a computer, against a made-up modem.

**Emergency calls and emergency texts do not work.** The phone says so in a window as soon as its radio is on, and again when
somebody tries. See below; it is the first thing to settle before anybody relies on this phone.

**A text that comes cannot be read in Messages yet.** It is kept, and a window says that it is there. See [Texts](#texts).

## The decision: the small route first

| | The small route | The full route |
|---|---|---|
| What | A daemon of ours, `scion-phoned`, talks to the modem. A library in `callservicesd` offers iOS a source of calls, one in `imagent` hands over texts | Apple's CommCenter runs, and a translator makes its modem protocol (QMI) out of SIT |
| Size | One protocol client, one daemon, two libraries | An answer CommCenter believes to every QMI message it needs, over kernel services made up in place of Apple's, before the first bar shows |
| What has worked elsewhere | Published for iOS 27 on another phone (ios-hyper: a call provider in `callservicesd`, texts in `imagent`), working by its authors' word | On a Pixel 5 with iOS 16, by its authors' word, where the modem **is** a QMI one. On iOS 27 not shown, over SIT nobody has published it |
| What it does not give | Settings > Mobile Service, the SIM's own menus, visual voice mail, iMessage and FaceTime on the number, carrier bundles | - |
| If it fails | A call or a text fails and says so. The rest of iOS is as it was | CommCenter is part of the start of iOS: when it restarts, SpringBoard's phone services restart with it |
| What it needs from Apple's protected parts | Nothing | It asks for activation and baseband identity. Those are out of bounds here |

So: a protocol client as a plain library first, then the small route on top of it, the full route later if somebody wants the
Settings pages. Nothing is lost by the order: the translator would need the same SIT client below it, and the client knows nothing
of iOS. Signal bars and data do not wait for either: they already have a path (below).

## The parts

```
callservicesd   imagent          SpringBoard        configd
  calls lib      texts lib        scion-bars        scion-celld
      \            /                   \               /
     /var/run/scion-phoned.sock      kern.hakios.cp.info, cp.addr
              |                             |
        scion-phoned                        |
    phone.h: one shape for every modem      |
      |                \                    |
  SIT client      (S9: Samsung IPC, later)  |
      |                                     |
  /dev/scion-modem ------------------ the kernel's modem driver, pdp_ip0
```

| File | What | State |
|---|---|---|
| [`userland/src/phone/phone.h`](../userland/src/phone/phone.h) | what iOS's side needs of any modem: SIM, network, calls, texts, data. No protocol in it. The Galaxy S9's modem (Samsung IPC) can be a second back end behind it | written |
| `userland/src/phone/sit_wire.h` | SIT, byte for byte | written, host test |
| `userland/src/phone/sit_client.c`, `sit_start.c`, `sit_calls.c`, `sit_heard.c` | the conversation: start, PIN, network, data, calls, texts | written, host test |
| `userland/src/phone/sms_pdu.c` | a text between the air and UTF-8, long ones in parts | written, host test |
| `tools/phone/`, `tools/phone-test.sh` | the made-up modem and the tests | written |
| `userland/src/phone/phone_service.c`, `phone_texts.c`, `phone_store.c`, `phone_loop.c` | the daemon: who may ask for what, texts kept until they are taken, the PIN, its socket | written, host test |
| `userland/src/phone/ios/phoned.c`, `phone_ask.c` | what of the daemon is iOS's own: the files, who is at the other end, the windows for the user | compiles with Apple's SDK; **never run** |
| `userland/src/phone/ios/calls_provider.m`, `texts.m`, `calls_screen.m` (`/usr/lib/ph.dylib`) | iOS's side of the calls, the texts and the loudspeaker button | compiles; calls and texts tested on a Mac against stand-ins for iOS's classes. The button is not tested |
| `tools/ios27/phone/`, `tools/ios27/fullroot/steps.d/93-phone.sh` | building and installing them, off by default | the installing tried on a made-up root |
| `/dev/scion-modem` | the kernel's side, with `s5400_user=1` (`drivers/modem/sipc/hakios.cell_dev.c`, in the pull request on top of the modem driver's) | written; compiles; host test with the whole driver. What this client asks is what the kernel lets through: 32 kinds, compared by running this client's test through the kernel's list |

The client has no clock, no thread and no file: it is given each message, the time and what the user wants, and says what to send.
That is why it can be tested without a phone.

## The start

One question after the other, each after the answer to the one before:

1. the modem says it is ready; the card is read; if it wants its **PIN**, nothing goes on until the user has typed it;
2. the first attach's access point, the default data profile, 5G off (unless it is wanted);
3. the radio on, and wait for the network;
4. data allowed, then **3 seconds of quiet**: the network is left and found again, and a data context asked for in between was refused
   (cause 36) on another Pixel;
5. the internet context (1);
6. the modem's own IMS software started, its context (2), its settings, the context told to it. It registers, and calls and texts
   over LTE are there.

What fails is tried again after 10, 20, 40... seconds, five times, and then when the network changes. What comes after it is done
all the same: no data does not mean no calls.

**What is never repeated by itself: a PIN, a call, a text.** If the answer is lost, the user is told that it is not known whether it
happened. A wrong PIN costs one of three tries; a text sent twice costs money.

**Only 32 questions can be asked at all** (`sit_may_ask()`). The modem also takes orders that change its memory, its identity, what card it
accepts, or start it over. None of them has a name in these files. The modem's identity (IMEI and the like) is not even asked for.
The kernel's device is to have a list of its own.

## Calls

- **A call that cannot be ended is the worst that can happen here: it hears.** If the end of a call was asked for and the modem says
  nothing, it is asked for again after 12 s; if that does nothing either, the radio goes off.
- A call the modem has and nobody here knows (from before the daemon started, or one whose dialling was given up) is ended.
- A second call that comes in shows as waiting and can only be refused: the answer message does not say *which* call it means.
  Once it is the only one it can be answered.
- Muting ends with the call it was for.
- `*21*...#` and the like are orders to the network that change what the subscriber pays for or where his calls go. They are not dialled.
- A circuit call's tones (DTMF) are not possible: how they are asked for was not found.

## Emergency calls

An emergency call is not an ordinary call with a short number: it has its own category, may use another network than the SIM's, and
its own IMS registration. None of that could be tried here, because a test would be a real call. So:

- **No number of up to three digits is dialled**, in any country: 112, 911, 999 and the like, but also 100, 113, 144, 190. Nor are the longer
  ones that Google's libphonenumber has for a country: 1022, 1122, 1220, 1298, 1444, 1669, 1730, 2611, 9999, 10111, 10177, 90000. The attempt
  ends at once, not after a silence, and the daemon shows a window: **"Emergency calls and emergency texts do not work on this phone
  yet. Use another phone."** A text to such a number is not sent either, with the same window.
- The same window comes **before anybody needs it**: once after each start of the daemon, as soon as the radio is on. If it cannot be
  shown yet, it is tried again until it can.
- The library in `callservicesd` tells iOS that this source of calls has no emergency calls. With no service, a locked SIM or no SIM iOS's
  lock screen still offers "Emergency", and it leads nowhere.
- What else has a short number cannot be called then: directory enquiries, many a voice mail. A number too many is the smaller mistake.
- **Not known here, and dialled as ordinary calls, which may or may not arrive**: Gabon's 13xx, the six-digit numbers of police stations in
  Eritrea, Micronesia and Niger, and whatever the network or the SIM names beyond this.
- **Only `scion-phoned` looks at the number.** The kernel's `/dev/scion-modem` refuses a call *marked* as an emergency call, but not one to
  such a number; root alone can open it.

Making them work is a decision of its own for the project's owner: first with a network operator's test equipment, never against the live
service.

## Texts

What comes is written to the phone's storage **before** the network is told that this phone has it. If it cannot be written, or came
cut short, the network is told so and sends it again later. iMessage's process gets it from there, whenever it runs.
Each text has a number of its own, never given twice, also after a new start: Messages goes on while the daemon starts anew, and tells by the
number what it has already. A long text whose parts do not all come within twelve hours is shown with "(...)" where one is missing. 64
parts can wait; then the oldest unfinished text is shown as it is, and the network keeps the new one until there is room. If the folder
cannot be used, no text is taken and the network keeps them all. A text the user sends is shown as "Not Delivered" also when it is not known whether it went.

**Messages does not show them yet on this root.** A window says so when a text has waited three minutes, and so does
`scion-phoned state`. `imagent` has every text read by `MessagesBlastDoorService`, and
`tools/ios27/fullroot/steps.d/50-xpc-disable.sh` switches that off because it crashed in a loop. Handed over without it a text would be lost, so the
library takes none while it is off: they stay in the daemon's folder. The reason for the crash has to go first. Another port tells
that service that it is sandboxed when it is not; that weakens what protects Messages from a harmful text, and is not done here.
Messages for programs (MMS notifications, visual voice mail, the SIM's own) are not shown as texts; **MMS does not work**.

## Signal bars and data

`scion-bars` and `scion-celld` (docs/ios27/MODEM-IOS.md) read `kern.hakios.cp.info` and `cp.addr`, and the kernel has `pdp_ip0`. They
stay as they are: while the daemon talks, the kernel's driver only listens, and what it hears about the network and the data context
keeps those lines and the interface right. IPv4 only, until `pdp_ip0` can do more. So data on the Pixel 10 depends on the kernel's
driver, and on nothing that is not written for the S9 already.

## The sound of a call

The main processor never touches it: the modem puts speech into a 12 KB window in the audio processor's (AoC's) memory, and that does the
rest, echo cancelling included. What the audio driver has to do, for whoever writes it:

| When | What | Note |
|---|---|---|
| the modem's driver starts the link | open the window: one inbound translation on the modem's PCIe port, `0x1700C000` to `0x0900C000`, 0x3000 bytes, not through the IOMMU | the modem driver's. Without it calls are silent |
| a call becomes active (or rings there: the network's own tones come as speech) | 1. DSP mode Telephony: 277, value 2; 2. microphone start: 324 (microphone, echo reference) **before** the next; 3. connect source 8 to sink 0: 202 (8, 0, 1); 4. "call on" to the modem's driver: awake, the link never down; 5. speech start: 256 | the output channel, but for 324, which is the input channel's |
| the last call ends | 257; "call off"; 202 (8, sink, 0); 211; DSP mode back | also when the modem goes away in a call |
| receiver or speaker chosen | sink 0 is both. The earpiece is the left amplifier alone, the speakerphone both | amplifiers: gain 7 in a call; begin far below the stock level 817, there is no protection without the amplifiers' own program |
| Bluetooth, USB | sinks 2 and 3: the old one off, the new one on, 256 not again; a new microphone: 211, then 324 | later |
| level | 209: block 19, component 30, key 16 (dB) down; component 0 up | without the vendor's tuning files, which are not shipped here |
| mute | the modem's: SIT `0x0a00`. The SIT client does it | not in the audio processor as well |
| the modem says `0x0a02` | it wants a ringing tone made on this side, or stopped | not passed on yet |

How the audio side learns of it, both with `notify(3)` (names and bits: `userland/src/phone/ios/phone_ios.h`):

- `org.scion.phone.calls`: its state has bit 0 while a call is up and bit 1 while one rings at the other end; 0 when the last one has ended or
  the modem went away.
- `org.scion.phone.speaker`: 1 for the loudspeaker, 0 for the receiver, as picked on the call's screen. It goes back to 0 after each call.

## Switches

Three, and all are off: `ENABLE_PHONE=1` for the root's build (then `make-boot-image.sh` puts the library into the boot line), the file
`/private/var/local/scion-phone.conf` on the phone, and the kernel's `s5400=8 s5400_power=1 s5400_user=1` (with `s5400_radio=1` for the radio). An example of the file is put beside it. The radio, calls,
IMS, data abroad and 5G are each a line of their own there. The access point's name has to be given: there is no list of operators
yet. On a phone, as root: `scion-phoned state`, `scion-phoned pin`, `scion-phoned radio off`.

Only `callservicesd` can ask the daemon for calls and only `imagent` for texts, by the file each program was started from; root has the
tool. The daemon's log has no numbers, texts or PINs.

## How sure each fact is

| Fact | From | How sure |
|---|---|---|
| The message's head, the numbers and layouts of groups 00 to 0a | the phone's own `libsitril.so`, by a separate reader; who wrote this did not open it | read, not seen on the wire |
| Group 0d (IMS), the 983-byte data context, the attach, the order of the start | omamobile-modem-sit (MIT), where they worked on a Pixel 7 Pro and a Pixel 9a | seen on those modems; the Pixel 10's is newer |
| How a text is acknowledged (`0x0102`, `0x0d1d`) | **the two sources disagree**: the reader has the cause at +16 and the reference at +17 as 32 bits, omamobile the reference at +16. This follows the reader | only the phone can say. A wrong one shows as every text coming again and again |
| How the sound gets to the ear | Google's published kernel source (GPL-2.0, read for facts), and the phone's own files by a separate reader | read |

## What only a phone and a real SIM can answer

- Does the Pixel 10's modem take the same lengths and forms? A longer message is read as a newer form of the same.
- Is an IMS call in the modem's list of calls (`0x0000`)? If not, "is it still there?" cannot be asked for one.
- Does the network's IMS take the name this phone gives for itself, and register at all?
- Do calls to numbers without a country code go through over IMS? The other project only used international ones.
- Is `0x4602`, which asks for the operator's settings on newer modems, something the modem waits for? It is not answered.
- Is a delivery report's number at byte 12 of the answer to a sent text?
- Do CallKit's and `imagent`'s classes take what the library gives them? Another port says that they did on the same iOS; the Phone app
  and Messages may still want to hear from CommCenter first that there is a SIM.
- `imagent` says that it is done with a text through a block. Is the text on its storage then, or was it only tried? If only tried, a text can
  be lost there, because the daemon forgets it at that word.
- Are the windows (no emergency calls, texts that wait, the PIN) shown at all, also over the lock screen? For the PIN `scion-phoned pin` is
  the way if not; **for the emergency calls there is no other way, so nobody may use this as his only phone before that was seen.**
- The modem restarts by itself after some requests of its on another channel stay unanswered: how long does it wait?

## Not done

The full route; MMS; more than one SIM; USSD; call forwarding; Wi-Fi calling; two calls held and joined; circuit calls' tones; a list of
operators' access points; the S9 behind `phone.h`.

## Tests

`tools/phone-test.sh`: the client against a modem that answers as the sources say, is strict about every question's length and
content, and loses, delays, shortens, refuses and lies about its answers, one question after the other; that starts over in a call; and that
says 300 runs' worth of damaged messages. No question may be asked that is not on the list, nothing dialled, sent or tried twice, nothing
of a number, a text or a PIN in a log line. Texts: by hand from the standard, every character there and back, every day of a
century. The daemon: between made-up programs and a made-up modem, its texts in real files, its loop over real sockets. Then with one mistake at a time put into the code: each has to be caught. `tools/phone-ios-test.sh` is for a Mac and not in the pull requests' checks.

## Sources

omamobile-modem-sit (github.com/omamobile/omamobile, MIT, Copyright (c) 2026 Derek Ross): layouts and the order of the start. Google's published kernel for the
Pixel 10 (GPL-2.0), for facts. ios-hyper (APSL-2.0): the ways into `callservicesd`, the call's screen and `imagent`. 3GPP TS 23.040, 23.038, 22.101. libphonenumber's `ShortNumberMetadata.xml` (Apache-2.0), for facts: countries' emergency numbers. [`NOTICE`](../NOTICE) has the credits.

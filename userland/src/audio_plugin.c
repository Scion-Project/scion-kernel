/*
 * HakiosAudio.driver: the output device of Darwin on this machine.
 *
 * Audio devices reach the audio server's hardware layer (the "HAL" of CoreAudio, inside
 * mediaserverd) in two ways: kernel drivers through IOAudio2 -- that is how an iPhone's own
 * speaker, codec and microphones arrive, and none of it exists here -- and plug-ins in
 * /System/Library/Audio/Plug-Ins/HAL, which is how Bluetooth, AirPlay, CarPlay and USB audio
 * arrive. This is such a plug-in. Its interface is the one macOS documents for user-space
 * audio drivers (AudioServerPlugIn: a CFPlugIn with one COM-style table of functions; the HAL
 * asks for objects and their properties, then runs the I/O); the Darwin SDK has no header for it,
 * so what is needed of it is declared below.
 *
 * Above the HAL sits the virtual audio device (/Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin),
 * through which everything in Darwin is routed. It knows an iPhone's own devices by their names
 * (their UIDs) and makes a port of each: "Speaker" becomes the speaker port, the route an iPhone
 * with nothing plugged in plays through, with a volume, the volume display and the place in
 * Control Center that go with it. So this presents four devices under those names:
 *
 *   "Speaker"   a stereo output whose samples are written to /dev/hakios-audio, where the
 *               kernel takes them to whatever can play them (see sys/hakios.audio.h), and a
 *               stereo input that is always silent (on an iPhone: what the amplifiers measure)
 *   "Hawking"   one silent input and nothing else. The virtual audio device will not build the
 *               speaker route without a second virtual device of its own (its type 'vhaw', a
 *               mandatory companion of the default one in the iPhone X's routing tables) whose
 *               only port is this input; without it everything stays on the null port.
 *   "Actuator"  one output of one channel: the iPhone's Taptic Engine, on which Darwin plays its
 *               haptics as waveforms (through the chain 'd22_actuator_general'); its samples go to
 *               the kernel's motor driver, /dev/hakios-haptic (see actuator_write())
 *   "Codec"     one input of one channel: on an iPhone, the audio codec that the built-in
 *               microphones are on, of which the virtual audio device makes the built-in microphone
 *               port; its samples come from the kernel, /dev/hakios-mic (the phone's main
 *               microphone, boot-arg mic=4), which listens only while this input runs (see codec_read());
 *               and, only where the kernel knows a headphone jack, a stereo output: the headphones
 *
 * The headphone jack (only where the kernel says where the sound goes: ioctl HAKIOS_AUDIO_GET_ROUTE, the
 * Galaxy S9 with boot-arg cs47l93_hp=1, off by default): the virtual audio device makes its wired headphones
 * port of the "Codec" device when that device has kAudioDevicePropertyJackIsConnected in its output scope
 * (docs/ios27/AUDIO-ROUTES.md). So there the codec gets an output, and that property, whose change is told
 * to the HAL (PropertiesChanged) when the kernel's answer changes; see route_watch(). Its input scope has no
 * jack property: that would make a wired microphone port, and there is no headset microphone yet. The kernel
 * itself sends what is written to the headphones while they have the sound; which of the two outputs' samples
 * it is given is hakios_audio_route.h's (codec_write(), do_io_operation()).
 *
 * The earpiece (boot-arg audio_receiver=1, read here from kern.bootargs; off by default): the codec has its output
 * and a mute on output element 3, of which the virtual audio device makes its receiver port, and which it unmutes when
 * it routes there; what is then played to the codec goes to the top amplifier alone, at the level it already has
 * (hakios_audio_route.h, route_receiver_mix()).
 *
 * CoreAudio's own null device ("Null_Device", described in the framework's Info.plist, playing
 * into nowhere) stays as it is: it is the only device the virtual audio device takes while it
 * starts, and ours are taken a moment later, when it says it allows all devices.
 *
 * What is played through the speaker port passes the iPhone X's chain of effects for its own
 * speakers first ('d22_speaker_general', from /Library/Audio/Tunings/D22: equalisers,
 * compressors, speaker protection), at the volume Darwin has set.
 *
 * The device has no clock but the system's: it claims to play exactly HAKIOS_AUDIO_RATE frames
 * a second of mach_absolute_time(), and the HAL's I/O thread paces itself by that.
 *
 * The speaker's output has a volume control, as the iPhone's own speaker has: what is set on it
 * goes to the kernel (ioctl HAKIOS_AUDIO_SET_VOLUME), which sets the amplifiers' level by it -- on
 * the phone, so far under the loudest it allows. Its scale is 48 dB in a straight line of
 * decibels, 3 dB for each of Darwin's sixteen steps; 0 is silence. What Darwin does with it (the phone,
 * 15 October): the virtual audio device sets it once, to its top (0 dB), when it takes the
 * device, and leaves it there -- its routing tables keep the iPhone X's speaker in software volume
 * mode, so the volume buttons and Control Center scale the samples themselves, and at 0 what is
 * written is silence (on which the kernel keeps the amplifiers off).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreFoundation/CFPlugInCOM.h>
#include <CoreAudioTypes/CoreAudioTypes.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sys/ioctl.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/sysctl.h>
#include "hakios.audio.h"
#include "hakios_audio_level.h"      /* the level meter: a test switch, off by default */
#include "hakios_audio_sink.h"       /* the node opened again when the first open failed (#402) */
#include "hakios_audio_route.h"      /* the headphones: the jack shown, whose samples the kernel gets */
#include "hakios_mic_select.h"       /* the microphones the kernel has for iOS, and the one it takes */

/* ---- the AudioServerPlugIn interface (macOS: CoreAudio/AudioServerPlugIn.h, AudioHardwareBase.h) ---- */

typedef UInt32 AudioObjectID;
typedef struct {
	UInt32 mSelector, mScope, mElement;
} AudioObjectPropertyAddress;
typedef struct {
	AudioStreamBasicDescription mFormat;
	AudioValueRange mSampleRateRange;
} AudioStreamRangedDescription;
typedef struct {
	UInt32 mClientID;
	pid_t mProcessID;
	Boolean mIsNativeEndian;
	CFStringRef mBundleID;
} AudioServerPlugInClientInfo;
typedef struct {
	UInt64 mIOCycleCounter;
	UInt32 mNominalIOBufferFrameSize;
	AudioTimeStamp mCurrentTime, mInputTime, mOutputTime;
	Float64 mMasterHostTicksPerFrame, mDeviceHostTicksPerFrame;
} AudioServerPlugInIOCycleInfo;

typedef struct AudioServerPlugInHostInterface AudioServerPlugInHostInterface;
typedef const AudioServerPlugInHostInterface *AudioServerPlugInHostRef;
struct AudioServerPlugInHostInterface {
	OSStatus (*PropertiesChanged)(AudioServerPlugInHostRef, AudioObjectID, UInt32, const AudioObjectPropertyAddress *);
	OSStatus (*CopyFromStorage)(AudioServerPlugInHostRef, CFStringRef, CFPropertyListRef *);
	OSStatus (*WriteToStorage)(AudioServerPlugInHostRef, CFStringRef, CFPropertyListRef);
	OSStatus (*DeleteFromStorage)(AudioServerPlugInHostRef, CFStringRef);
	OSStatus (*RequestDeviceConfigurationChange)(AudioServerPlugInHostRef, AudioObjectID, UInt64, void *);
};

typedef struct AudioServerPlugInDriverInterface AudioServerPlugInDriverInterface;
typedef AudioServerPlugInDriverInterface **AudioServerPlugInDriverRef;
struct AudioServerPlugInDriverInterface {
	void *_reserved;
	HRESULT (*QueryInterface)(void *, REFIID, LPVOID *);
	ULONG (*AddRef)(void *);
	ULONG (*Release)(void *);
	OSStatus (*Initialize)(AudioServerPlugInDriverRef, AudioServerPlugInHostRef);
	OSStatus (*CreateDevice)(AudioServerPlugInDriverRef, CFDictionaryRef, const AudioServerPlugInClientInfo *, AudioObjectID *);
	OSStatus (*DestroyDevice)(AudioServerPlugInDriverRef, AudioObjectID);
	OSStatus (*AddDeviceClient)(AudioServerPlugInDriverRef, AudioObjectID, const AudioServerPlugInClientInfo *);
	OSStatus (*RemoveDeviceClient)(AudioServerPlugInDriverRef, AudioObjectID, const AudioServerPlugInClientInfo *);
	OSStatus (*PerformDeviceConfigurationChange)(AudioServerPlugInDriverRef, AudioObjectID, UInt64, void *);
	OSStatus (*AbortDeviceConfigurationChange)(AudioServerPlugInDriverRef, AudioObjectID, UInt64, void *);
	Boolean (*HasProperty)(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *);
	OSStatus (*IsPropertySettable)(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, Boolean *);
	OSStatus (*GetPropertyDataSize)(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, UInt32,
	    const void *, UInt32 *);
	OSStatus (*GetPropertyData)(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, UInt32,
	    const void *, UInt32, UInt32 *, void *);
	OSStatus (*SetPropertyData)(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, UInt32,
	    const void *, UInt32, const void *);
	OSStatus (*StartIO)(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
	OSStatus (*StopIO)(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
	OSStatus (*GetZeroTimeStamp)(AudioServerPlugInDriverRef, AudioObjectID, UInt32, Float64 *, UInt64 *, UInt64 *);
	OSStatus (*WillDoIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, Boolean *, Boolean *);
	OSStatus (*BeginIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32,
	    const AudioServerPlugInIOCycleInfo *);
	OSStatus (*DoIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, AudioObjectID, UInt32, UInt32, UInt32,
	    const AudioServerPlugInIOCycleInfo *, void *, void *);
	OSStatus (*EndIOOperation)(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32,
	    const AudioServerPlugInIOCycleInfo *);
};

#define kAudioServerPlugInTypeUUID CFUUIDGetConstantUUIDWithBytes(NULL, 0x44, 0x3A, 0xBA, 0xB8, 0xE7, 0xB3, 0x49, 0x1A, \
	    0xB9, 0x85, 0xBE, 0xB9, 0x18, 0x70, 0x30, 0xDB)
#define kAudioServerPlugInDriverInterfaceUUID CFUUIDGetConstantUUIDWithBytes(NULL, 0xEE, 0xA5, 0x77, 0x3D, 0xCC, 0x43, \
	    0x49, 0xF1, 0x8E, 0x00, 0x8F, 0x96, 0xE7, 0xD2, 0x3B, 0x17)

enum {
	kAudioHardwareUnknownPropertyError = 'who?', kAudioHardwareBadPropertySizeError = '!siz',
	kAudioHardwareIllegalOperationError = 'nope', kAudioHardwareBadObjectError = '!obj',
	kAudioHardwareUnsupportedOperationError = 'unop', kAudioDeviceUnsupportedFormatError = '!dat',

	kAudioObjectPropertyScopeGlobal = 'glob', kAudioObjectPropertyScopeInput = 'inpt', kAudioObjectPropertyScopeOutput = 'outp',

	kAudioObjectClassID = 'aobj', kAudioPlugInClassID = 'aplg', kAudioDeviceClassID = 'adev', kAudioStreamClassID = 'astr',

	kAudioObjectPropertyBaseClass = 'bcls', kAudioObjectPropertyClass = 'clas', kAudioObjectPropertyOwner = 'stdv',
	kAudioObjectPropertyName = 'lnam', kAudioObjectPropertyManufacturer = 'lmak', kAudioObjectPropertyOwnedObjects = 'ownd',

	kAudioPlugInPropertyBoxList = 'box#', kAudioPlugInPropertyTranslateUIDToBox = 'uidb',
	kAudioPlugInPropertyDeviceList = 'dev#', kAudioPlugInPropertyTranslateUIDToDevice = 'uidd',
	kAudioPlugInPropertyResourceBundle = 'rsrc',

	kAudioDevicePropertyJackIsConnected = 'jack', kAudioDevicePropertyMute = 'mute',
	kAudioDevicePropertyDeviceUID = 'uid ', kAudioDevicePropertyModelUID = 'muid', kAudioDevicePropertyTransportType = 'tran',
	kAudioDevicePropertyRelatedDevices = 'akin', kAudioDevicePropertyClockDomain = 'clkd',
	kAudioDevicePropertyDeviceIsAlive = 'livn', kAudioDevicePropertyDeviceIsRunning = 'goin',
	kAudioDevicePropertyDeviceCanBeDefaultDevice = 'dflt', kAudioDevicePropertyDeviceCanBeDefaultSystemDevice = 'sflt',
	kAudioDevicePropertyLatency = 'ltnc', kAudioDevicePropertyStreams = 'stm#', kAudioObjectPropertyControlList = 'ctrl',
	kAudioDevicePropertySafetyOffset = 'saft', kAudioDevicePropertyNominalSampleRate = 'nsrt',
	kAudioDevicePropertyAvailableNominalSampleRates = 'nsr#', kAudioDevicePropertyIsHidden = 'hidn',
	kAudioDevicePropertyPreferredChannelsForStereo = 'dch2', kAudioDevicePropertyZeroTimeStampPeriod = 'ring',
	kAudioSelectorControlClassID = 'slct', kAudioDataSourceControlClassID = 'dsrc',
	kAudioSelectorControlPropertyCurrentItem = 'scci', kAudioSelectorControlPropertyAvailableItems = 'scai',
	kAudioSelectorControlPropertyItemName = 'scin', kAudioSelectorControlPropertyItemKind = 'clkk',

	kAudioStreamPropertyIsActive = 'sact', kAudioStreamPropertyDirection = 'sdir', kAudioStreamPropertyTerminalType = 'term',
	kAudioStreamPropertyStartingChannel = 'schn', kAudioStreamPropertyLatency = 'ltnc',
	kAudioStreamPropertyVirtualFormat = 'sfmt', kAudioStreamPropertyAvailableVirtualFormats = 'sfma',
	kAudioStreamPropertyPhysicalFormat = 'pft ', kAudioStreamPropertyAvailablePhysicalFormats = 'pfta',

	kAudioStreamTerminalTypeSpeaker = 'spkr', kAudioStreamTerminalTypeMicrophone = 'micr',
	kAudioStreamTerminalTypeHeadphones = 'hdph',

	kAudioServerPlugInIOOperationReadInput = 'read', kAudioServerPlugInIOOperationWriteMix = 'rite',

	kAudioLevelControlClassID = 'levl', kAudioVolumeControlClassID = 'vlme',
	kAudioControlPropertyScope = 'cscp', kAudioControlPropertyElement = 'celm',
	kAudioLevelControlPropertyScalarValue = 'lcsv', kAudioLevelControlPropertyDecibelValue = 'lcdv',
	kAudioLevelControlPropertyDecibelRange = 'lcdr', kAudioLevelControlPropertyConvertScalarToDecibels = 'lcsd',
	kAudioLevelControlPropertyConvertDecibelsToScalar = 'lcds',
};

/* ---- the devices ---------------------------------------------------------------------------------- */

/*
 * Object numbers are ours to choose. A device's streams follow it: its output (if it has one),
 * then its input.
 */
enum {
	OBJECT_PLUGIN = 1,
	OBJECT_SPEAKER, OBJECT_SPEAKER_OUTPUT, OBJECT_SPEAKER_INPUT,
	OBJECT_HAWKING, OBJECT_HAWKING_INPUT,
	OBJECT_ACTUATOR, OBJECT_ACTUATOR_OUTPUT,
	OBJECT_CODEC, OBJECT_CODEC_INPUT,
	OBJECT_SPEAKER_VOLUME,          /* the speaker output's volume control */
	OBJECT_CODEC_SOURCE,            /* the codec input's data source control: its microphones */
	OBJECT_CODEC_OUTPUT,            /* the codec's output, the headphones: only where the kernel knows a jack */
	OBJECT_LAST = OBJECT_CODEC_OUTPUT
};

#define VOLUME_RANGE_DB         48.0    /* from the loudest the kernel allows down to the quietest step above 0 */

struct device {
	AudioObjectID object;
	CFStringRef uid;                /* the name the virtual audio device knows it by */
	AudioObjectID output, input;    /* its streams; 0 = none */
	UInt32 output_channels, input_channels;
	/* its clock, running while anybody does I/O */
	unsigned running;               /* how many clients have started I/O */
	UInt64 anchor;                  /* mach_absolute_time() when the first of them did */
	UInt64 periods;                 /* whole timestamp periods since */
};

static struct device devices[] = {
	{ .object = OBJECT_SPEAKER, .uid = CFSTR("Speaker"), .output = OBJECT_SPEAKER_OUTPUT, .input = OBJECT_SPEAKER_INPUT,
	  .output_channels = HAKIOS_AUDIO_CHANNELS, .input_channels = 2 },
	{ .object = OBJECT_HAWKING, .uid = CFSTR("Hawking"), .input = OBJECT_HAWKING_INPUT, .input_channels = 1 },
	{ .object = OBJECT_ACTUATOR, .uid = CFSTR("Actuator"), .output = OBJECT_ACTUATOR_OUTPUT, .output_channels = 1 },
	/* (.output: OBJECT_CODEC_OUTPUT, set by initialize() where the kernel knows a jack) */
	{ .object = OBJECT_CODEC, .uid = CFSTR("Codec"), .input = OBJECT_CODEC_INPUT, .input_channels = 1,
	  .output_channels = HAKIOS_AUDIO_CHANNELS },
};
#define CODEC                   (&devices[3])
#define DEVICES                 (sizeof(devices) / sizeof(devices[0]))

#define TRANSPORT_BUILT_IN      'bltn'
/*
 * The codec's input has data sources, one for each microphone, and the virtual audio device will not
 * take a codec without them (VirtualAudio asks for kAudioDevicePropertyDataSources on its input, and
 * keeps those it knows: 'imic', 'smic', 'fmic', 'lmic', 'tmic', 'umic', 'imi1' to 'imi4'). A plug-in
 * has them as a data source control on the input, which the HAL answers those properties from. There
 * is one microphone here, at the bottom: 'imic', the iPhone's internal (bottom) one; where the kernel
 * says it has the top one too (abox_mic's bit 1, off by default) that is 'smic', and the one iOS
 * picks is the one the kernel records (hakios_mic_select.h).
 */
#define MIC_SOURCE              'imic'
/* what the kernel has (HAKIOS_MIC_GET_HAVE; one microphone on one channel when it says nothing), and iOS's pick of it */
static struct hakios_mic_have mic_have = { .mics = HAKIOS_MIC_BIT(HAKIOS_MIC_MAIN), .channels = 1, .select = HAKIOS_MIC_MAIN };
static UInt32 mic_source = MIC_SOURCE;
#define MANUFACTURER            CFSTR("redwood")
/* how often a device says where its clock is, in frames: also the largest I/O buffer the HAL will use */
#define TIMESTAMP_PERIOD        16384

static AudioServerPlugInHostRef host;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int sink = -1;                   /* /dev/hakios-audio */
static Float64 ticks_per_frame;
static UInt64 written, refused;         /* frames since the speaker's I/O started */
static Boolean inactive[OBJECT_LAST + 1];       /* streams the HAL has switched off */
static Float32 volume = 1.0f;           /* the speaker's volume control, 0 to 1 (Darwin sets it once it routes there) */
static Boolean route_known;             /* the kernel answers HAKIOS_AUDIO_GET_ROUTE: the speaker has a jack */
static struct hakios_audio_route route; /* what it answered last */
static Boolean codec_output;            /* the codec has its output, the headphones or the earpiece (initialize()) */
static Boolean codec_jack;              /* ...with the jack (route_known when initialize() ran) */
static Boolean receiver_enabled;        /* audio_receiver=1: the codec's output has the receiver's mute (element 3) */
static Boolean receiver_muted = true;   /* that mute, as the HAL set it */
static uint64_t codec_written_ns;       /* when the codec's output was last written (route_codec_output_recent()) */
static UInt64 codec_dropped;            /* its frames not given to the kernel: the headphones did not have the sound */
static struct sink_retry sink_retries;  /* the tries to open the node again (hakios_audio_sink.h) */
static Boolean sink_gave_up_said;

static void
say(const char *format, ...)
{
	char line[256];
	va_list ap;
	int n;

	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1) {
		n = sizeof(line) - 1;
	}
	write(2, line, (size_t)n);
}

static int mic_fd(void);

/*
 * The kernel told which microphones the capture takes: iOS's pick, and with two channels the pair (hakios_mic_select_for()).
 * Only where the kernel has more than the one microphone: otherwise nothing is sent, as before. On the capture's node
 * when it is open, at its opening otherwise.
 */
static void
mic_select_tell(void)
{
	uint32_t select = hakios_mic_select_for(hakios_mic_of_source(mic_source), &mic_have);

	if (mic_fd() < 0 || select == 0 || (mic_have.mics == HAKIOS_MIC_BIT(HAKIOS_MIC_MAIN) && mic_have.channels == 1)) {
		return;
	}
	say("hakios: audio: the microphone iOS takes: %s%s (%s)\n", hakios_mic_name(hakios_mic_select_mic(select, 0)),
	    hakios_mic_select_channels(select) == 2 && hakios_mic_select_mic(select, 1) != hakios_mic_select_mic(select, 0) ?
	    " and the other built-in one" : "", ioctl(mic_fd(), HAKIOS_MIC_SET_SELECT, &select) == 0 ? "taken" : strerror(errno));
}

/* the time since boot in milliseconds, as hkmark's marks and the kernel's lines give it */
static unsigned long long
uptime_ms(void)
{
	static mach_timebase_info_data_t tb;

	if (tb.denom == 0) {
		mach_timebase_info(&tb);
	}
	return mach_absolute_time() * tb.numer / tb.denom / 1000000ull;
}

/* The volume control's scale: a straight line of decibels over VOLUME_RANGE_DB. */
static Float32
scalar_to_db(Float32 scalar)
{
	scalar = scalar < 0 ? 0 : scalar > 1 ? 1 : scalar;
	return (Float32)(-VOLUME_RANGE_DB * (1.0 - scalar));
}

static Float32
db_to_scalar(Float32 db)
{
	Float32 scalar = (Float32)(1.0 + db / VOLUME_RANGE_DB);

	return scalar < 0 ? 0 : scalar > 1 ? 1 : scalar;
}

/* The volume, to the kernel. With the lock held. */
static void
volume_to_kernel(void)
{
	struct hakios_audio_volume v = { (uint32_t)lround(-scalar_to_db(volume) * 8), volume <= 0 };

	if (sink < 0 || ioctl(sink, HAKIOS_AUDIO_SET_VOLUME, &v) < 0) {
		say("hakios: audio: the volume %.3f could not be given to the kernel (%s)\n", volume, strerror(errno));
		return;
	}
	say("hakios: audio: the volume is %.3f: %s%.1f dB under the loudest\n", volume, v.muted ? "silence, " : "",
	    v.below / 8.0);
}

/* The device with this object number, or the one this stream belongs to; NULL = neither. */
static struct device *
device_of(AudioObjectID object)
{
	for (unsigned i = 0; i < DEVICES; i++) {
		if (object == devices[i].object || (object != 0 && (object == devices[i].output || object == devices[i].input))) {
			return &devices[i];
		}
	}
	return NULL;
}

/* The one format of a stream: 16-bit samples at HAKIOS_AUDIO_RATE, so many channels. */
static AudioStreamBasicDescription
format_of(AudioObjectID stream)
{
	const struct device *d = device_of(stream);
	UInt32 channels = stream == d->output ? d->output_channels : d->input_channels;

	return (AudioStreamBasicDescription) {
		       .mSampleRate = HAKIOS_AUDIO_RATE, .mFormatID = kAudioFormatLinearPCM,
		       .mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked,
		       .mBytesPerPacket = 2 * channels, .mFramesPerPacket = 1, .mBytesPerFrame = 2 * channels,
		       .mChannelsPerFrame = channels, .mBitsPerChannel = 16,
	};
}

static HRESULT
query_interface(void *driver, REFIID uuid, LPVOID *interface)
{
	CFUUIDRef requested = CFUUIDCreateFromUUIDBytes(NULL, uuid);
	Boolean ours = CFEqual(requested, IUnknownUUID) || CFEqual(requested, kAudioServerPlugInDriverInterfaceUUID);

	CFRelease(requested);
	if (interface == NULL || !ours) {
		return E_NOINTERFACE;
	}
	*interface = driver;            /* one driver, never freed: no counting */
	return S_OK;
}

static ULONG
add_ref(__unused void *driver)
{
	return 1;
}

static ULONG
release(__unused void *driver)
{
	return 1;
}

/*
 * A headset's microphone, watched with the jack (only where the kernel tells a headset from headphones): when it comes
 * or goes the HAL is told that the codec input's jack and its data sources have changed, and a pick of the headset's
 * microphone that is gone falls back to the bottom one.
 */
static void
headset_watch(void)
{
	static const AudioObjectPropertyAddress jack[2] = {
		{ kAudioDevicePropertyJackIsConnected, kAudioObjectPropertyScopeGlobal, 0 },
		{ kAudioDevicePropertyJackIsConnected, kAudioObjectPropertyScopeInput, 0 },
	};
	static const AudioObjectPropertyAddress items[2] = {
		{ kAudioSelectorControlPropertyAvailableItems, kAudioObjectPropertyScopeGlobal, 0 },
		{ kAudioSelectorControlPropertyCurrentItem, kAudioObjectPropertyScopeGlobal, 0 },
	};
	struct hakios_mic_have have;
	uint32_t before;

	if (!hakios_mic_input_jack(&mic_have) || ioctl(sink, HAKIOS_MIC_GET_HAVE, &have) != 0 || have.generation == mic_have.generation) {
		return;
	}
	pthread_mutex_lock(&lock);
	before = mic_have.mics;
	have.channels = mic_have.channels;      /* (fixed from boot) */
	mic_have = have;
	mic_source = hakios_mic_source_after(mic_source, before, &mic_have);
	mic_select_tell();                      /* (the kernel itself went back to the bottom one when the headset left) */
	pthread_mutex_unlock(&lock);
	say("hakios: audio: a headset's microphone: %s; iOS's microphone now: %s\n",
	    hakios_mic_has(&have, HAKIOS_MIC_HEADSET) ? "plugged in" : "gone", hakios_mic_name(hakios_mic_of_source(mic_source)));
	if (host != NULL) {
		host->PropertiesChanged(host, OBJECT_CODEC, 2, jack);
		host->PropertiesChanged(host, OBJECT_CODEC_SOURCE, 2, items);
	}
}

/*
 * The jack, watched: the kernel asked twice a second where the sound goes (HAKIOS_AUDIO_GET_ROUTE); on a change the HAL
 * is told that the codec's kAudioDevicePropertyJackIsConnected has changed, in its global and output scopes.
 */
static void *
route_watch(__unused void *unused)
{
	for (;;) {
		struct hakios_audio_route now;
		Boolean changed;

		usleep(500000);
		if (ioctl(sink, HAKIOS_AUDIO_GET_ROUTE, &now) < 0) {
			continue;
		}
		pthread_mutex_lock(&lock);
		changed = route_changed(route.generation, now.generation);
		route = now;
		pthread_mutex_unlock(&lock);
		headset_watch();
		if (changed) {
			const AudioObjectPropertyAddress jack[2] = {
				{ kAudioDevicePropertyJackIsConnected, kAudioObjectPropertyScopeGlobal, 0 },
				{ kAudioDevicePropertyJackIsConnected, kAudioObjectPropertyScopeOutput, 0 },
			};

			say("hakios: audio: the jack: %s; the kernel sends the sound to the %s\n", now.jack ? "plugged in" : "empty",
			    now.headphones ? "headphones" : "speakers");
			if (host != NULL && codec_jack) {
				host->PropertiesChanged(host, OBJECT_CODEC, 2, jack);
			}
		}
	}
	return NULL;
}

/* the jack: only where the kernel knows one, and says where the sound goes (once the node is open; at most once a boot) */
static void
jack_watch(void)
{
	pthread_t watcher;

	if (sink < 0 || route_known || ioctl(sink, HAKIOS_AUDIO_GET_ROUTE, &route) != 0) {
		return;
	}
	route_known = true;
	say("hakios: audio: the speaker has a jack (%s)\n", route.jack ? "plugged in" : "empty");
	if (pthread_create(&watcher, NULL, route_watch, NULL) == 0) {
		pthread_detach(watcher);
	}
}

/*
 * The tries to open the node again are off by default until a phone has run them (9 Dec 2026): the file
 * /private/var/local/hakios-audio-reopen (any content) turns them on, read once, when initialize() finds the node not open.
 */
#define SINK_RETRY_SWITCH       "/private/var/local/hakios-audio-reopen"
static Boolean sink_retry_on;

static int
sink_open(void)
{
	return open(HAKIOS_AUDIO_DEVICE, O_WRONLY);
}

/*
 * A stream starts and the node is not open (initialize()'s open failed): one more try, when one is due (hakios_audio_sink.h).
 * With the lock held. Once open, the volume the HAL set meanwhile goes to the kernel, and the jack is watched.
 */
static void
sink_reopen(void)
{
	int fd = -1;

	/* (nanoseconds: ticks_per_frame x HAKIOS_AUDIO_RATE is mach_absolute_time's ticks a second) */
	uint64_t now_ns = (uint64_t)((Float64)mach_absolute_time() * 1e9 / (ticks_per_frame * HAKIOS_AUDIO_RATE));

	switch (sink_retry(&sink_retries, now_ns, sink_open, &fd)) {
	case SINK_RETRY_OPENED:
		sink = fd;
		say("hakios: audio: the speaker's node opened at try %u (%s: open); it had failed until now\n", sink_retries.tries,
		    HAKIOS_AUDIO_DEVICE);
		volume_to_kernel();
		jack_watch();
		break;
	case SINK_RETRY_FAILED:
		if (sink_retry_say(&sink_retries)) {
			say("hakios: audio: the speaker's node, try %u of %u: %s\n", sink_retries.tries, SINK_RETRY_TRIES,
			    strerror(sink_retries.error));
		}
		break;
	case SINK_RETRY_GAVE_UP:
		if (!sink_gave_up_said) {
			sink_gave_up_said = true;
			say("hakios: audio: the speaker's node: no more tries this boot (last: %s); nothing is played\n",
			    strerror(sink_retries.error));
		}
		break;
	case SINK_RETRY_NOT_NOW:
		break;
	}
}

/* NAME=1 is in the boot-args (kern.bootargs; unreadable: off) */
static Boolean
boot_arg_on(const char *name)
{
	char args[4096];
	size_t n = sizeof(args) - 1;

	if (sysctlbyname("kern.bootargs", args, &n, NULL, 0) != 0) {
		return false;
	}
	args[n < sizeof(args) ? n : sizeof(args) - 1] = '\0';
	return route_boot_arg_on(args, name);
}

static OSStatus
initialize(__unused AudioServerPlugInDriverRef driver, AudioServerPlugInHostRef the_host)
{
	mach_timebase_info_data_t timebase;

	host = the_host;
	mach_timebase_info(&timebase);
	ticks_per_frame = 1e9 * timebase.denom / timebase.numer / HAKIOS_AUDIO_RATE;
	sink = open(HAKIOS_AUDIO_DEVICE, O_WRONLY);
	say("hakios: audio: the speaker is with the HAL (%s: %s)\n", HAKIOS_AUDIO_DEVICE, sink < 0 ? strerror(errno) : "open");
	if (sink < 0) {
		sink_retry_on = access(SINK_RETRY_SWITCH, F_OK) == 0;
		if (sink_retry_on) {
			say("hakios: audio: the speaker's node is tried again when a sound starts (at most %u times, %llu ms apart)\n",
			    SINK_RETRY_TRIES, SINK_RETRY_GAP_NS / 1000000ull);
		}
	}
	jack_watch();
	/* the microphones the kernel has for iOS (an older kernel refuses the question: the one, as before) */
	{
		struct hakios_mic_have have;

		if (sink >= 0 && ioctl(sink, HAKIOS_MIC_GET_HAVE, &have) == 0 && hakios_mic_has(&have, HAKIOS_MIC_MAIN) &&
		    (have.channels == 1 || have.channels == 2) && (have.mics != mic_have.mics || have.channels != mic_have.channels ||
		    have.comes != mic_have.comes)) {
			mic_have = have;
			CODEC->input_channels = have.channels;
			say("hakios: audio: the kernel has more microphones for iOS (mask %#x), %u channel%s%s\n", have.mics, have.channels,
			    have.channels == 1 ? "" : "s", hakios_mic_input_jack(&have) ? "; a headset's is shown when one is plugged in" : "");
		}
	}
	receiver_enabled = boot_arg_on("audio_receiver");
	codec_jack = route_codec_has_output(route_known);
	if (codec_jack || receiver_enabled) {
		codec_output = true;
		CODEC->output = OBJECT_CODEC_OUTPUT;
		say("hakios: audio: the codec has an output:%s%s%s\n", codec_jack ? " the headphones, with the jack's state" : "",
		    codec_jack ? route.jack ? " (plugged in)" : " (empty)" : "",
		    receiver_enabled ? " the earpiece (audio_receiver=1), muted until the HAL unmutes it" : "");
	}
	return 0;
}

static OSStatus
create_device(__unused AudioServerPlugInDriverRef driver, __unused CFDictionaryRef description,
    __unused const AudioServerPlugInClientInfo *client, __unused AudioObjectID *object)
{
	return kAudioHardwareUnsupportedOperationError;
}

static OSStatus
destroy_device(__unused AudioServerPlugInDriverRef driver, __unused AudioObjectID object)
{
	return kAudioHardwareUnsupportedOperationError;
}

static OSStatus
device_client(__unused AudioServerPlugInDriverRef driver, __unused AudioObjectID object,
    __unused const AudioServerPlugInClientInfo *client)
{
	return 0;
}

static OSStatus
configuration_change(__unused AudioServerPlugInDriverRef driver, __unused AudioObjectID object, __unused UInt64 action,
    __unused void *info)
{
	return 0;
}

/* A property's value: `size` bytes of it, or a list with nothing in it, or (neither) no such property. */
struct value {
	UInt32 size;
	bool empty;
	bool string;                    /* a CFString: whoever is given it gets a reference of their own */
	union {
		UInt32 words[4];
		Float64 number;
		Float32 decimal;
		CFStringRef string;
		AudioValueRange range;
		AudioStreamBasicDescription format;
		AudioStreamRangedDescription ranged;
	} u;
};

static struct value
property(AudioObjectID object, const AudioObjectPropertyAddress *address, UInt32 qualifier_size, const void *qualifier)
{
	UInt32 selector = address->mSelector, scope = address->mScope;
	const struct device *d = device_of(object);
	struct value v;

	memset(&v, 0, sizeof(v));
#define WORD(x)         (v.u.words[0] = (x), v.size = sizeof(UInt32))
#define LIST(x)         (v.u.words[v.size / sizeof(UInt32)] = (x), v.size += sizeof(UInt32))
#define STRING(x)       (v.u.string = (x), v.string = true, v.size = sizeof(CFStringRef))
#define FLOAT(x)        (v.u.decimal = (x), v.size = sizeof(Float32))
	if (object == OBJECT_SPEAKER_VOLUME) {
		switch (selector) {
		case kAudioObjectPropertyBaseClass:
			WORD(kAudioLevelControlClassID);
			break;
		case kAudioObjectPropertyClass:
			WORD(kAudioVolumeControlClassID);
			break;
		case kAudioObjectPropertyOwner:
			WORD(OBJECT_SPEAKER);
			break;
		case kAudioObjectPropertyOwnedObjects:
			v.empty = true;
			break;
		case kAudioControlPropertyScope:
			WORD(kAudioObjectPropertyScopeOutput);
			break;
		case kAudioControlPropertyElement:
			WORD(0);
			break;
		case kAudioLevelControlPropertyScalarValue:
			FLOAT(volume);
			break;
		case kAudioLevelControlPropertyDecibelValue:
			FLOAT(scalar_to_db(volume));
			break;
		case kAudioLevelControlPropertyDecibelRange:
			v.u.range.mMinimum = -VOLUME_RANGE_DB;
			v.u.range.mMaximum = 0;
			v.size = sizeof(AudioValueRange);
			break;
		case kAudioLevelControlPropertyConvertScalarToDecibels:
		case kAudioLevelControlPropertyConvertDecibelsToScalar:
			FLOAT(0);       /* (converts what it is given: get_property_data()) */
			break;
		}
		return v;
	}
	if (object == OBJECT_CODEC_SOURCE) {
		switch (selector) {
		case kAudioObjectPropertyBaseClass:
			WORD(kAudioSelectorControlClassID);
			break;
		case kAudioObjectPropertyClass:
			WORD(kAudioDataSourceControlClassID);
			break;
		case kAudioObjectPropertyOwner:
			WORD(OBJECT_CODEC);
			break;
		case kAudioObjectPropertyOwnedObjects:
			v.empty = true;
			break;
		case kAudioControlPropertyScope:
			WORD(kAudioObjectPropertyScopeInput);
			break;
		case kAudioControlPropertyElement:
			WORD(0);
			break;
		case kAudioSelectorControlPropertyCurrentItem:
			WORD(mic_source);
			break;
		case kAudioSelectorControlPropertyAvailableItems: {
			uint32_t sources[HAKIOS_MIC_COUNT];
			unsigned n = hakios_mic_sources(&mic_have, sources, HAKIOS_MIC_COUNT);

			for (unsigned i = 0; i < n; i++) {
				LIST(sources[i]);
			}
			break;
		}
		case kAudioSelectorControlPropertyItemName: {
			unsigned m = qualifier_size == sizeof(UInt32) && qualifier != NULL ?
			    hakios_mic_of_source(*(const UInt32 *)qualifier) : HAKIOS_MIC_NONE;

			m = hakios_mic_has(&mic_have, m) ? m : HAKIOS_MIC_NONE;
			STRING(m == HAKIOS_MIC_MAIN ? CFSTR("Bottom") : m == HAKIOS_MIC_TOP ? CFSTR("Top") :
			    m == HAKIOS_MIC_HEADSET ? CFSTR("Headset Microphone") : CFSTR(""));
			break;
		}
		}
		return v;
	}
	if (object != OBJECT_PLUGIN && d == NULL) {
		return v;
	}
	switch (selector) {
	case kAudioObjectPropertyBaseClass:
		WORD(kAudioObjectClassID);
		return v;
	case kAudioObjectPropertyClass:
		WORD(object == OBJECT_PLUGIN ? kAudioPlugInClassID : object == d->object ? kAudioDeviceClassID : kAudioStreamClassID);
		return v;
	case kAudioObjectPropertyOwner:
		WORD(object == OBJECT_PLUGIN ? 0 : object == d->object ? OBJECT_PLUGIN : d->object);
		return v;
	}
	if (object == OBJECT_PLUGIN) {
		switch (selector) {
		case kAudioObjectPropertyManufacturer:
			STRING(MANUFACTURER);
			break;
		case kAudioObjectPropertyOwnedObjects:
		case kAudioPlugInPropertyDeviceList:
			for (unsigned i = 0; i < DEVICES; i++) {
				LIST(devices[i].object);
			}
			break;
		case kAudioPlugInPropertyBoxList:
			v.empty = true;
			break;
		case kAudioPlugInPropertyTranslateUIDToBox:
			WORD(0);
			break;
		case kAudioPlugInPropertyTranslateUIDToDevice:
			WORD(0);
			for (unsigned i = 0; i < DEVICES; i++) {
				if (qualifier_size == sizeof(CFStringRef) && qualifier != NULL && *(const CFStringRef *)qualifier != NULL &&
				    CFEqual(*(const CFStringRef *)qualifier, devices[i].uid)) {
					WORD(devices[i].object);
				}
			}
			break;
		case kAudioPlugInPropertyResourceBundle:
			STRING(CFSTR(""));
			break;
		}
	} else if (object == d->object) {
		switch (selector) {
		case kAudioObjectPropertyManufacturer:
			STRING(MANUFACTURER);
			break;
		case kAudioObjectPropertyName:
		case kAudioDevicePropertyDeviceUID:
		case kAudioDevicePropertyModelUID:
			STRING(d->uid);
			break;
		case kAudioDevicePropertyTransportType:
			WORD(TRANSPORT_BUILT_IN);
			break;
		case kAudioDevicePropertyRelatedDevices:
			WORD(d->object);
			break;
		case kAudioDevicePropertyClockDomain:
		case kAudioDevicePropertyLatency:
		case kAudioDevicePropertySafetyOffset:
		case kAudioDevicePropertyIsHidden:
			WORD(0);
			break;
		case kAudioDevicePropertyDeviceIsAlive:
			WORD(1);
			break;
		case kAudioDevicePropertyJackIsConnected:
			/* the input's: a wired headset's microphone is in (only where the kernel tells a headset from headphones) */
			if (d->object == OBJECT_CODEC && scope == kAudioObjectPropertyScopeInput && hakios_mic_input_jack(&mic_have)) {
				WORD(hakios_mic_has(&mic_have, HAKIOS_MIC_HEADSET));
				break;
			}
			if (route_has_jack(d->object == OBJECT_CODEC ? ROUTE_DEVICE_CODEC : d->object == OBJECT_SPEAKER ?
			    ROUTE_DEVICE_SPEAKER : ROUTE_DEVICE_OTHER, codec_jack, scope)) {
				WORD(route.jack != 0);
			}
			break;
		case kAudioDevicePropertyMute:
			if (route_has_receiver_mute(d->object == OBJECT_CODEC ? ROUTE_DEVICE_CODEC : ROUTE_DEVICE_OTHER, receiver_enabled,
			    scope, address->mElement)) {
				WORD(receiver_muted);
			}
			break;
		case kAudioDevicePropertyDeviceCanBeDefaultDevice:
		case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
			WORD(d->output != 0);
			break;
		case kAudioDevicePropertyDeviceIsRunning:
			WORD(d->running != 0);
			break;
		case kAudioObjectPropertyOwnedObjects:
		case kAudioDevicePropertyStreams:
			/* the streams of one direction, or of both (and the speaker's volume control, which it owns) */
			if (scope != kAudioObjectPropertyScopeInput && d->output != 0) {
				LIST(d->output);
			}
			if (scope != kAudioObjectPropertyScopeOutput && d->input != 0) {
				LIST(d->input);
			}
			if (selector == kAudioObjectPropertyOwnedObjects && d->object == OBJECT_SPEAKER) {
				LIST(OBJECT_SPEAKER_VOLUME);
			}
			if (selector == kAudioObjectPropertyOwnedObjects && d->object == OBJECT_CODEC && scope != kAudioObjectPropertyScopeOutput) {
				LIST(OBJECT_CODEC_SOURCE);
			}
			v.empty = v.size == 0;
			break;
		case kAudioObjectPropertyControlList:
			if (d->object == OBJECT_SPEAKER) {
				LIST(OBJECT_SPEAKER_VOLUME);
			}
			if (d->object == OBJECT_CODEC) {
				LIST(OBJECT_CODEC_SOURCE);
			}
			v.empty = v.size == 0;
			break;
		case kAudioDevicePropertyNominalSampleRate:
			v.u.number = HAKIOS_AUDIO_RATE;
			v.size = sizeof(Float64);
			break;
		case kAudioDevicePropertyAvailableNominalSampleRates:
			v.u.range.mMinimum = v.u.range.mMaximum = HAKIOS_AUDIO_RATE;
			v.size = sizeof(AudioValueRange);
			break;
		case kAudioDevicePropertyPreferredChannelsForStereo:
			v.u.words[0] = 1;
			v.u.words[1] = 2;
			v.size = 2 * sizeof(UInt32);
			break;
		case kAudioDevicePropertyZeroTimeStampPeriod:
			WORD(TIMESTAMP_PERIOD);
			break;
		}
	} else {
		switch (selector) {
		case kAudioStreamPropertyIsActive:
			WORD(!inactive[object]);
			break;
		case kAudioStreamPropertyDirection:
			WORD(object == d->input);
			break;
		case kAudioStreamPropertyTerminalType:
			WORD(object == d->input ? kAudioStreamTerminalTypeMicrophone : object == OBJECT_CODEC_OUTPUT ?
			    kAudioStreamTerminalTypeHeadphones : kAudioStreamTerminalTypeSpeaker);
			break;
		case kAudioStreamPropertyStartingChannel:
			WORD(1);
			break;
		case kAudioStreamPropertyLatency:
			WORD(0);
			break;
		case kAudioStreamPropertyVirtualFormat:
		case kAudioStreamPropertyPhysicalFormat:
			v.u.format = format_of(object);
			v.size = sizeof(AudioStreamBasicDescription);
			break;
		case kAudioStreamPropertyAvailableVirtualFormats:
		case kAudioStreamPropertyAvailablePhysicalFormats:
			v.u.ranged.mFormat = format_of(object);
			v.u.ranged.mSampleRateRange.mMinimum = v.u.ranged.mSampleRateRange.mMaximum = HAKIOS_AUDIO_RATE;
			v.size = sizeof(AudioStreamRangedDescription);
			break;
		}
	}
#undef WORD
#undef LIST
#undef STRING
#undef FLOAT
	return v;
}

/*
 * What the HAL (or the virtual audio device through it) asks of an object that it does not have,
 * the first times for each object, selector and scope: what a device it will not take may lack.
 */
#define UNKNOWN_TOLD            64
static UInt32 unknown_told[UNKNOWN_TOLD][3];
static unsigned unknown_count;

static void
unknown(AudioObjectID object, const AudioObjectPropertyAddress *address)
{
	UInt32 s = address->mSelector, c = address->mScope;

	for (unsigned i = 0; i < unknown_count; i++) {
		if (unknown_told[i][0] == object && unknown_told[i][1] == s && unknown_told[i][2] == c) {
			return;
		}
	}
	if (unknown_count >= UNKNOWN_TOLD) {
		return;
	}
	unknown_told[unknown_count][0] = object;
	unknown_told[unknown_count][1] = s;
	unknown_told[unknown_count][2] = c;
	unknown_count++;
	say("hakios: audio: asked of object %u (%s) what it does not have: '%c%c%c%c' (%#x), scope '%c%c%c%c', element %u\n",
	    (unsigned)object, device_of(object) ? CFStringGetCStringPtr(device_of(object)->uid, kCFStringEncodingUTF8) : "-",
	    (int)(s >> 24 & 0xff), (int)(s >> 16 & 0xff), (int)(s >> 8 & 0xff), (int)(s & 0xff), (unsigned)s,
	    (int)(c >> 24 & 0xff), (int)(c >> 16 & 0xff), (int)(c >> 8 & 0xff), (int)(c & 0xff), (unsigned)address->mElement);
}

static Boolean
has_property(__unused AudioServerPlugInDriverRef driver, AudioObjectID object, __unused pid_t client,
    const AudioObjectPropertyAddress *address)
{
	struct value v;

	if (address == NULL) {
		return false;
	}
	v = property(object, address, 0, NULL);
	if (v.size == 0 && !v.empty) {
		unknown(object, address);
	}
	return v.size != 0 || v.empty;
}

static OSStatus
is_property_settable(AudioServerPlugInDriverRef driver, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, Boolean *settable)
{
	const struct device *d = device_of(object);

	if (address == NULL || settable == NULL || !has_property(driver, object, client, address)) {
		return kAudioHardwareUnknownPropertyError;
	}
	/* the rate and the formats can be "set", to the ones there are; the volume can be set */
	if (object == OBJECT_SPEAKER_VOLUME) {
		*settable = address->mSelector == kAudioLevelControlPropertyScalarValue ||
		    address->mSelector == kAudioLevelControlPropertyDecibelValue;
	} else if (object == OBJECT_CODEC_SOURCE) {
		*settable = address->mSelector == kAudioSelectorControlPropertyCurrentItem;
	} else if (object == OBJECT_PLUGIN) {
		*settable = false;
	} else if (object == d->object) {
		*settable = address->mSelector == kAudioDevicePropertyNominalSampleRate || address->mSelector == kAudioDevicePropertyMute;
	} else {
		*settable = address->mSelector == kAudioStreamPropertyIsActive ||
		    address->mSelector == kAudioStreamPropertyVirtualFormat || address->mSelector == kAudioStreamPropertyPhysicalFormat;
	}
	return 0;
}

static OSStatus
get_property_data_size(AudioServerPlugInDriverRef driver, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, UInt32 qualifier_size, const void *qualifier, UInt32 *size)
{
	if (address == NULL || size == NULL || !has_property(driver, object, client, address)) {
		return object < OBJECT_PLUGIN || object > OBJECT_LAST ? kAudioHardwareBadObjectError : kAudioHardwareUnknownPropertyError;
	}
	*size = property(object, address, qualifier_size, qualifier).size;
	return 0;
}

static OSStatus
get_property_data(AudioServerPlugInDriverRef driver, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, UInt32 qualifier_size, const void *qualifier, UInt32 room, UInt32 *size,
    void *data)
{
	struct value v;

	if (address == NULL || size == NULL || data == NULL || !has_property(driver, object, client, address)) {
		return object < OBJECT_PLUGIN || object > OBJECT_LAST ? kAudioHardwareBadObjectError : kAudioHardwareUnknownPropertyError;
	}
	if (object == OBJECT_SPEAKER_VOLUME && (address->mSelector == kAudioLevelControlPropertyConvertScalarToDecibels ||
	    address->mSelector == kAudioLevelControlPropertyConvertDecibelsToScalar)) {
		/* what is in the buffer, converted where it is */
		if (room < sizeof(Float32)) {
			return kAudioHardwareBadPropertySizeError;
		}
		*(Float32 *)data = address->mSelector == kAudioLevelControlPropertyConvertScalarToDecibels ?
		    scalar_to_db(*(Float32 *)data) : db_to_scalar(*(Float32 *)data);
		*size = sizeof(Float32);
		return 0;
	}
	pthread_mutex_lock(&lock);
	v = property(object, address, qualifier_size, qualifier);
	pthread_mutex_unlock(&lock);
	if (v.size > room) {
		/* a list may be asked for in part; anything else must fit */
		if (address->mSelector != kAudioObjectPropertyOwnedObjects && address->mSelector != kAudioDevicePropertyStreams &&
		    address->mSelector != kAudioPlugInPropertyDeviceList) {
			return kAudioHardwareBadPropertySizeError;
		}
		v.size = room - room % sizeof(UInt32);
	}
	memcpy(data, &v.u, v.size);
	if (v.string) {
		CFRetain(v.u.string);
	}
	*size = v.size;
	return 0;
}

static OSStatus
set_property_data(AudioServerPlugInDriverRef driver, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, __unused UInt32 qualifier_size, __unused const void *qualifier, UInt32 size,
    const void *data)
{
	Boolean settable = false;

	if (address == NULL || data == NULL || is_property_settable(driver, object, client, address, &settable) != 0) {
		return kAudioHardwareUnknownPropertyError;
	}
	if (!settable) {
		return kAudioHardwareIllegalOperationError;
	}
	if (object == OBJECT_SPEAKER_VOLUME) {
		AudioObjectPropertyAddress changed[2] = {
			{ kAudioLevelControlPropertyScalarValue, kAudioObjectPropertyScopeGlobal, 0 },
			{ kAudioLevelControlPropertyDecibelValue, kAudioObjectPropertyScopeGlobal, 0 },
		};
		Float32 wanted;

		if (size != sizeof(Float32)) {
			return kAudioHardwareBadPropertySizeError;
		}
		wanted = *(const Float32 *)data;
		wanted = address->mSelector == kAudioLevelControlPropertyDecibelValue ? db_to_scalar(wanted) :
		    wanted < 0 ? 0 : wanted > 1 ? 1 : wanted;
		pthread_mutex_lock(&lock);
		volume = wanted;
		volume_to_kernel();
		pthread_mutex_unlock(&lock);
		if (host != NULL) {
			host->PropertiesChanged(host, OBJECT_SPEAKER_VOLUME, 2, changed);
		}
		return 0;
	}
	if (object == OBJECT_CODEC_SOURCE) {
		/* one of the microphones there are (one, unless the kernel has said more) */
		static const AudioObjectPropertyAddress item = { kAudioSelectorControlPropertyCurrentItem, kAudioObjectPropertyScopeGlobal, 0 };
		UInt32 source;
		Boolean changed;

		if (size != sizeof(UInt32)) {
			return kAudioHardwareBadPropertySizeError;
		}
		source = *(const UInt32 *)data;
		if (!hakios_mic_has(&mic_have, hakios_mic_of_source(source))) {
			return kAudioHardwareIllegalOperationError;
		}
		pthread_mutex_lock(&lock);
		changed = source != mic_source;
		mic_source = source;
		if (changed) {
			mic_select_tell();
		}
		pthread_mutex_unlock(&lock);
		if (changed && host != NULL) {
			host->PropertiesChanged(host, OBJECT_CODEC_SOURCE, 1, &item);
		}
		return 0;
	}
	if (object == OBJECT_CODEC && address->mSelector == kAudioDevicePropertyMute) {
		/* the receiver's mute (has_property() let only element 3 of the output through, with audio_receiver=1) */
		const AudioObjectPropertyAddress changed = { kAudioDevicePropertyMute, kAudioObjectPropertyScopeOutput,
			                                     ROUTE_RECEIVER_ELEMENT };
		Boolean was;

		if (size != sizeof(UInt32)) {
			return kAudioHardwareBadPropertySizeError;
		}
		pthread_mutex_lock(&lock);
		was = receiver_muted;
		receiver_muted = *(const UInt32 *)data != 0;
		pthread_mutex_unlock(&lock);
		if (was != receiver_muted) {
			say("hakios: audio: the earpiece is %s by the HAL\n", receiver_muted ? "muted" : "unmuted");
			if (host != NULL) {
				host->PropertiesChanged(host, OBJECT_CODEC, 1, &changed);
			}
		}
		return 0;
	}
	if (address->mSelector == kAudioStreamPropertyIsActive) {
		if (size != sizeof(UInt32)) {
			return kAudioHardwareBadPropertySizeError;
		}
		pthread_mutex_lock(&lock);
		inactive[object] = *(const UInt32 *)data == 0;
		pthread_mutex_unlock(&lock);
		return 0;
	}
	if (address->mSelector == kAudioDevicePropertyNominalSampleRate) {
		if (size == sizeof(Float64) && *(const Float64 *)data == HAKIOS_AUDIO_RATE) {
			return 0;
		}
		say("hakios: audio: object %u: a nominal rate of %.0f Hz refused (only %d)\n", (unsigned)object,
		    size == sizeof(Float64) ? *(const Float64 *)data : -1.0, HAKIOS_AUDIO_RATE);
		return kAudioDeviceUnsupportedFormatError;
	}
	/* a format: the one we have, or nothing */
	if (size != sizeof(AudioStreamBasicDescription)) {
		return kAudioHardwareBadPropertySizeError;
	} else {
		const AudioStreamBasicDescription *wanted = data, format = format_of(object);

		if (wanted->mSampleRate == format.mSampleRate && wanted->mFormatID == format.mFormatID &&
		    wanted->mChannelsPerFrame == format.mChannelsPerFrame && wanted->mBitsPerChannel == format.mBitsPerChannel &&
		    (wanted->mFormatFlags & kAudioFormatFlagIsSignedInteger)) {
			return 0;
		}
		/* said each time: which format a client asked of which stream (the camera's capture audio, 18 December: -10868) */
		say("hakios: audio: stream %u: format refused: %.0f Hz, '%c%c%c%c' flags 0x%x, %u channel(s) of %u bits, %u bytes a frame "
		    "(only %.0f Hz, 16-bit integer, %u channel(s))\n", (unsigned)object, wanted->mSampleRate,
		    (char)(wanted->mFormatID >> 24), (char)(wanted->mFormatID >> 16), (char)(wanted->mFormatID >> 8),
		    (char)wanted->mFormatID, (unsigned)wanted->mFormatFlags, (unsigned)wanted->mChannelsPerFrame,
		    (unsigned)wanted->mBitsPerChannel, (unsigned)wanted->mBytesPerFrame, format.mSampleRate,
		    (unsigned)format.mChannelsPerFrame);
		return kAudioDeviceUnsupportedFormatError;
	}
}

/*
 * The microphone (the device "Codec"): /dev/hakios-mic is open while the input runs, and the kernel
 * listens only while it is open. A read gives what has come and never waits; what it does not
 * give is silence. Said when it starts and stops, with how much came.
 */
static int mic = -1;

static int
mic_fd(void)
{
	return mic;
}

static Boolean mic_opened;              /* codec_open() done for this run of the codec */
static UInt64 mic_frames, mic_heard, mic_short;
static int mic_peak;

static void
codec_open(void)
{
	mic = open("/dev/hakios-mic", O_RDONLY | O_NONBLOCK);
	mic_select_tell();
	mic_opened = true;
	mic_frames = mic_heard = mic_short = 0;
	mic_peak = 0;
	say("hakios: audio: the microphone is listened to (/dev/hakios-mic: %s)\n", mic < 0 ? strerror(errno) : "open");
}

static void
codec_close(void)
{
	say("hakios: audio: the microphone stops: %llu.%02llu s asked for, %llu.%02llu s of it from the kernel (peak %d of 32768), "
	    "%llu reads short\n", mic_frames / HAKIOS_AUDIO_RATE, mic_frames % HAKIOS_AUDIO_RATE * 100 / HAKIOS_AUDIO_RATE,
	    mic_heard / HAKIOS_AUDIO_RATE, mic_heard % HAKIOS_AUDIO_RATE * 100 / HAKIOS_AUDIO_RATE, mic_peak, mic_short);
	if (mic >= 0) {
		close(mic);
	}
	mic = -1;
	mic_opened = false;
}

static void
codec_read(int16_t *samples, UInt32 frames)
{
	ssize_t got;
	UInt32 have;

	if (!mic_opened) {
		/* (the codec with an output runs for the headphones too: the microphone is opened when its input is read) */
		pthread_mutex_lock(&lock);
		if (!mic_opened) {
			codec_open();
		}
		pthread_mutex_unlock(&lock);
	}
	/* (in samples from here: with two channels a frame is two of them) */
	frames *= CODEC->input_channels;
	got = mic >= 0 ? read(mic, samples, (size_t)frames * 2) : -1;
	have = got > 0 ? (UInt32)got / 2 : 0;

	if (have > 0 && mic_heard == 0) {
		say("hakios: audio: the microphone's first samples, %llu.%02llu s after the input started\n",
		    mic_frames / HAKIOS_AUDIO_RATE, mic_frames % HAKIOS_AUDIO_RATE * 100 / HAKIOS_AUDIO_RATE);
	}
	for (UInt32 i = 0; i < have; i++) {
		int v = samples[i] < 0 ? -samples[i] : samples[i];

		mic_peak = v > mic_peak ? v : mic_peak;
	}
	if (have < frames) {
		memset(samples + have, 0, (size_t)(frames - have) * 2);
		mic_short += mic_heard > 0;
	}
	mic_frames += frames / CODEC->input_channels;
	mic_heard += have / CODEC->input_channels;
}

static unsigned bursts;          /* the actuator's: how many have begun (actuator_write()) */
static OSStatus
start_io(__unused AudioServerPlugInDriverRef driver, AudioObjectID object, __unused UInt32 client)
{
	struct device *d = device_of(object);

	if (d == NULL || object != d->object) {
		return kAudioHardwareBadObjectError;
	}
	pthread_mutex_lock(&lock);
	if (d->running++ == 0) {
		d->anchor = mach_absolute_time();
		d->periods = 0;
		if (d->object == OBJECT_ACTUATOR) {
			unsigned long long t = uptime_ms();

			say("hakios: audio: the actuator's output starts at %llu.%03llu\n", t / 1000, t % 1000);
		} else if (d->object == OBJECT_SPEAKER) {
			written = refused = 0;
			if (sink < 0 && sink_retry_on) {
				sink_reopen();
			}
			say("hakios: audio: playing%s\n", level_start());
		} else if (d->object == OBJECT_CODEC && codec_output) {
			codec_dropped = 0;
			say("hakios: audio: the codec runs (its output, the headphones: the jack %s, the kernel's sound to the %s)\n",
			    route.jack ? "plugged in" : "empty", route.headphones ? "headphones" : "speakers");
		}
		if (d->object == OBJECT_CODEC && !codec_output) {
			codec_open();
		}
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

static OSStatus
stop_io(__unused AudioServerPlugInDriverRef driver, AudioObjectID object, __unused UInt32 client)
{
	struct device *d = device_of(object);

	if (d == NULL || object != d->object) {
		return kAudioHardwareBadObjectError;
	}
	pthread_mutex_lock(&lock);
	if (d->running != 0 && --d->running == 0) {
		if (d->object == OBJECT_CODEC) {
			if (mic_opened) {
				codec_close();
			}
			if (codec_output) {
				say("hakios: audio: the codec stops; %llu frames of its output dropped (neither the headphones nor the "
				    "earpiece had the sound)\n", codec_dropped);
			}
		} else if (d->object == OBJECT_ACTUATOR) {
			unsigned long long t = uptime_ms();

			say("hakios: audio: the actuator's output stops at %llu.%03llu (%u bursts so far)\n", t / 1000, t % 1000, bursts);
		} else if (d->output != 0) {
			say("hakios: audio: stopped after %llu.%02llu s (%llu frames not taken by %s)\n", written / HAKIOS_AUDIO_RATE,
			    written % HAKIOS_AUDIO_RATE * 100 / HAKIOS_AUDIO_RATE, refused, HAKIOS_AUDIO_DEVICE);
		}
	}
	pthread_mutex_unlock(&lock);
	return 0;
}

/* Where the device's clock was last at a multiple of TIMESTAMP_PERIOD frames, and when. */
static OSStatus
get_zero_time_stamp(__unused AudioServerPlugInDriverRef driver, AudioObjectID object, __unused UInt32 client,
    Float64 *sample_time, UInt64 *host_time, UInt64 *seed)
{
	Float64 ticks_per_period = ticks_per_frame * TIMESTAMP_PERIOD;
	UInt64 now = mach_absolute_time();
	struct device *d = device_of(object);

	if (d == NULL) {
		return kAudioHardwareBadObjectError;
	}
	pthread_mutex_lock(&lock);
	while (now >= d->anchor + (UInt64)((Float64)(d->periods + 1) * ticks_per_period)) {
		d->periods++;
	}
	*sample_time = (Float64)d->periods * TIMESTAMP_PERIOD;
	*host_time = d->anchor + (UInt64)((Float64)d->periods * ticks_per_period);
	*seed = 1;
	pthread_mutex_unlock(&lock);
	return 0;
}

static OSStatus
will_do_io_operation(__unused AudioServerPlugInDriverRef driver, __unused AudioObjectID object, __unused UInt32 client,
    UInt32 operation, Boolean *will_do, Boolean *in_place)
{
	*will_do = operation == kAudioServerPlugInIOOperationReadInput || operation == kAudioServerPlugInIOOperationWriteMix;
	*in_place = true;
	return 0;
}

static OSStatus
begin_end_io_operation(__unused AudioServerPlugInDriverRef driver, __unused AudioObjectID object, __unused UInt32 client,
    __unused UInt32 operation, __unused UInt32 frames, __unused const AudioServerPlugInIOCycleInfo *cycle)
{
	return 0;
}

/*
 * What Darwin plays on the actuator -- the haptics: the system's feedbacks and the ringer's vibration,
 * CoreHaptics' patterns, UIKit's feedbacks, as waveforms of one channel -- goes to the kernel's motor
 * driver (/dev/hakios-haptic, drivers/haptic/hakios.haptic.c, haptic=5), which plays Android's own
 * waveforms on the phone's motor by it. (Darwin plays on this device at all only because the device
 * tree says the phone's haptics are "closed-loop": see mkidentity.py.) Said for every burst -- a
 * stretch of samples that are not all zero, between silences: one a feedback, so a few a minute --
 * with how long and how loud; once said only the first times, the log could not tell a feedback
 * that never came from one that came after the twelfth (29.11, the lock screen's buttons).
 */
static int haptic = -1;          /* the motor driver; -2: not there (the kernel runs without haptic=5) */
static bool in_burst;
static UInt32 burst_frames;
static int burst_peak;
static unsigned long long burst_at;     /* when it began (uptime_ms()) */

static void
actuator_write(const int16_t *samples, UInt32 frames)
{
	int peak = 0;

	for (UInt32 i = 0; i < frames; i++) {
		int v = samples[i] < 0 ? -samples[i] : samples[i];

		peak = v > peak ? v : peak;
	}
	if (haptic == -1) {
		haptic = open("/dev/hakios-haptic", O_WRONLY | O_NONBLOCK);
		haptic = haptic >= 0 ? haptic : -2;
	}
	if (haptic >= 0) {
		(void)write(haptic, samples, (size_t)frames * 2);
	}
	if (peak > 0) {
		if (!in_burst) {
			in_burst = true;
			burst_at = uptime_ms();
			bursts++;
			burst_frames = 0;
			burst_peak = 0;
		}
		burst_frames += frames;
		burst_peak = peak > burst_peak ? peak : burst_peak;
	} else if (in_burst) {
		in_burst = false;
		say("hakios: audio: the actuator plays burst %u at %llu.%03llu: %u frames, peak %d of 32768%s\n", bursts, burst_at / 1000,
		    burst_at % 1000, (unsigned)burst_frames, burst_peak, haptic >= 0 ? "" : " (no /dev/hakios-haptic: not felt)");
	}
}

/* nanoseconds of mach_absolute_time() (ticks_per_frame x HAKIOS_AUDIO_RATE is its ticks a second) */
static uint64_t
now_ns(void)
{
	return (uint64_t)((Float64)mach_absolute_time() * 1e9 / (ticks_per_frame * HAKIOS_AUDIO_RATE));
}

/*
 * What iOS plays to the codec: to the kernel as it is while the kernel says the headphones have the sound (asked now,
 * not the watch's last answer, up to half a second old); to the earpiece alone while the HAL has it unmuted; dropped
 * otherwise: pulled out, it is not played out of the speakers.
 */
static void
codec_write(void *buffer, UInt32 frames)
{
	struct hakios_audio_route now = { 0 };
	Boolean headphones = codec_jack && sink >= 0 && ioctl(sink, HAKIOS_AUDIO_GET_ROUTE, &now) == 0 && now.headphones;
	enum route_target target = route_codec_target(headphones, receiver_enabled && !receiver_muted);

	codec_written_ns = now_ns();
	if (target == ROUTE_DROP || sink < 0) {
		codec_dropped += frames;
		return;
	}
	if (target == ROUTE_TO_RECEIVER) {
		route_receiver_mix(buffer, frames);
	}
	if (!level_take(buffer, frames) && write(sink, buffer, (size_t)frames * HAKIOS_AUDIO_FRAME) < 0) {
		refused += frames;
	}
	written += frames;
}

static OSStatus
do_io_operation(__unused AudioServerPlugInDriverRef driver, __unused AudioObjectID object, AudioObjectID stream,
    __unused UInt32 client, UInt32 operation, UInt32 frames, __unused const AudioServerPlugInIOCycleInfo *cycle, void *buffer,
    __unused void *secondary)
{
	const struct device *d = device_of(stream);

	if (d == NULL) {
		return kAudioHardwareBadObjectError;
	}
	if (operation == kAudioServerPlugInIOOperationReadInput && stream == OBJECT_CODEC_INPUT) {
		codec_read(buffer, frames);
	} else if (operation == kAudioServerPlugInIOOperationReadInput) {
		/* the speaker's and Hawking's inputs: silence */
		memset(buffer, 0, (size_t)frames * 2 * d->input_channels);
	} else if (operation == kAudioServerPlugInIOOperationWriteMix && stream == OBJECT_ACTUATOR_OUTPUT) {
		actuator_write(buffer, frames);
	} else if (operation == kAudioServerPlugInIOOperationWriteMix && stream == OBJECT_CODEC_OUTPUT) {
		codec_write(buffer, frames);
	} else if (operation == kAudioServerPlugInIOOperationWriteMix && stream == d->output) {
		/* the kernel takes it all or leaves it: this thread must not wait (the level meter's dry run: nothing is given) */
		if (codec_output && !route_take_speaker(route.headphones != 0 || (receiver_enabled && !receiver_muted),
		    route_codec_output_recent(now_ns(), codec_written_ns))) {
			/* the headphones have the sound and iOS plays to them too: this is the speaker's, not theirs */
		} else if (!level_take(buffer, frames) && (sink < 0 || write(sink, buffer, (size_t)frames * HAKIOS_AUDIO_FRAME) < 0)) {
			refused += frames;
		}
		written += frames;
	}
	return 0;
}

static AudioServerPlugInDriverInterface interface = {
	NULL, query_interface, add_ref, release, initialize, create_device, destroy_device, device_client, device_client,
	configuration_change, configuration_change, has_property, is_property_settable, get_property_data_size,
	get_property_data, set_property_data, start_io, stop_io, get_zero_time_stamp, will_do_io_operation,
	begin_end_io_operation, do_io_operation, begin_end_io_operation,
};
static AudioServerPlugInDriverInterface *driver = &interface;

/* The factory named in the bundle's Info.plist. */
void *
HakiosAudio_Create(__unused CFAllocatorRef allocator, CFUUIDRef type)
{
	return CFEqual(type, kAudioServerPlugInTypeUUID) ? &driver : NULL;
}

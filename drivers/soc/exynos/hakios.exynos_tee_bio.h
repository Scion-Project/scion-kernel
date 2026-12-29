/*
 * What the Galaxy S9's secure-OS probe (hakios.exynos_tee.c, tee_probe=6) says to Samsung's fingerprint
 * application and gatekeeper, and how it reads their answers: plain C with no kernel headers, so that it can be checked on a computer
 * (github.com/jacobjjcc/s9-ios-fingerprint, where this file is from, has such a test). The answers come from the secure world through shared memory: every
 * length and code in them is taken as hostile, and nothing here reads outside the buffers' own sizes.
 *
 * Facts from reading the phone's own normal-world client libraries (libbauthtzcommon.so and libbauthserver.so of
 * G960FXXUHFVG4), to interoperate with the owner's own phone; no code copied. Neither application was
 * looked into beyond the names it prints.
 *
 * Both applications are spoken to in the same way:
 *   the TCI      36 bytes: { u32 command at 0, u64 the request buffer's secure address at 4, u32 the answer's command at
 *                0x14, u64 the answer buffer's secure address at 0x18, u32 return code at 0x20 }. The first address is not
 *                aligned
 *   a request    the command again as the request buffer's first u32, then the command's own fields
 *
 * The fingerprint reader (buffers of 0xff000 bytes):
 *   0x01 prepare        request { opcode 8, calibration 0xc, its length 0xa00c }, answer { opcode 0, timeout in ms 8,
 *                       calibration 0xc, its length 0xa00c }. The calibration is the reader's own, sealed by the
 *                       application; without one the first opcode is 2, with one it is 1
 *   0x05 identify init  request { opcode 8, user 0xc (0x100), templates 0x10c, their length 0x3d50c, ids 0x3d510, their
 *                       length 0x3d910, a 69-byte token 0x3d914 }, answer { opcode 0, timeout 8 }
 *   0x06 identify do    request { opcode 8, always 1 }, answer { opcode 0, timeout 8 }: only this makes the reader look for a finger.
 *                       Its opcode 4 with a timeout of ~0 is the wait for the finger; the next one takes the picture. What the
 *                       application returns then is its verdict (0x27 a poor picture, 0x20 not one of the enrolled fingers),
 *                       and which finger it was at 0x14, 0 for none
 *   0x02 enrol init     request { opcode 8, user 0xc (0x100), which finger 0x10c, 7 at 0x110, the store's path 0x114 (100) },
 *                       answer as identify init's. Once for every touch
 *   0x03 enrol do       request as identify do's; answer { opcode 0, timeout 8, quality 0xc, how much is saved in % 0x10, template 0x1c, its
 *                       length 0x3d41c }. The template comes once, with 100 %, sealed by the application
 *   0x04 enrol final    request as identify do's; answer { opcode 0, a picture's height 8 and width 0xc, timeout 0x10, the picture
 *                       0x14, its length 0xa014 }: this application sends no picture. After every enrol do
 *   0x07 identify final the same. It says nothing about whose finger it was: identify do has
 *   0x0a cancel         no fields
 *   0x0c control        request { opcode 8, user 0xc (0x100), data 0x10c, its length 0xfa10c }, answer { opcode 0, data 0xc, its
 *                       length 0xfa00c }. The answer's length has to hold the room for it BEFORE the command, or 0x33 comes back.
 *                       The opcode says what for: 0x16 saving begins (the length 1, no data) or is over (0), 0x2b a challenge
 *                       for the gatekeeper (8 bytes, big-endian), 0x2d the user's sealed id (identify init's "ids"), which is
 *                       made from the token's user, so after the token
 *   0x0d token          request { the gatekeeper's token 4 (69 bytes), opcode 0x49 (1), data 0x4d, its length 0x44d }: not aligned
 *   0x10 type check     request { which reader 4 }, answer { result 4 }. The ET510 is 4
 * The opcode of an answer says what is to be done before the same command is sent again: enum fp_step.
 *
 * The gatekeeper (gatekeeper.exynos9810.so; one buffer of 0x1400 bytes): it gives the token without which no finger is enrolled.
 *   the TCI      80 bytes: { u32 command, u32 result 4, u32 user 0x10, then the arguments: lengths, and secure addresses in the
 *                buffer }. 0x30 is the time in ms, 0x40 how long to wait after a wrong passcode
 *   1 enrol      { old handle 0x14, length 0x18, old passcode 0x1c, length 0x20, passcode 0x24, length 0x28, new handle 0x38,
 *                its length 0x3c, record 0x44 }
 *   2 verify     { challenge 0x18, handle 0x20, length 0x24, passcode 0x28, length 0x2c, token 0x38, length 0x3c, record 0x48 }
 *   the record   0x6c bytes, sealed: its count of wrong passcodes. Android keeps two copies in EFS; here it stays in memory
 */
#ifndef _HAKIOS_EXYNOS_TEE_BIO_H_
#define _HAKIOS_EXYNOS_TEE_BIO_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BIO_TCI_LEN             36u
#define BIO_TCI_COMMAND         0u
#define BIO_TCI_REQUEST         4u
#define BIO_TCI_ANSWERED        0x14u
#define BIO_TCI_ANSWER          0x18u
#define BIO_TCI_RETURN          0x20u

#define FP_BUFFER               0xff000u
#define FP_CMD_PREPARE          0x01u
#define FP_CMD_IDENTIFY_INIT    0x05u
#define FP_CMD_IDENTIFY_DO      0x06u
#define FP_CMD_ENROL_INIT       0x02u
#define FP_CMD_ENROL_DO         0x03u
#define FP_CMD_ENROL_FINAL      0x04u
#define FP_CMD_IDENTIFY_FINAL   0x07u
#define FP_CMD_CANCEL           0x0au
#define FP_CMD_CONTROL          0x0cu
#define FP_CMD_TOKEN            0x0du
#define FP_CMD_TYPE_CHECK       0x10u
#define FP_READER_ET510         4u
#define FP_OPCODE               8u              /* in a request */
#define FP_CALIBRATION          0xcu
#define FP_CALIBRATION_MAX      0xa000u
#define FP_CALIBRATION_LEN      0xa00cu
#define FP_PREPARE_BYTES        0xa010u
#define FP_USER                 0xcu
#define FP_USER_MAX             0x100u
#define FP_IDENTIFY_BYTES       0x3d9bdu
#define FP_IDENTIFY_DO_BYTES    12u             /* the rest stays as identify init left it, as Android's library does */
#define FP_IDENTIFY_TEMPLATES   0x10cu
#define FP_IDENTIFY_LENGTH      0x3d50cu
#define FP_IDENTIFY_ID          0x3d510u
#define FP_IDENTIFY_ID_LENGTH   0x3d910u
#define FP_IDENTIFY_ID_MAX      0x400u
#define FP_IDENTIFY_PATH        0x3d959u
#define FP_ENROL_BYTES          0x178u
#define FP_ENROL_FINGER         0x10cu
#define FP_ENROL_KIND           0x110u          /* 7, as Android's */
#define FP_ENROL_PATH           0x114u
#define FP_PATH_MAX             100u
#define FP_ENROL_PERCENT        0x10u           /* in enrol do's answer */
#define FP_TIMEOUT              8u              /* in an answer */
#define FP_FINAL_TIMEOUT        0x10u           /* but here in a final's */
#define FP_WHO                  0x14u           /* in identify do's answer: which enrolled finger it was, 0: none */
#define FP_ENROL_TEMPLATE       0x1cu           /* in enrol do's, when it says 100 % */
#define FP_ENROL_LENGTH         0x3d41cu
#define FP_TEMPLATE_MAX         0x3d400u
#define FP_CONTROL_DATA         0x10cu
#define FP_CONTROL_LENGTH       0xfa10cu
#define FP_CONTROL_MAX          0xfa000u
#define FP_CONTROL_BYTES        0xfa110u
#define FP_CONTROL_OUT          0xcu
#define FP_CONTROL_OUT_LENGTH   0xfa00cu        /* before the command: the room for the answer, or it returns FP_RET_NO_ROOM */
#define FP_OP_CHALLENGE         0x2bu
#define FP_OP_USER_ID           0x2du
#define FP_OP_SAVING            0x16u           /* 1: saving begins, 0: it is over. The value is where a length goes */
#define FP_CHALLENGE_LEN        8u
#define FP_USER_ID_ROOM         0xa000u         /* the least it takes, though the id is short */
#define FP_TOKEN_AT             4u
#define FP_TOKEN_OPCODE         0x49u
#define FP_TOKEN_BYTES          0x451u
#define FP_FIRST_SAVED          1u              /* prepare's first opcode with a saved calibration */
#define FP_FIRST_FRESH          2u              /* and without */
#define FP_RET_READER_FAILED    0x26u
#define FP_RET_CALIBRATION_HMAC 0x1cu
#define FP_RET_POOR             0x27u
#define FP_RET_NO_MATCH         0x20u
#define FP_RET_NOT_CLEAR        0x30u           /* something is on the reader while it is calibrated */
#define FP_RET_NO_ROOM          0x33u

#define GK_TCI_LEN              0x50u
#define GK_BUFFER               0x1400u
#define GK_CMD_ENROL            1u
#define GK_CMD_VERIFY           2u
#define GK_RESULT               4u
#define GK_RETRY_MS             0x40u
#define GK_OUT_LENGTH           0x3cu
#define GK_AT_HANDLE            0u              /* in the buffer, for verify */
#define GK_AT_RECORD            0x400u          /* and its copy after it */
#define GK_AT_PASSCODE          0x800u          /* verify's; enrol's old one */
#define GK_AT_NEW               0xc00u          /* enrol's passcode, verify's token */
#define GK_AT_NEW_HANDLE        0x1000u
#define GK_HANDLE_LEN           58u
#define GK_RECORD_LEN           0x6cu
#define GK_TOKEN_LEN            69u             /* { version, challenge 1, user 9, authenticator 17, kind 25, time 29, MAC 37 } */
#define GK_PASSCODE_MAX         64u

/* a wait for the reader's interrupt the application asks for is cut to this */
#define FP_WAIT_MAX_MS          10000u

enum fp_step {
	FP_STEP_DONE,           /* 0: the command is finished */
	FP_STEP_WAIT,           /* 3 (the finger away) and 4 (the finger, or the reader ready): the interrupt, at most timeout ms */
	FP_STEP_SLEEP,          /* 7 and 0x46: timeout ms */
	FP_STEP_RESET,          /* 8: the reader's reset pin, low and high */
	FP_STEP_POWER,          /* 9 and 0x3e: the reader's supply, off and on */
	FP_STEP_SLOW,           /* 0x29: the reader's own memory is read next, its SPI clock down to 4 MHz */
	FP_STEP_FAST,           /* 0x2a: that is done, the clock back at 12.5 MHz */
	FP_STEP_GO_ON,          /* 5 and 6 (the host's CPU speed), 0x3b, 0x3c, 0x3f (progress), 0x33, 0x44 and 0x47: nothing to do here */
	FP_STEP_UNKNOWN,        /* any other: stop */
};

static inline uint32_t
bio_get32(const uint8_t *buffer, uint32_t offset)
{
	uint32_t value;

	memcpy(&value, buffer + offset, sizeof(value));
	return value;
}

static inline void
bio_put32(uint8_t *buffer, uint32_t offset, uint32_t value)
{
	memcpy(buffer + offset, &value, sizeof(value));
}

/* The TCI for a command. The addresses are 32-bit: the secure OS's answer to MAP is. */
static inline void
bio_tci(uint8_t *tci, uint32_t command, uint32_t request, uint32_t answer)
{
	memset(tci, 0, BIO_TCI_LEN);
	bio_put32(tci, BIO_TCI_COMMAND, command);
	bio_put32(tci, BIO_TCI_REQUEST, request);
	bio_put32(tci, BIO_TCI_ANSWER, answer);
}

/* Whether the TCI holds an answer to the command; *code: what the application returned (0: ok). */
static inline bool
bio_answered(const uint8_t *tci, uint32_t command, uint32_t *code)
{
	*code = bio_get32(tci, BIO_TCI_RETURN);
	return bio_get32(tci, BIO_TCI_ANSWERED) == command;
}

/* A request with nothing but its command and, at 8, an opcode. The buffer's first `bytes` are cleared. */
static inline void
fp_request(uint8_t *buffer, uint32_t bytes, uint32_t command, uint32_t opcode)
{
	memset(buffer, 0, bytes);
	bio_put32(buffer, 0, command);
	bio_put32(buffer, FP_OPCODE, opcode);
}

/* A text into a field of `size`, with an end if there is room; the field is clear already. */
static inline void
bio_text(uint8_t *buffer, uint32_t offset, const char *text, uint32_t size)
{
	size_t length = strlen(text);

	memcpy(buffer + offset, text, length < size ? length : size);
}

static inline void
fp_request_control(uint8_t *buffer, uint32_t opcode, const char *user, uint32_t value)
{
	fp_request(buffer, FP_CONTROL_BYTES, FP_CMD_CONTROL, opcode);
	bio_text(buffer, FP_USER, user, FP_USER_MAX);
	bio_put32(buffer, FP_CONTROL_LENGTH, value);
}

static inline void
fp_request_token(uint8_t *buffer, const uint8_t *token)
{
	memset(buffer, 0, FP_TOKEN_BYTES);
	bio_put32(buffer, 0, FP_CMD_TOKEN);
	memcpy(buffer + FP_TOKEN_AT, token, GK_TOKEN_LEN);
	bio_put32(buffer, FP_TOKEN_OPCODE, 1);
}

static inline void
fp_request_enrol(uint8_t *buffer, uint32_t opcode, const char *user, uint32_t finger, const char *path)
{
	fp_request(buffer, FP_ENROL_BYTES, FP_CMD_ENROL_INIT, opcode);
	bio_text(buffer, FP_USER, user, FP_USER_MAX);
	bio_put32(buffer, FP_ENROL_FINGER, finger);
	bio_put32(buffer, FP_ENROL_KIND, 7);
	bio_text(buffer, FP_ENROL_PATH, path, FP_PATH_MAX);
}

/* identify init with one enrolled finger. A length too large for its field is sent as nothing there. */
static inline void
fp_request_identify(uint8_t *buffer, uint32_t opcode, const char *user, const char *path, const uint8_t *template, uint32_t length,
    const uint8_t *id, uint32_t id_length)
{
	fp_request(buffer, FP_IDENTIFY_BYTES, FP_CMD_IDENTIFY_INIT, opcode);
	bio_text(buffer, FP_USER, user, FP_USER_MAX);
	if (length <= FP_TEMPLATE_MAX) {
		memcpy(buffer + FP_IDENTIFY_TEMPLATES, template, length);
		bio_put32(buffer, FP_IDENTIFY_LENGTH, length);
	}
	if (id_length <= FP_IDENTIFY_ID_MAX) {
		memcpy(buffer + FP_IDENTIFY_ID, id, id_length);
		bio_put32(buffer, FP_IDENTIFY_ID_LENGTH, id_length);
	}
	bio_text(buffer, FP_IDENTIFY_PATH, path, FP_PATH_MAX);
}

/* The gatekeeper's requests: the TCI and the buffer, which is at `secure` for it. The passcode is at most GK_PASSCODE_MAX. */
static inline void
gk_request(uint8_t *tci, uint8_t *buffer, uint32_t command, uint32_t user, uint64_t ms)
{
	memset(tci, 0, GK_TCI_LEN);
	memset(buffer, 0, GK_BUFFER);
	bio_put32(tci, 0, command);
	bio_put32(tci, 0x10, user);
	memcpy(tci + 0x30, &ms, sizeof(ms));
}

static inline void
gk_request_enrol(uint8_t *tci, uint8_t *buffer, uint32_t secure, uint32_t user, uint64_t ms, const uint8_t *passcode, uint32_t length)
{
	gk_request(tci, buffer, GK_CMD_ENROL, user, ms);
	bio_put32(tci, 0x14, secure);
	bio_put32(tci, 0x1c, secure + GK_AT_PASSCODE);
	bio_put32(tci, 0x24, secure + GK_AT_NEW);
	bio_put32(tci, 0x28, length);
	bio_put32(tci, 0x38, secure + GK_AT_NEW_HANDLE);
	bio_put32(tci, 0x44, secure + GK_AT_RECORD);
	memcpy(buffer + GK_AT_NEW, passcode, length);
}

static inline void
gk_request_verify(uint8_t *tci, uint8_t *buffer, uint32_t secure, uint32_t user, uint64_t ms, const uint8_t *passcode, uint32_t length,
    uint64_t challenge, const uint8_t *handle, const uint8_t *record)
{
	gk_request(tci, buffer, GK_CMD_VERIFY, user, ms);
	memcpy(tci + 0x18, &challenge, sizeof(challenge));
	bio_put32(tci, 0x20, secure + GK_AT_HANDLE);
	bio_put32(tci, 0x24, GK_HANDLE_LEN);
	bio_put32(tci, 0x28, secure + GK_AT_PASSCODE);
	bio_put32(tci, 0x2c, length);
	bio_put32(tci, 0x38, secure + GK_AT_NEW);
	bio_put32(tci, GK_OUT_LENGTH, GK_TOKEN_LEN);
	bio_put32(tci, 0x48, secure + GK_AT_RECORD);
	memcpy(buffer + GK_AT_HANDLE, handle, GK_HANDLE_LEN);
	memcpy(buffer + GK_AT_RECORD, record, GK_RECORD_LEN);
	memcpy(buffer + GK_AT_RECORD + GK_RECORD_LEN, record, GK_RECORD_LEN);
	memcpy(buffer + GK_AT_PASSCODE, passcode, length);
}

/* Whether an answer says that the reader now looks for a finger, however long it takes */
static inline bool
fp_waits_for_finger(uint32_t opcode, uint32_t timeout)
{
	return opcode == 4 && timeout == ~0u;
}

static inline void
fp_request_type(uint8_t *buffer, uint32_t reader)
{
	memset(buffer, 0, 16);
	bio_put32(buffer, 0, FP_CMD_TYPE_CHECK);
	bio_put32(buffer, 4, reader);
}

/* What an answer's opcode asks for. *ms: how long, for the two that wait; a wait for "ever" or too long is cut. */
static inline enum fp_step
fp_step_of(uint32_t opcode, uint32_t timeout, uint32_t *ms)
{
	*ms = timeout > FP_WAIT_MAX_MS ? FP_WAIT_MAX_MS : timeout;
	switch (opcode) {
	case 0:
		return FP_STEP_DONE;
	case 3:
	case 4:
		return FP_STEP_WAIT;
	case 7:
	case 0x46:
		return FP_STEP_SLEEP;
	case 8:
		return FP_STEP_RESET;
	case 9:
	case 0x3e:
		return FP_STEP_POWER;
	case 0x29:
		return FP_STEP_SLOW;
	case 0x2a:
		return FP_STEP_FAST;
	case 5:
	case 6:
	case 0x33:
	case 0x3b:
	case 0x3c:
	case 0x3f:
	case 0x44:
	case 0x47:
		return FP_STEP_GO_ON;
	default:
		return FP_STEP_UNKNOWN;
	}
}

/* The opcode of prepare's next request: 4 and 0x28 go back as they came, anything else starts from the first again. */
static inline uint32_t
fp_prepare_next(uint32_t opcode, uint32_t first)
{
	return opcode == 4 || opcode == 0x28 ? opcode : first;
}

/* A thing the application sealed: `length` if it is whole (its first word, big-endian, plus 0x74), else 0. */
static inline uint32_t
fp_sealed(const uint8_t *c, uint32_t length, uint32_t max)
{
	if (length < 0x74 || length > max) {
		return 0;
	}
	return (((uint32_t)c[0] << 24) | ((uint32_t)c[1] << 16) | ((uint32_t)c[2] << 8) | c[3]) == length - 0x74 ? length : 0;
}

/* The calibration in prepare's answer, and the template in the last enrol do's: the length, 0 if there is no whole one. */
static inline uint32_t
fp_calibration(const uint8_t *answer)
{
	return fp_sealed(answer + FP_CALIBRATION, bio_get32(answer, FP_CALIBRATION_LEN), FP_CALIBRATION_MAX);
}

static inline uint32_t
fp_template(const uint8_t *answer)
{
	return fp_sealed(answer + FP_ENROL_TEMPLATE, bio_get32(answer, FP_ENROL_LENGTH), FP_TEMPLATE_MAX);
}

/* The challenge in control's answer, as Android gives it to the gatekeeper. False: it is not there. */
static inline bool
fp_challenge(const uint8_t *answer, uint64_t *challenge)
{
	*challenge = 0;
	for (uint32_t i = 0; i < 8; i++) {
		*challenge = *challenge << 8 | answer[FP_CONTROL_OUT + i];
	}
	return bio_get32(answer, FP_CONTROL_OUT_LENGTH) == FP_CHALLENGE_LEN && *challenge != 0;
}

/*
 * A buffer as the secure OS's page tables, 64-bit entries of 4 KB pages (Samsung's GPL driver, MobiCoreDriver/mmu.c). Up to
 * 1 MB: one table of 256 entries (WSM_L2). Above: a page of one entry that maps a page of up to 512 plain physical addresses,
 * each of one such table (WSM_L1). page_of(context, i): the physical address of the buffer's page i, 0 if there is none.
 */
#define TABLE_PAGE              4096u
#define TABLE_ENTRIES           256u
#define TABLE_WSM_L2            2u
#define TABLE_WSM_L1            3u

struct bio_tables {
	uint64_t *top;                  /* one page: the entry for `list` */
	uint64_t *list;                 /* one page: the tables' physical addresses */
	uint64_t *tables;               /* `count` pages, one after another */
	uint32_t count;
};

/* False if the buffer does not fit or a page has no address. *type and *table: which of the three pages the secure OS gets. */
static inline bool
bio_tables_fill(const struct bio_tables *t, uint32_t pages, uint64_t flags, uint64_t (*page_of)(const void *, uint32_t),
    const void *context, uint64_t (*address_of)(const uint64_t *), uint32_t *type, const uint64_t **table)
{
	uint32_t needed = (pages + TABLE_ENTRIES - 1) / TABLE_ENTRIES;

	if (pages == 0 || needed > t->count || needed > TABLE_PAGE / sizeof(uint64_t)) {
		return false;
	}
	memset(t->tables, 0, (size_t)needed * TABLE_PAGE);
	for (uint32_t i = 0; i < pages; i++) {
		uint64_t pa = page_of(context, i);

		if (pa == 0 || (pa & (TABLE_PAGE - 1)) != 0) {
			return false;
		}
		t->tables[(i / TABLE_ENTRIES) * (TABLE_PAGE / sizeof(uint64_t)) + i % TABLE_ENTRIES] = pa | flags;
	}
	if (needed == 1) {
		*type = TABLE_WSM_L2;
		*table = t->tables;
		return true;
	}
	memset(t->list, 0, TABLE_PAGE);
	memset(t->top, 0, TABLE_PAGE);
	for (uint32_t i = 0; i < needed; i++) {
		uint64_t pa = address_of(t->tables + i * (TABLE_PAGE / sizeof(uint64_t)));

		if (pa == 0 || (pa & (TABLE_PAGE - 1)) != 0) {
			return false;
		}
		t->list[i] = pa;
	}
	t->top[0] = address_of(t->list) | flags;
	*type = TABLE_WSM_L1;
	*table = t->top;
	return true;
}

#endif /* _HAKIOS_EXYNOS_TEE_BIO_H_ */

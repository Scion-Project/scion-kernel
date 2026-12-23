/* SPDX-License-Identifier: MIT-0 */
/*
 * sit_internal.h: what the four files of the SIT client share: sit_client.c (asking, what the user wants), sit_start.c (the start
 * and the data contexts), sit_calls.c, sit_heard.c (what the modem says). sit_client.h is for everybody else.
 */
#ifndef SCION_SIT_INTERNAL_H
#define SCION_SIT_INTERNAL_H

#include "sit_client.h"

#define SEC                     1000u
#define ANSWER_MS               (30u * SEC)
#define DATA_MS                 (45u * SEC)     /* a context: the network has a word in it */
#define TEXT_MS                 (90u * SEC)
#define DIAL_MS                 (8u * SEC)
#define DOUBT_MS                (12u * SEC)     /* a call nobody has said anything about since it was dialled or hung up */
#define QUIET_MS                (3u * SEC)
#define QUIET_MOST_MS           (20u * SEC)
#define SEARCH_LOOK_MS          (5u * SEC)
#define LOOK_MS                 (30u * SEC)
#define AGAIN_MS                (10u * SEC)     /* the first wait after a refusal; each one after it twice as long */
#define TRIES                   5u

enum {
	LOOK_READY = 1u << 0, LOOK_CARD = 1u << 1, LOOK_VOICE = 1u << 2, LOOK_PACKET = 1u << 3, LOOK_OPERATOR = 1u << 4, LOOK_SIGNAL = 1u << 5,
	LOOK_CALLS = 1u << 6, LOOK_DATA = 1u << 7,
};
#define LOOK_NETWORK            (LOOK_VOICE | LOOK_PACKET | LOOK_OPERATOR | LOOK_SIGNAL)

enum step {
	STEP_CARD, STEP_ATTACH, STEP_PROFILE, STEP_5G, STEP_RADIO, STEP_REGISTER, STEP_ALLOW, STEP_ALLOW2, STEP_QUIET, STEP_DATA,
	STEP_IMS_START, STEP_IMS_DATA, STEP_IMS_MENU, STEP_IMS_MENU2, STEP_IMS_TELL, STEP_DONE,
};

void sitc_say(struct sit_client *c, const char *format, ...) __attribute__((format(printf, 2, 3)));
void sitc_changed(struct sit_client *c);
bool sitc_open_question(const struct sit_client *c, uint16_t what);
bool sitc_ask(struct sit_client *c, uint16_t what, uint32_t n, enum sit_why why, uint8_t about, uint32_t wait);
bool sitc_ask_byte(struct sit_client *c, uint16_t what, uint32_t value, uint32_t n, enum sit_why why);
struct sit_line *sitc_line_of(struct sit_client *c, uint8_t id);
struct sit_line *sitc_new_line(struct sit_client *c, bool outgoing, bool ims);
uint32_t sitc_live_lines(const struct sit_client *c);
void sitc_line_ended(struct sit_client *c, struct sit_line *l, enum phone_call_end end);
enum phone_result sitc_end_line(struct sit_client *c, struct sit_line *l);
void sitc_line_rings(struct sit_client *c, const struct sit_call *k, bool ims);
void sitc_heard_ims_call(struct sit_client *c, const struct sit_message *m);
void sitc_heard_calls(struct sit_client *c, const struct sit_message *m, bool check);
void sitc_doubt(struct sit_client *c);
bool sitc_registered(const struct sit_client *c);
void sitc_restart_steps(struct sit_client *c, uint8_t step);
void sitc_advance(struct sit_client *c);
void sitc_heard_contexts(struct sit_client *c, const uint8_t *p, uint32_t n);
void sitc_step_answered(struct sit_client *c, const struct sit_ask *a, int error, const struct sit_message *m);
void sitc_forget(struct sit_client *c);
void sitc_text_out(struct sit_client *c);
void sitc_heard(void *b, const uint8_t *message, uint32_t n, uint64_t now);
void sitc_modem(void *b, bool here, uint64_t now);
void sitc_tick(void *b, uint64_t now);

#endif /* SCION_SIT_INTERNAL_H */

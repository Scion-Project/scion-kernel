/* SPDX-License-Identifier: MIT-0 */
/* phone_service_internal.h: what phone_service.c and phone_texts.c share */
#ifndef SCION_PHONE_SERVICE_INTERNAL_H
#define SCION_PHONE_SERVICE_INTERNAL_H

#include "phone_service.h"

void phones_say(struct phone_service *s, const char *format, ...) __attribute__((format(printf, 2, 3)));
void phones_tell(struct phone_service *s, uint8_t whom, const char *line);
bool phones_anybody(const struct phone_service *s, uint8_t what);
void phones_hex(char *out, const char *text);
bool phones_unhex(char *out, uint32_t room, const char *hex);

bool phones_text_came(void *arg, const uint8_t *pdu, uint32_t n);
void phones_text_sent(void *arg, uint32_t tag, enum phone_result r, uint32_t cause, uint8_t reference);
void phones_text_to_send(struct phone_service *s, uint32_t client, uint32_t tag, const char *number, const char *hex);
void phones_text_taken(struct phone_service *s, uint32_t id);
void phones_texts_again(struct phone_service *s);
void phones_texts_gone(struct phone_service *s, uint32_t client);
void phones_texts_tick(struct phone_service *s);

#endif /* SCION_PHONE_SERVICE_INTERNAL_H */

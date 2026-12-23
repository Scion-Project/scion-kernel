/* SPDX-License-Identifier: MIT-0 */
/* sit_calls_test.c: the SIT client's calls and texts. See sit_test.c */
#include "sit_host.h"

/* ---- calls ---- */

void
test_calls(void)
{
	uint8_t id = 0, two = 0;

	begin_ready("a call out");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK && id != 0);
	CHECK(host.last.state == PHONE_CALL_DIALING && host.last.outgoing && strcmp(host.last.number, CALLED) == 0);
	CHECK(strcmp(modem.last_number, CALLED) == 0);
	CHECK(sit_backend.dial(&client, CALLED, &two, now) == PHONE_NOT_NOW);
	CHECK(sit_backend.tone(&client, id, '5', now) == PHONE_NOT_NOW);
	run(2000);
	CHECK(host.last.state == PHONE_CALL_ALERTING);
	modem_call_state(&modem, 1, 0, 0);
	run(1000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE);
	CHECK(sit_backend.radio(&client, false, now) == PHONE_NOT_NOW);
	CHECK(sit_backend.tone(&client, id, '#', now) == PHONE_OK && modem.asked[0xd0a] == 1);
	CHECK(sit_backend.tone(&client, id, 'x', now) == PHONE_BAD && sit_backend.tone(&client, 77, '1', now) == PHONE_BAD);
	run(600000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && host.ends == 0 && modem.asked[0xd03] == 0);
	CHECK(sit_backend.call(&client, 0) != NULL && sit_backend.call(&client, 1) == NULL);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK && sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL && modem.asked[0xd03] == 1 && sit_backend.call(&client, 0) == NULL);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_BAD);
	look_at();

	begin_ready("a call out that the other side ends, and a busy one");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(1500);
	modem_call_state(&modem, 1, 0, 0);
	run(100);
	modem_call_state(&modem, 1, 6, 16);
	run(100);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL);
	CHECK(sit_backend.dial(&client, CALLED, &two, now) == PHONE_OK && two != id);
	run(1500);
	modem_call_state(&modem, 2, 6, 17);
	run(100);
	CHECK(host.ends == 2 && host.ended.end == PHONE_END_FAILED);
	look_at();

	begin_ready("numbers that are not dialled");
	{
		static const char *const never[] = { "112", "911", "+112", "999", "000", "08", "110", "118", "119", "7", "100", "113", "190", "1122", "10111", "+10177" };
		static const char *const bad[] = { "", "+", "*21*5550100#", "#06#", "12a4", "1234 5678", "123456789012345678901", "tel:5550100", "+49+1" };

		for (unsigned i = 0; i < sizeof(never) / sizeof(never[0]); i++) {
			CHECK(sit_backend.dial(&client, never[i], &id, now) == PHONE_EMERGENCY);
		}
		for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			CHECK(sit_backend.dial(&client, bad[i], &id, now) == PHONE_BAD);
		}
		CHECK(modem.asked[0xd00] == 0 && modem.asked[1] == 0 && host.calls_said == 0);
	}
	look_at();

	begin_ready("a call in, answered");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && !host.last.outgoing && strcmp(host.last.number, CALLER) == 0);
	id = host.last.id;
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK && sit_backend.answer(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && modem.asked[0xd02] == 1);
	run(60000);
	CHECK(host.ends == 0);
	modem_call_state(&modem, 7, 6, 16);
	run(100);
	CHECK(host.ends == 1 && host.ended.id == id);
	look_at();

	begin_ready("a call in, refused; one that gives up; one with a name for a number; one that hides it");
	modem_ring(&modem, 7, "sip:" CALLER "@ims.test;user=phone", true);
	run(100);
	CHECK(strcmp(host.last.number, CALLER) == 0 && sit_backend.hang_up(&client, host.last.id, now) == PHONE_OK);
	run(500);
	CHECK(host.ends == 1 && modem.calls[0].id == 0);
	modem_ring(&modem, 8, "Anonymous", true);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && host.last.number[0] == 0);
	modem_call_state(&modem, 8, 6, 16);
	run(100);
	CHECK(host.ends == 2);
	modem_ring(&modem, 9, "", true);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && host.last.number[0] == 0);
	modem_call_state(&modem, 9, 6, 16);
	run(100);
	modem_ring(&modem, 10, "1234567890123456789012345678901234567890123456789012345", true);
	run(100);
	CHECK(host.last.number[0] == 0);
	look_at();

	begin_ready("a second call while one is there: refused or waited for");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	id = host.last.id;
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK);
	run(500);
	modem_ring(&modem, 8, CALLED, true);
	run(100);
	two = host.last.id;
	CHECK(two != id && host.last.state == PHONE_CALL_WAITING);
	CHECK(sit_backend.answer(&client, two, now) == PHONE_NOT_NOW);
	CHECK(sit_backend.mute(&client, true, now) == PHONE_OK && modem.muted);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(500);
	CHECK(host.ended.id == id && host.last.id == two && host.last.state == PHONE_CALL_INCOMING);
	CHECK(sit_backend.answer(&client, two, now) == PHONE_OK);
	run(500);
	CHECK(host.last.id == two && host.last.state == PHONE_CALL_ACTIVE && modem.muted);
	CHECK(sit_backend.hang_up(&client, two, now) == PHONE_OK);
	run(500);
	CHECK(!modem.muted && sit_backend.mute(&client, true, now) == PHONE_NOT_NOW);
	look_at();

	begin_ready("two ring at once: answered when it is sure which");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	id = host.last.id;
	modem_ring(&modem, 8, CALLED, true);
	run(100);
	two = host.last.id;
	CHECK(sit_backend.answer(&client, id, now) == PHONE_NOT_NOW && modem.asked[0xd02] == 0);
	CHECK(sit_backend.hang_up(&client, two, now) == PHONE_OK);
	run(500);
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK);
	run(500);
	CHECK(host.last.id == id && host.last.state == PHONE_CALL_ACTIVE);
	look_at();

	begin("circuit calls");
	config.ims = false;
	modem.circuit = true;
	power_on();
	run(30000);
	CHECK(sit_backend.dial(&client, "5550100", &id, now) == PHONE_OK);
	run(2000);
	CHECK(host.last.state == PHONE_CALL_ALERTING && modem.asked[1] == 1);
	CHECK(sit_backend.tone(&client, id, '1', now) == PHONE_NOT_NOW);
	modem_call_state(&modem, 1, 0, 0);
	run(200);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && sit_backend.tone(&client, id, '1', now) == PHONE_UNSUPPORTED);
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(500);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL);
	modem_ring(&modem, 4, CALLER, false);
	run(200);
	CHECK(host.last.state == PHONE_CALL_INCOMING && strcmp(host.last.number, CALLER) == 0);
	CHECK(sit_backend.answer(&client, host.last.id, now) == PHONE_OK);
	run(500);
	CHECK(host.last.state == PHONE_CALL_ACTIVE && modem.asked[4] == 1);
	modem_call_state(&modem, 4, 6, 0);
	run(500);
	CHECK(host.ends == 2 && host.ended.end == PHONE_END_NORMAL);
	look_at();
}

/* a call nobody can end is the worst that can happen here: it hears */
void
test_call_faults(void)
{
	uint8_t id;

	begin_ready("dialling refused");
	modem.faults[0] = (struct fault){ REFUSE, 0x0d00, 2, 1 };
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(1000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_FAILED && modem.asked[0xd00] == 1);
	look_at();

	begin_ready("dialled, said yes, and nothing happens");
	modem.faults[0] = (struct fault){ BUT_DO_NOT, 0x0d00, 0, 1 };
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 1 && modem.asked[0xd00] == 1 && modem.radio);
	look_at();

	begin_ready("the answer to the dialling is lost, the call is there");
	modem.faults[0] = (struct fault){ LOSE, 0x0d00, 0, 1 };
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 0 && host.last.state == PHONE_CALL_ALERTING && modem.asked[0xd00] == 1);
	look_at();

	begin_ready("hung up before the modem has a number for it");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK && sit_backend.hang_up(&client, id, now) == PHONE_OK);
	CHECK(modem.asked[0xd03] == 0);
	run(5000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_NORMAL && modem.calls[0].id == 0);
	run(60000);
	/* (its "it rings" comes after its end: taken for a call nobody knows, refused, not in the list. Not a reason for the radio) */
	CHECK(modem.asked[0xd03] == 2 && modem.radio && sit_backend.call(&client, 0) == NULL);
	look_at();

	begin_ready("a hang-up whose answer is lost");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(2000);
	modem.faults[0] = (struct fault){ LOSE, 0x0d03, 0, 1 };
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 1 && modem.radio);
	look_at();

	begin_ready("a hang-up that does nothing, once");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(2000);
	modem.faults[0] = (struct fault){ BUT_DO_NOT, 0x0d03, 0, 1 };
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(30000);
	CHECK(host.ends == 1 && modem.asked[0xd03] == 2 && modem.radio && modem.calls[0].id == 0);
	look_at();

	begin_ready("a hang-up that never does anything: the radio goes off");
	CHECK(sit_backend.dial(&client, CALLED, &id, now) == PHONE_OK);
	run(2000);
	modem.faults[0] = (struct fault){ BUT_DO_NOT, 0x0d03, 0, 1000 };
	CHECK(sit_backend.hang_up(&client, id, now) == PHONE_OK);
	run(60000);
	CHECK(host.ends == 1 && host.ended.end == PHONE_END_LOST && !modem.radio && modem.calls[0].id == 0);
	look_at();

	begin_ready("answering refused");
	modem_ring(&modem, 7, CALLER, true);
	run(100);
	id = host.last.id;
	modem.faults[0] = (struct fault){ REFUSE, 0x0d02, 2, 1 };
	CHECK(sit_backend.answer(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.ends == 0 && sit_backend.answer(&client, id, now) == PHONE_OK);
	run(1000);
	CHECK(host.last.state == PHONE_CALL_ACTIVE);
	look_at();

	begin_ready("a call that rings on after its ring was lost");
	modem_ring(&modem, 7, CALLER, true);
	memset(modem.out, 0, sizeof(modem.out));
	modem_call_state(&modem, 7, 4, 0);
	run(100);
	CHECK(host.last.state == PHONE_CALL_INCOMING && host.last.number[0] == 0);
	look_at();

	begin_ready("an active call nobody here knows");
	modem.calls[0] = (struct modem_call){ .id = 5, .state = 0, .ims = true };
	modem_call_state(&modem, 5, 0, 0);
	run(2000);
	CHECK(modem.calls[0].id == 0 && modem.asked[0xd03] == 1);
	look_at();

	begin_ready("more calls than there is room for");
	for (uint8_t i = 1; i <= 8; i++) {
		modem_ring(&modem, i, CALLER, true);
	}
	run(500);
	CHECK(sit_backend.call(&client, PHONE_CALLS - 1) != NULL && sit_backend.call(&client, PHONE_CALLS) == NULL);
	look_at();
}

/* ---- texts ---- */

void
test_texts(void)
{
	for (unsigned ims = 0; ims < 2; ims++) {
		uint32_t sends = ims ? 0xd1b : 0x100;

		begin(ims ? "texts over IMS" : "texts the old way");
		config.ims = ims != 0;
		modem.circuit = !ims;
		power_on();
		run(30000);
		CHECK(sit_backend.send_text(&client, 41, a_text, sizeof(a_text), now) == PHONE_OK);
		CHECK(sit_backend.send_text(&client, 42, a_text, sizeof(a_text), now) == PHONE_NOT_NOW);
		run(3000);
		CHECK(host.sent == 1 && host.tag == 41 && host.sent_result == PHONE_OK && host.reference == 0x2a && modem.asked[sends] == 1);
		CHECK(modem.last_text[0] == sizeof(a_text) && memcmp(modem.last_text + 1, a_text, sizeof(a_text)) == 0);
		CHECK(sit_backend.send_text(&client, 43, a_text, 4, now) == PHONE_BAD && sit_backend.send_text(&client, 43, a_text, 177, now) == PHONE_BAD);
		modem.text_cause = 38;
		CHECK(sit_backend.send_text(&client, 43, a_text, sizeof(a_text), now) == PHONE_OK);
		run(3000);
		CHECK(host.sent == 2 && host.sent_result == PHONE_REFUSED && host.cause == 38 && modem.asked[0x108] == 1);
		modem.faults[0] = (struct fault){ LOSE, (uint16_t)(ims ? 0x0d1b : 0x0100), 0, 1 };
		CHECK(sit_backend.send_text(&client, 44, a_text, sizeof(a_text), now) == PHONE_OK);
		run(200000);
		CHECK(host.sent == 3 && host.sent_result == PHONE_UNCERTAIN && modem.asked[sends] == 3);
		modem.text_cause = 0;
		modem.faults[0] = (struct fault){ SHORT, (uint16_t)(ims ? 0x0d1b : 0x0100), 100, 1 };
		CHECK(sit_backend.send_text(&client, 45, a_text, sizeof(a_text), now) == PHONE_OK);
		run(3000);
		CHECK(host.sent == 4 && host.sent_result == PHONE_UNCERTAIN && modem.asked[sends] == 4);

		modem_text(&modem, ims ? 0x0d1e : 0x010c, 0x77, a_pdu, sizeof(a_pdu));
		run(200);
		CHECK(host.texts == 1 && host.text_n == sizeof(a_pdu) && memcmp(host.text, a_pdu, sizeof(a_pdu)) == 0);
		CHECK(modem.acks == 1 && modem.last_ack == 1 && modem.last_ack_reference == 0x77 && modem.asked[ims ? 0xd1d : 0x102] == 1);
		modem_text(&modem, ims ? 0x0d20 : 0x010d, 0x78, a_pdu, sizeof(a_pdu));
		run(200);
		CHECK(host.texts == 2 && modem.acks == 2);
		host.disk_full = true;
		modem_text(&modem, ims ? 0x0d1e : 0x010c, 0x79, a_pdu, sizeof(a_pdu));
		run(200);
		CHECK(host.texts == 2 && modem.acks == 3 && modem.last_ack == 0);
		host.disk_full = false;
		modem_say(&modem, ims ? 0x0d1e : 0x010c, "\x79\x20\x07\x91", 4, 1);        /* cut short */
		run(200);
		CHECK(host.texts == 2 && modem.acks == 4 && modem.last_ack == 0);
		look_at();
	}

	begin_ready("no service centre");
	modem.faults[0] = (struct fault){ REFUSE, 0x0108, 2, 1 };
	CHECK(sit_backend.send_text(&client, 1, a_text, sizeof(a_text), now) == PHONE_OK);
	run(1000);
	CHECK(host.sent == 1 && host.sent_result == PHONE_REFUSED && modem.asked[0xd1b] == 0);
	look_at();
}

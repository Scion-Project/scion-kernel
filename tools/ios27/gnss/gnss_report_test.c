/*
 * SPDX-License-Identifier: MIT-0
 * gnss_report_test: host test of gnss_report.h (run by gnss-report-test.sh, which also puts faults into a copy of the
 * header and checks that each is caught). Sentences are synthetic with their checksums computed here; positions in
 * them are made-up values (0000.000,N,00000.000,E) and the test also checks that none of their fields lands anywhere.
 */
#include "gnss_report.h"
#include <stdio.h>

static int fails, checks;
#define CHECK(what, cond) do { checks++; if (!(cond)) { fails++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static const char *
sum(const char *body)   /* "$GPGGA,..." -> "$GPGGA,...*hh" */
{
	static char out[8][300];
	static int k;
	unsigned x = 0;
	char *o = out[k++ & 7];

	for (const char *p = body + 1; *p; p++) x ^= (unsigned char)*p;
	snprintf(o, 300, "%s*%02X", body, x);
	return o;
}

int
main(void)
{
	struct gr_state s;
	char buf[300];

	gr_reset(&s);
	CHECK("reset: stage 0", gr_stage(&s) == 0);
	CHECK("reset: best C/N0 none", s.best_cn0 == -1);

	/* checksums */
	CHECK("checksum right", gr_nmea_checksum_ok(sum("$GPGGA,,,,,,0,00,99.9,,,,,,")));
	CHECK("checksum wrong", !gr_nmea_checksum_ok("$GPGGA,,,,,,0,00,99.9,,,,,,*00"));
	CHECK("checksum missing", !gr_nmea_checksum_ok("$GPGGA,,,,,,0,00,99.9,,,,,,"));
	CHECK("checksum one digit", !gr_nmea_checksum_ok("$GPGGA,1*5"));
	for (int d = 0; d < 95 * 95; d++) {     /* a body whose XOR is < 16: its one-digit "*h" is still refused */
		char b[40], t[48];
		unsigned x = 0;

		snprintf(b, sizeof(b), "$GPTXT,%c%c", 0x21 + d / 95, 0x21 + d % 95);
		for (const char *p = b + 1; *p; p++) x ^= (unsigned char)*p;
		if (x >= 16) continue;
		snprintf(t, sizeof(t), "%s*%X", b, x);
		CHECK("checksum: one hex digit refused even when it is the value", !gr_nmea_checksum_ok(t));
		snprintf(t, sizeof(t), "%s*0%02X", b, x);
		CHECK("checksum: three hex digits refused even when they are the value", !gr_nmea_checksum_ok(t));
		snprintf(t, sizeof(t), "%s*%02X", b, x);
		CHECK("  ... and two digits taken", gr_nmea_checksum_ok(t));
		break;
	}
	CHECK("not a sentence", gr_nmea(&s, "GPGGA,1") == 0 && s.sentences == 0);
	CHECK("bad checksum counted, not taken", gr_nmea(&s, "$GPGGA,,,,,,1,05,1.0,,,,,,*00") == -1 && s.bad_checksum == 1 && s.gga == 0);

	/* no fix: the receiver talking with nothing */
	CHECK("GGA no fix taken", gr_nmea(&s, sum("$GPGGA,,,,,,0,00,99.9,,,,,,")) == 1);
	CHECK("GGA no fix: quality 0, 0 used", s.fix_quality == 0 && s.sats_used == 0 && s.gga == 1 && s.gga_fix == 0);
	CHECK("GSA none", gr_nmea(&s, sum("$GPGSA,A,1,,,,,,,,,,,,,99.9,99.9,99.9")) == 1 && s.fix_dim == 1);
	CHECK("RMC void", gr_nmea(&s, sum("$GPRMC,,V,,,,,,,,,,N")) == 1 && s.rmc == 1 && s.rmc_valid == 0);
	CHECK("NMEA alone with no fix: stage 1", gr_stage(&s) == 1);
	CHECK("GSV 0 in view", gr_nmea(&s, sum("$GPGSV,1,1,00")) == 1 && s.in_view[GR_GPS] == 0 && s.best_cn0 == -1);
	CHECK("GSV in view without C/N0", gr_nmea(&s, sum("$GPGSV,1,1,02,01,40,083,,02,17,308,")) == 1 && s.in_view[GR_GPS] == 2);
	CHECK("  ... is not stage 4 (nothing heard)", gr_stage(&s) == 1);
	CHECK("RMC with no status is not valid", gr_nmea(&s, sum("$GPRMC,,,,,,,,,,,,N")) == 1 && s.rmc_valid == 0);
	CHECK("unknown sentence not counted", gr_nmea(&s, sum("$GPVTG,,T,,M,,N,,K,N")) == 0);
	CHECK("unknown talker ignored", gr_nmea(&s, sum("$PGLOR,1,FIX,1.0")) == 0);
	CHECK("sentences counted", s.sentences == 6);

	/* satellites in view, then a fix */
	CHECK("GSV with C/N0", gr_nmea(&s, sum("$GPGSV,2,1,07,01,40,083,33,02,17,308,,03,07,344,41,04,22,228,44")) == 1);
	CHECK("GSV: 7 in view, best 44 (the 4th satellite)", s.in_view[GR_GPS] == 7 && s.best_cn0 == 44);
	CHECK("GSV GLONASS", gr_nmea(&s, sum("$GLGSV,1,1,02,65,40,083,29,66,17,308,")) == 1 && s.in_view[GR_GLO] == 2);
	CHECK("GSV C/N0 >= 100 ignored", gr_nmea(&s, sum("$GAGSV,1,1,01,01,40,083,120")) == 1 && s.best_cn0 == 44);
	CHECK("in view: stage 4", gr_stage(&s) == 4);
	CHECK("GGA fix", gr_nmea(&s, sum("$GPGGA,120000.00,0000.000,N,00000.000,E,1,06,1.4,10.0,M,0.0,M,,")) == 1);
	CHECK("GGA fix: quality 1, 6 used, HDOP 1.4", s.fix_quality == 1 && s.sats_used == 6 && s.hdop > 1.39 && s.hdop < 1.41);
	CHECK("first fix sentence number", s.first_fix_sentence == s.sentences && s.gga_fix == 1);
	CHECK("GN talker counts", gr_nmea(&s, sum("$GNGSA,A,3,01,03,,,,,,,,,,,2.0,1.4,1.5")) == 1 && s.fix_dim == 3);
	CHECK("RMC valid", gr_nmea(&s, sum("$GPRMC,120000.00,A,0000.000,N,00000.000,E,0.0,0.0,010127,,,A")) == 1 && s.rmc_valid == 1);
	CHECK("fix: stage 5", gr_stage(&s) == 5);
	CHECK("first fix stays the first", gr_nmea(&s, sum("$GPGGA,120001.00,0000.000,N,00000.000,E,1,07,1.2,10.0,M,0.0,M,,")) == 1 &&
	    s.first_fix_sentence != s.sentences && s.sats_used == 7);

	/* the hub's text */
	gr_reset(&s);
	CHECK("search table GPS", gr_text(&s, "GPS, 0, 0.000, 0, 0.000, 55, 0, 0") == 1);
	CHECK("  0/55, one table", s.det[GR_GPS] == 0 && s.att[GR_GPS] == 55 && s.tables == 1);
	CHECK("table alone: stage 1", gr_stage(&s) == 1);
	CHECK("search table GLNS adds", gr_text(&s, " GLNS, 2, 3.0, 0, 0.0, 64, 0, 0") == 1 && s.det[GR_GLO] == 2 && s.att[GR_GLO] == 64);
	CHECK("GLNS does not count as a GPS table", s.tables == 1);
	CHECK("detections: stage 2", gr_stage(&s) == 2);
	CHECK("valid PR: stage 3", gr_text(&s, "GPS, 9, 20.0, 1, 2.0, 45, 4, 3") == 1 && s.valid_pr[GR_GPS] == 4 && gr_stage(&s) == 3);
	CHECK("tables accumulate", s.tables == 2 && s.det[GR_GPS] == 9 && s.att[GR_GPS] == 100);
	CHECK("negative values refused", gr_text(&s, "GPS, -1, 0.0, 0, 0.0, 5, 0, 0") == 0 && s.tables == 2);
	CHECK("an unknown name refused", gr_text(&s, "QZS, 1, 0.0, 0, 0.0, 5, 0, 0") == 0);
	CHECK("a short row refused", gr_text(&s, "GPS, 1, 0.0, 0") == 0 && s.tables == 2);
	CHECK("AGC", gr_text(&s, "AGC report:: GPS_GAL AAGC 21.62 dB GLO AAGC 30.5") == 1 && s.have_agc && s.agc_gps_db > 21.6 && s.agc_gps_db < 21.7);
	CHECK("noise", gr_text(&s, "LogNoiseStats(GPS_GAL) Measured Noise(u:3.548) Noise Table(u:3.825)") == 1 &&
	    s.noise_gps > 3.54 && s.noise_gps < 3.56 && s.noise_table > 3.82 && s.noise_table < 3.83);
	CHECK("a position record is private", gr_text(&s, "GPS, 1, 0.0, 0, 0.0, 5, 0, 0 LLA 0.0 0.0") == -1 && s.tables == 2);
	CHECK("a Lat line is private", gr_text_private("PE: Lat 0.0") && gr_text_private("$GPGGA") && gr_text_private("ONCHIP_NMEA[0]"));
	CHECK("a table row is not private", !gr_text_private("GPS, 0, 0.000, 0, 0.000, 55, 0, 0"));

	/* a chunk of several records, cut as the RPCs cut them */
	gr_reset(&s);
	CHECK("chunk: three rows and AGC", gr_chunk(&s, "0795 Q1234567D GPS, 0, 0.000, 0, 0.000, 64, 0, 0. 0796 Q1234568D GLNS, 0, 0.0, 0, 0.0, 0, 0, 0."
	    " 0797 Q1234569D AGC report:: GPS_GAL AAGC 20.04 dB. 0798 Q1234570D GAL, 0, 0.0, 0, 0.0, 12, 0, 0") == 4);
	CHECK("chunk: counted once each", s.tables == 1 && s.att[GR_GPS] == 64 && s.att[GR_GAL] == 12 && s.have_agc);
	CHECK("chunk: a name inside a word is not a row", gr_chunk(&s, "xGPS, 1, 0.0, 0, 0.0, 5, 0, 0") == 0 && s.tables == 1);
	CHECK("chunk: counts even beside private text (nothing kept)", gr_chunk(&s, "Pos ok. GPS, 0, 0.0, 0, 0.0, 10, 0, 0") == 1 && s.att[GR_GPS] == 74);

	/* ONCHIP_NMEA */
	CHECK("onchip sentence", gr_onchip_sentence("hdr ONCHIP_NMEA[0][$GPGGA,,,,,,0,00,99.9,,,,,,*66 junk", buf, sizeof(buf)) &&
	    strcmp(buf, "$GPGGA,,,,,,0,00,99.9,,,,,,*66") == 0);
	CHECK("onchip: the last prefix wins", gr_onchip_sentence("ONCHIP_NMEA[0][$GPOLD,1*00 ONCHIP_NMEA[0][$GPRMC,1*00", buf, sizeof(buf)) &&
	    strcmp(buf, "$GPRMC,1*00") == 0);
	CHECK("onchip: no prefix", !gr_onchip_sentence("$GPGGA,1*00", buf, sizeof(buf)));
	CHECK("onchip: bounded", gr_onchip_sentence("ONCHIP_NMEA[0][$GPGGA,AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", buf, 8) && strlen(buf) == 7);

	/* gr_field */
	CHECK("field 0", gr_field("$GPGGA,a,b*00", 0, buf, sizeof(buf)) && strcmp(buf, "$GPGGA") == 0);
	CHECK("field 2", gr_field("$GPGGA,a,b*00", 2, buf, sizeof(buf)) && strcmp(buf, "b") == 0);
	CHECK("no field 3", !gr_field("$GPGGA,a,b*00", 3, buf, sizeof(buf)));
	CHECK("empty field", gr_field("$GPGGA,,b*00", 1, buf, sizeof(buf)) && buf[0] == 0);

	printf("gnss_report_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}

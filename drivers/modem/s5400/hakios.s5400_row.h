/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_row.h: which of the modem's radio configurations this phone needs. The folder of the modem's images has a list
 * (hardware_config.json): for a platform and a product a table, and in it the first row whose six numbers are the phone's names
 * the file and two more numbers that go into the hand-over block. Just enough JSON for that: a value is stepped over whole,
 * nothing is kept, and the text's end is looked at before every byte. Plain C: no kernel. Host test:
 * tools/modem/s5400-codec-test.sh.
 *
 * The facts are from a separate reader's page on the phone's own files (docs/pixel10-modem.md).
 */
#ifndef HAKIOS_S5400_ROW_H
#define HAKIOS_S5400_ROW_H

#include "hakios.s5400_board.h"

#define S5400_ROW_FILE          64u
#define S5400_JSON_DEPTH        16u

struct s5400_row {
	char file[S5400_ROW_FILE];              /* the file's own name, without the folder the list has in front of it */
	uint32_t rfid, hwinfo;
};

struct s5400_json {
	const char *text;
	size_t size, at;
	bool bad;
};

static inline char
s5400_json_next(struct s5400_json *j)
{
	while (j->at < j->size && (j->text[j->at] == ' ' || j->text[j->at] == '\n' || j->text[j->at] == '\t' || j->text[j->at] == '\r')) {
		j->at++;
	}
	return j->at < j->size && !j->bad ? j->text[j->at] : 0;
}

/* the character that has to come next, stepped over */
static inline bool
s5400_json_eat(struct s5400_json *j, char c)
{
	if (s5400_json_next(j) != c) {
		j->bad = true;
		return false;
	}
	j->at++;
	return true;
}

/* a text's place, without its quotes; an escape in it is left as it is written */
static inline bool
s5400_json_text(struct s5400_json *j, const char **text, size_t *length)
{
	size_t from;

	if (!s5400_json_eat(j, '"')) {
		return false;
	}
	for (from = j->at; j->at < j->size && j->text[j->at] != '"'; j->at++) {
		if (j->text[j->at] == '\\') {
			j->at++;
		}
	}
	if (j->at >= j->size) {
		j->bad = true;
		return false;
	}
	*text = j->text + from;
	*length = j->at++ - from;
	return true;
}

/* a value of any kind stepped over */
static inline void
s5400_json_skip(struct s5400_json *j)
{
	uint32_t depth = 0;
	const char *text;
	size_t length;

	do {
		char c = s5400_json_next(j);

		if (c == 0) {
			j->bad = true;
		} else if (c == '"') {
			(void)s5400_json_text(j, &text, &length);
		} else if (c == '{' || c == '[') {
			depth++;
			j->at++;
			j->bad |= depth > S5400_JSON_DEPTH;
		} else if (c == '}' || c == ']') {
			j->bad |= depth == 0;
			depth -= depth != 0;
			j->at++;
		} else if (c == ',' || c == ':') {
			j->bad |= depth == 0;
			j->at++;
		} else {
			while (j->at < j->size && strchr("{}[],:\" \n\t\r", j->text[j->at]) == NULL) {
				j->at++;
			}
		}
	} while (depth != 0 && !j->bad);
}

static inline uint32_t
s5400_json_number(struct s5400_json *j)
{
	uint64_t v = 0;
	size_t from;

	(void)s5400_json_next(j);
	for (from = j->at; j->at < j->size && j->text[j->at] >= '0' && j->text[j->at] <= '9' && v <= 0xffffffffu; j->at++) {
		v = v * 10 + (uint32_t)(j->text[j->at] - '0');
	}
	j->bad |= from == j->at || v > 0xffffffffu;
	return (uint32_t)v;
}

/* another member of an object, or element of an array, that ends with `end`. `first` is the caller's, true before the first */
static inline bool
s5400_json_more(struct s5400_json *j, char end, bool *first)
{
	char c = s5400_json_next(j);

	if (c == end) {
		j->at++;
		return false;
	}
	if (!*first) {
		(void)s5400_json_eat(j, ',');
	}
	*first = false;
	return s5400_json_next(j) != 0;
}

/* a member's name; its value comes next */
static inline bool
s5400_json_name(struct s5400_json *j, const char **name, size_t *length)
{
	return s5400_json_text(j, name, length) && s5400_json_eat(j, ':');
}

static inline bool
s5400_is(const char *name, size_t length, const char *what)
{
	return length == strlen(what) && memcmp(name, what, length) == 0;
}

/* one row read; true: it is the phone's */
static inline bool
s5400_row_fits(struct s5400_json *j, const struct s5400_board *b, struct s5400_row *row)
{
	const struct {
		const char *name;
		uint32_t want;
	} six[] = {
		{ "stage", b->stage }, { "major", b->major }, { "minor", b->minor }, { "rf_sku", b->rf_sku }, { "rf_sub", b->rf_sub },
		{ "modem_hw", b->modem_hw },
	};
	const char *name, *file = NULL;
	size_t length, file_length = 0;
	uint32_t fits = 0, others = 0;
	bool first = true;

	if (!s5400_json_eat(j, '{')) {
		return false;
	}
	while (s5400_json_more(j, '}', &first) && s5400_json_name(j, &name, &length)) {
		uint32_t i;

		for (i = 0; i < 6 && !s5400_is(name, length, six[i].name); i++) {
		}
		if (i < 6) {
			fits |= (uint32_t)(s5400_json_number(j) == six[i].want) << i;
		} else if (s5400_is(name, length, "rfid")) {
			row->rfid = s5400_json_number(j);
			others |= 1;
		} else if (s5400_is(name, length, "hwinfo")) {
			row->hwinfo = s5400_json_number(j);
			others |= 2;
		} else if (s5400_is(name, length, "config_file")) {
			(void)s5400_json_text(j, &file, &file_length);
		} else {
			s5400_json_skip(j);
		}
	}
	for (size_t i = file_length; file != NULL && i > 0; i--) {
		if (file[i - 1] == '/') {
			file += i;
			file_length -= i;
			break;
		}
	}
	if (j->bad || fits != 0x3f || others != 3 || file == NULL || file_length == 0 || file_length >= sizeof(row->file)) {
		return false;
	}
	memcpy(row->file, file, file_length);
	row->file[file_length] = 0;
	return true;
}

/* the phone's row of the list; NULL, or why there is none. A platform and product may have several tables: all are looked at */
static inline const char *
s5400_row_find(const char *text, size_t size, const struct s5400_board *b, struct s5400_row *row)
{
	struct s5400_json j = { .text = text, .size = size };
	const char *name;
	size_t length;
	bool first = true;

	if (!s5400_json_eat(&j, '{')) {
		return "the list of radio configurations is not one";
	}
	while (s5400_json_more(&j, '}', &first) && s5400_json_name(&j, &name, &length)) {
		bool first_one = true;

		if (!s5400_is(name, length, "configurations")) {
			s5400_json_skip(&j);
			continue;
		}
		if (!s5400_json_eat(&j, '[')) {
			break;
		}
		while (s5400_json_more(&j, ']', &first_one) && s5400_json_eat(&j, '{')) {
			uint32_t right = 0;
			size_t table = 0;
			bool member = true, one = true;

			while (s5400_json_more(&j, '}', &member) && s5400_json_name(&j, &name, &length)) {
				if (s5400_is(name, length, "platform")) {
					right |= (uint32_t)(s5400_json_number(&j) == b->platform);
				} else if (s5400_is(name, length, "product")) {
					right |= (uint32_t)(s5400_json_number(&j) == b->product) << 1;
				} else {
					table = s5400_is(name, length, "config_table") ? j.at : table;
					s5400_json_skip(&j);
				}
			}
			if (j.bad) {
				break;
			}
			if (right == 3 && table != 0) {
				struct s5400_json t = { .text = text, .size = size, .at = table };

				if (s5400_json_eat(&t, '[')) {
					while (s5400_json_more(&t, ']', &one) && !t.bad) {
						if (s5400_row_fits(&t, b, row)) {
							return NULL;
						}
					}
				}
			}
		}
	}
	return j.bad ? "the list of radio configurations is damaged" : "no radio configuration is this phone's";
}

#endif /* HAKIOS_S5400_ROW_H */

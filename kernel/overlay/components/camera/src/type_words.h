/*
 * The words a method's arguments hold, each by the method's type encoding: an object's class name, or the number itself --
 * what a hook that says a call prints of it (inject_camera_app.c; workbench/type_words_test.c has the cases).
 *
 * An encoding is the types in order, each followed by its offset in digits: what the method returns, self, the selector,
 * then the arguments -- "v24@0:8@16" returns nothing and takes an object.  The type of a place decides: "@" is an object
 * (with what names it after it: @"Class", @"Class<Protocol>", @<Protocol>, @? a block); "^" makes the type after it a
 * pointer, and so a number; "{...}", "[...]" and "(...)" are a struct, an array and a union, whose first word is a number;
 * anything else is a number.
 *
 * (2026-12-22, iPadOS 27.2, run 864) A place the types do not reach is no argument, and says "-".  The walk used to come
 * to the end of the types with the count equal to the place's and the kind of the last argument there is, and the word of a
 * register that was not given was taken for an object: setSinkID: said its argument twice, and the fifth call's leftover
 * word ended the application on each launch (the kernel answers a word outside the task's range as read: inject_camera_app.c,
 * readable()).  The words of runs 544 and 545 were of this too.
 */
#ifndef _HAKIOS_TYPE_WORDS_H_
#define _HAKIOS_TYPE_WORDS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/*
 * The word of the argument at INDEX of a method whose encoding is TYPES, the argument held in VALUE: into OUT, and OUT.
 * NAME_OF gives the class's name of what can be an object, or NULL where the word is none's.
 */
static const char *
argument_word(const char *types, unsigned index, long value, char *out, size_t size, const char *(*name_of)(long value))
{
	const char *t = types, *name;
	unsigned argument = 0;
	int is_object = 0, pointer = 0, given = 0;

	while (*t != '\0') {
		if (*t >= '0' && *t <= '9') {
			t++;
			continue;
		}
		if (*t == '^') {                /* a pointer to one: its type follows, and a pointer it stays */
			pointer = 1;
			t++;
			continue;
		}
		is_object = *t == '@' && !pointer;
		if (*t == '{' || *t == '[' || *t == '(') {
			const char open = *t, close = open == '{' ? '}' : open == '[' ? ']' : ')';
			int depth = 0;

			do {
				depth += *t == open ? 1 : *t == close ? -1 : 0;
				t++;
			} while (*t != '\0' && depth > 0);
		} else {
			if (*t == '@') {           /* what names it is not a type of its own */
				t++;
				if (*t == '?') {       /* a block */
					t++;
				}
				while (*t == '"' || *t == '<') {
					const char close = *t == '"' ? '"' : '>';

					for (t++; *t != '\0' && *t != close; t++) {
					}
					if (*t == '\0') {
						break;          /* (not the runtime's writing: no closing quote) */
					}
					t++;                /* past the closing quote or bracket */
				}
			} else {
				t++;
			}
		}
		if (argument == index + 3) {   /* (what it returns, self and the selector come first) */
			given = 1;
			break;
		}
		argument++;
	}
	if (!given) {
		snprintf(out, size, "-");
	} else if (!is_object) {
		snprintf(out, size, "%ld", value);
	} else if (value == 0) {
		snprintf(out, size, "(null)");
	} else if ((value & 1) == 1) {
		snprintf(out, size, "(a tagged word)");
	} else if ((name = name_of(value)) == NULL) {
		snprintf(out, size, "(a word)");
	} else {
		snprintf(out, size, "%s", name);
	}
	return out;
}

#endif /* _HAKIOS_TYPE_WORDS_H_ */

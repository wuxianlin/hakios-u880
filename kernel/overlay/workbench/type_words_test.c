/*
 * Host tests of the words a hook prints of the arguments of a call (components/camera/src/type_words.h): each place of a
 * method by its type encoding -- an object's class name, a number, or no argument -- for the encodings Camera's hook has
 * met on the tablet and for the rest of what the runtime writes: quoted classes, protocols, blocks, pointers, structs,
 * arrays and unions, more arguments than places, and none.
 */
#include <stdio.h>
#include <string.h>

#include "../components/camera/src/type_words.h"

static int failures, checks;

#define CHECK(cond, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

/* the class's name the hook asks the runtime for: every even word from 0x1000 up is an object here; a word the kernel
 * would not have read, nil's neighbours, a tagged one's: none's */
static const char *
name_of(long value)
{
	return value >= 0x1000 && (value & 1) == 0 ? "Obj" : NULL;
}

static const char *
word(const char *types, unsigned index, long value)
{
	static char out[72];

	return argument_word(types, index, value, out, sizeof(out), name_of);
}

/* one case: the word of place INDEX of a method of TYPES holding VALUE is WANT */
static void
a_case(const char *types, unsigned index, long value, const char *want)
{
	const char *got = word(types, index, value);

	CHECK(strcmp(got, want) == 0, "\"%s\" place %u holding %#lx: \"%s\", not \"%s\"", types, index, value, got, want);
}

/* the methods Camera's hook has met (runs 854 and 864): what each place says, and that a place past the method's arguments
 * is no argument -- the register not given is not read (run 864: setSinkID: said its argument twice, and the fifth call's
 * leftover word ended the application) */
static void
the_hooked_methods(void)
{
	a_case("v20@0:8B16", 0, 1, "1");            /* layerDidBecomeVisible:, setPaused: */
	a_case("v20@0:8B16", 1, 0x1234, "-");
	a_case("v20@0:8B16", 2, 0x1234, "-");
	a_case("v20@0:8B16", 3, 0x1234, "-");
	a_case("v24@0:8@16", 0, 0x1234, "Obj");     /* setSinkID:, removeConnection:, setSession:, setSessionWithNoConnection: */
	a_case("v24@0:8@16", 1, 0x1234, "-");
	a_case("v24@0:8@16", 2, 0x1234, "-");
	a_case("v24@0:8@16", 3, 0x1234, "-");
	a_case("@32@0:8@16^@24", 0, 0x1234, "Obj"); /* addConnection:error: */
	a_case("@32@0:8@16^@24", 1, 110, "110");    /* a pointer to an object is a number (run 544) */
	a_case("@32@0:8@16^@24", 2, 0x1234, "-");
	a_case("v52@0:8I16@20d28{CGSize=dd}36", 0, 7, "7");              /* didUpdatePreviewImageQueueSlot:imageQueue:... */
	a_case("v52@0:8I16@20d28{CGSize=dd}36", 1, 0x1234, "Obj");
	a_case("v52@0:8I16@20d28{CGSize=dd}36", 2, -1, "-1");            /* the double's low word, as it lies in the register */
	a_case("v52@0:8I16@20d28{CGSize=dd}36", 3, 0x1234, "4660");      /* the struct's first word */
}

/* what else the runtime writes: a class in quotes, with a protocol; id with a protocol; a block, a block with a protocol;
 * pointers to anything; a struct by value (its fields named in quotes), an array, a union; more arguments than the four
 * places; and a method without an argument */
static void
the_rest_of_the_encodings(void)
{
	a_case("v32@0:8@\"NSString\"16@\"NSDictionary\"24", 0, 0x1234, "Obj");
	a_case("v32@0:8@\"NSString\"16@\"NSDictionary\"24", 1, 0x1234, "Obj");
	a_case("v32@0:8@\"NSString\"16@\"NSDictionary\"24", 2, 0x1234, "-");
	a_case("v24@0:8@<NSCopying>16", 0, 0x1234, "Obj");
	a_case("v24@0:8@<NSCopying>16", 1, 0x1234, "-");
	a_case("v32@0:8@?16@?24", 0, 0x1234, "Obj");
	a_case("v32@0:8@?16@?24", 1, 0x1234, "Obj");
	a_case("v32@0:8@?16@?24", 2, 0x1234, "-");
	a_case("v56@0:8@?16@\"NSArray<NSObject>\"24@?<NSCopying>32^v40Q48", 0, 0x1234, "Obj");
	a_case("v56@0:8@?16@\"NSArray<NSObject>\"24@?<NSCopying>32^v40Q48", 1, 0x1234, "Obj");
	a_case("v56@0:8@?16@\"NSArray<NSObject>\"24@?<NSCopying>32^v40Q48", 2, 0x1234, "Obj");
	a_case("v56@0:8@?16@\"NSArray<NSObject>\"24@?<NSCopying>32^v40Q48", 3, 17, "17");
	a_case("v32@0:8^v16^@24", 0, 17, "17");
	a_case("v32@0:8^v16^@24", 1, 18, "18");
	a_case("v32@0:8^^v16^?24", 0, 19, "19");
	a_case("v56@0:8{CGRect={CGPoint={x=d\"y=d}\"size\"={w=d\"h=d}}}16Q48", 0, 0x1234, "4660");
	a_case("v56@0:8{CGRect={CGPoint={x=d\"y=d}\"size\"={w=d\"h=d}}}16Q48", 1, 5, "5");
	a_case("v48@0:8[4i]16@24", 0, 20, "20");
	a_case("v48@0:8[4i]16@24", 1, 0x1234, "Obj");
	a_case("v40@0:8( {?=\"a\"i\"b\"i} [2i] )16Q24", 0, 21, "21");
	a_case("v40@0:8( {?=\"a\"i\"b\"i} [2i] )16Q24", 1, 22, "22");
	a_case("v56@0:8@16@24@32@40Q48", 3, 0x1234, "Obj");
	a_case("v48@0:8@16@24@32@40", 3, 0x1234, "Obj");
	a_case("v16@0:8", 0, 0x1234, "-");
	a_case("v16@0:8", 3, 0x1234, "-");
	a_case("", 0, 0x1234, "-");
	a_case("v24@0:8@\"NSString16", 0, 0x1234, "Obj");               /* (not the runtime's writing: no closing quote) */
	a_case("v24@0:8@<NSCopying16", 1, 0x1234, "-");
	a_case("v24@0:8i16", 0, -5, "-5");
	a_case("v24@0:8q16", 0, 0, "0");
	a_case("v32@0:8#16:24", 0, 0x1234, "4660");
	a_case("v32@0:8#16:24", 1, 0x1234, "4660");
}

/* what an object's place says of words that are none: nil, a tagged word, one the kernel did not read, a word below the
 * object's range; and one that is an object */
static void
words_that_are_no_object(void)
{
	a_case("v24@0:8@16", 0, 0, "(null)");
	a_case("v24@0:8@16", 0, 0xd5b, "(a tagged word)");
	a_case("v24@0:8@16", 0, 0x800, "(a word)");
	a_case("v24@0:8@16", 0, 0x1234, "Obj");
	a_case("v24@0:8^v16", 0, 0, "0");
}

int
main(void)
{
	the_hooked_methods();
	the_rest_of_the_encodings();
	words_that_are_no_object();
	printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}

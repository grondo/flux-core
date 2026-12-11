/************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, COPYING)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\************************************************************/

#if HAVE_CONFIG_H
#include "config.h"
#endif
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <jansson.h>

#include "src/common/libtap/tap.h"
#include "src/common/libutil/fluid.h"
#include "src/common/libutil/jpack.h"
#include "ccan/str/str.h"

static const fluid_t big = 0xfedcba9876543210ULL;  /* > INT64_MAX */
static const fluid_t small = 1234;
static char big_f58[32];
static char small_f58[32];

static char *dump (json_t *o)
{
    static char buf[1024];
    char *s;

    if (!o)
        return "NULL";
    s = json_dumps (o, JSON_SORT_KEYS | JSON_COMPACT | JSON_ENCODE_ANY);
    snprintf (buf, sizeof (buf), "%s", s ? s : "dump failed");
    free (s);
    return buf;
}

/* Check that jpack result 'o' equals 'expected' (built with plain
 * jansson and pre-encoded strings), then free both.
 */
static void check_pack (json_t *o, json_t *expected, const char *name)
{
    if (!expected)
        BAIL_OUT ("%s: failed to build expected result", name);
    ok (o && json_equal (o, expected), "pack: %s", name);
    if (!o || !json_equal (o, expected)) {
        diag ("got:      %s", dump (o));
        diag ("expected: %s", dump (expected));
    }
    json_decref (o);
    json_decref (expected);
}

/* Check that jpack result 'o' is NULL and, if 'match' is non-NULL, that
 * the error text contains it. Free 'o' if pack unexpectedly succeeded.
 */
static void check_pack_fails (json_t *o,
                              json_error_t *error,
                              const char *match,
                              const char *name)
{
    ok (o == NULL && (!match || strstr (error->text, match) != NULL),
        "pack: %s fails: %s",
        name,
        error->text);
    json_decref (o);
}

static void test_pack (void)
{
    json_t *x = json_pack ("{s:i}", "x", 1);
    json_error_t error;

    if (!x)
        BAIL_OUT ("json_pack failed");

    check_pack (jpack ("J", big),
                json_string (big_f58),
                "top level J");
    check_pack (jpack ("{s:J}", "id", big),
                json_pack ("{s:s}", "id", big_f58),
                "{s:J} with id > INT64_MAX");
    check_pack (jpack ("{s:I s:J}", "id", (json_int_t) small, "jobid", small),
                json_pack ("{s:I s:s}", "id", (json_int_t) small,
                           "jobid", small_f58),
                "id/jobid transition pair");
    check_pack (jpack ("{s:f s:J s:b s:i}",
                       "t", 3.25,
                       "id", big,
                       "flag", 1,
                       "n", -7),
                json_pack ("{s:f s:s s:b s:i}",
                           "t", 3.25,
                           "id", big_f58,
                           "flag", 1,
                           "n", -7),
                "J mixed with f, b, i");
    check_pack (jpack ("{s:{s:J s:[i, J, f]}}",
                       "a",
                         "b", small,
                         "c", 1, big, 2.5),
                json_pack ("{s:{s:s s:[i, s, f]}}",
                           "a",
                             "b", small_f58,
                             "c", 1, big_f58, 2.5),
                "J nested in object and array");
    check_pack (jpack ("[o*, s*, J, s?, o?, J]",
                       NULL, NULL, small, NULL, NULL, big),
                json_pack ("[s, n, n, s]", small_f58, big_f58),
                "J array index tracks o* and s* omissions");
    check_pack (jpack ("{s:o* s:s* s:J s:O}",
                       "a", NULL,
                       "b", NULL,
                       "c", small,
                       "d", x),
                json_pack ("{s:s s:O}", "c", small_f58, "d", x),
                "J with omitted o* and s* object values");
    check_pack (jpack ("{s#:J s%:J s+#+%:J}",
                       "id-xxx", 2, small,
                       "jobid-xxx", (size_t) 5, big,
                       "a", "bcd", 2, "efg", (size_t) 1, small),
                json_pack ("{s:s s:s s:s}",
                           "id", small_f58,
                           "jobid", big_f58,
                           "abce", small_f58),
                "J with s#, s%, s+ keys");
    check_pack (jpack ("{s:s#, s:s%, s:s+, s:J}",
                       "a", "xyz", 1,
                       "b", "xyz", (size_t) 2,
                       "c", "x", "y",
                       "d", small),
                json_pack ("{s:s s:s s:s s:s}",
                           "a", "x",
                           "b", "xy",
                           "c", "xy",
                           "d", small_f58),
                "J after s#, s%, s+ values");
    check_pack (jpack ("{s:n s:J s:[] s:{}}", "a", "b", small, "c", "d"),
                json_pack ("{s:n s:s s:[] s:{}}", "a", "b", small_f58, "c", "d"),
                "J with n and empty containers");
    check_pack (jpack (" { s : J , s : [ J ] } ", "a", small, "b", big),
                json_pack ("{s:s s:[s]}", "a", small_f58, "b", big_f58),
                "J with extra whitespace and separators");
    check_pack (jpack ("[JJJJJJJJJJJJJJJJJJJJ]",
                       (fluid_t) 1, (fluid_t) 2, (fluid_t) 3, (fluid_t) 4,
                       (fluid_t) 5, (fluid_t) 6, (fluid_t) 7, (fluid_t) 8,
                       (fluid_t) 9, (fluid_t) 10, (fluid_t) 11, (fluid_t) 12,
                       (fluid_t) 13, (fluid_t) 14, (fluid_t) 15, (fluid_t) 16,
                       (fluid_t) 17, (fluid_t) 18, (fluid_t) 19, big),
                json_pack ("[ssssssssssssssssssss]",
                           "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9",
                           "fA", "fB", "fC", "fD", "fE", "fF", "fG", "fH",
                           "fJ", "fK", "fL", big_f58),
                "20 J arguments");
    check_pack (jpack ("{s:J}", "id", (fluid_t) 0),
                json_pack ("{s:s}", "id", "f1"),
                "J with id 0");
    check_pack (jpack ("{s:i}", "id", 42),
                json_pack ("{s:i}", "id", 42),
                "format without J passes through");

    check_pack_fails (jpack_ex (&error, 0, "{s:J}", NULL, small),
                      &error,
                      "NULL object key",
                      "NULL key");
    check_pack_fails (jpack_ex (&error,
                                0,
                                "{s:J s:J}",
                                "id", small,
                                "id", big),
                      &error,
                      "duplicate",
                      "duplicate J key");
    check_pack_fails (jpack_ex (&error,
                                0,
                                "{s:{s:J} s:i}",
                                "x",
                                  "y", small,
                                "x", 2),
                      &error,
                      "duplicate",
                      "duplicate key with nested J");
    check_pack_fails (jpack_ex (&error,
                                0,
                                "{s:i s:J s:i}",
                                "x", 1,
                                "id", small,
                                "x", 2),
                      &error,
                      "duplicate",
                      "duplicate key in an object with J");
    check_pack_fails (jpack_ex (&error,
                                0,
                                "{s:{s:J} s:i s:i}",
                                "a",
                                  "id", small,
                                "x", 1,
                                "x", 2),
                      &error,
                      "duplicate",
                      "duplicate key in an object with nested J");
    check_pack (jpack ("{s:{s:i s:i} s:J}",
                       "a",
                         "x", 1,
                         "x", 2,
                       "id", small),
                json_pack ("{s:{s:i} s:s}",
                           "a",
                             "x", 2,
                           "id", small_f58),
                "duplicate key in a sub-object without J is last-wins");
    check_pack_fails (jpack_ex (&error, 0, "{s:J", "id", small),
                      &error,
                      NULL,
                      "malformed format");
    check_pack_fails (jpack_ex (&error, 0, "J?", small),
                      &error,
                      NULL,
                      "J with modifier");
    check_pack_fails (jpack_ex (&error, 0, "{s:J s:x}", "id", small, "x", 1),
                      &error,
                      NULL,
                      "unknown specifier");

    json_decref (x);
}

static void test_unpack (void)
{
    json_error_t error;
    json_t *o;
    fluid_t id, id2, id3;
    double t;
    int i, i2, b;
    const char *s;
    size_t len;
    json_t *val;

    if (!(o = json_pack ("{s:s s:s s:I s:s s:s s:s s:s}",
                         "f58", big_f58,
                         "f58utf8", "\xc6\x92NH",
                         "int", (json_int_t) small,
                         "dec", "18364758544493064720",
                         "hex", "0xfedcba9876543210",
                         "dothex", "fedc.ba98.7654.3210",
                         "padded", " fNH ")))
        BAIL_OUT ("json_pack failed");
    id = 0;
    ok (junpack (o, "{s:J}", "f58", &id) == 0 && id == big,
        "unpack: J from F58 string > INT64_MAX");
    id = 0;
    ok (junpack (o, "{s:J}", "int", &id) == 0 && id == small,
        "unpack: J from legacy integer");
    id = 0;
    ok (junpack (o, "{s:J}", "f58utf8", &id) == 0 && id == small,
        "unpack: J from F58 string with UTF-8 prefix");
    const char *nonf58[] = { "dec", "hex", "dothex", "padded" };
    for (int k = 0; k < 4; k++) {
        id = 55;
        ok (junpack_ex (o, &error, 0, "{s:J}", nonf58[k], &id) < 0
            && errno == EPROTO
            && id == 55,
            "unpack: J rejects non-F58 string (%s): %s",
            nonf58[k],
            error.text);
    }
    json_decref (o);

    if (!(o = json_pack ("{s:f s:s s:I s:{s:b s:[i, s, s]} s:s s:i}",
                         "t", 3.25,
                         "id", big_f58,
                         "old", (json_int_t) small,
                         "a",
                           "b", 1,
                           "c", 9, small_f58, "xyz",
                         "s", "hello",
                         "last", 99)))
        BAIL_OUT ("json_pack failed");
    t = 0;
    id = id2 = id3 = 0;
    i = b = 0;
    s = NULL;
    len = 0;
    ok (junpack (o,
                 "{s:F s:J s:J s:{s:b s:[i, J, o]} s:s% s:i !}",
                 "t", &t,
                 "id", &id,
                 "old", &id2,
                 "a",
                   "b", &b,
                   "c", &i, &id3, &val,
                 "s", &s, &len,
                 "last", &i2) == 0
        && t == 3.25
        && id == big
        && id2 == small
        && id3 == small
        && b == 1
        && i == 9
        && i2 == 99
        && streq (s, "hello")
        && len == 5
        && json_is_string (val),
        "unpack: J mixed with F, b, i, s%%, o, nested, and !");
    json_decref (o);

    if (!(o = json_pack ("{s:I s:s}",
                         "id", (json_int_t) small,
                         "jobid", big_f58)))
        BAIL_OUT ("json_pack failed");
    id = 77;
    ok (junpack (o, "{s?J}", "missing", &id) == 0 && id == 77,
        "unpack: s?J with missing key leaves target unchanged");
    id = id2 = 0;
    ok (junpack (o, "{s?J s?J}", "id", &id, "jobid", &id2) == 0
        && id == small
        && id2 == big,
        "unpack: legacy id and F58 jobid in one call");
    id = 55;
    ok (junpack_ex (o, &error, 0, "{s?J s?J}", "id", &id, "jobid", &id) < 0
        && errno == EINVAL
        && id == 55,
        "unpack: repeated J target fails: %s",
        error.text);
    id = 55;
    ok (junpack_ex (o, &error, 0, "[J J]", &id, &id) < 0 && id == 55,
        "unpack: repeated J target in array fails: %s",
        error.text);
    json_decref (o);

    if (!(o = json_pack ("[s, s]", small_f58, big_f58)))
        BAIL_OUT ("json_pack failed");
    id = id2 = 0;
    ok (junpack (o, "[J, J]", &id, &id2) == 0 && id == small && id2 == big,
        "unpack: J in top level array");
    json_decref (o);

    if (!(o = json_string (big_f58)))
        BAIL_OUT ("json_string failed");
    id = 0;
    ok (junpack (o, "J", &id) == 0 && id == big,
        "unpack: top level J");
    json_decref (o);

    /* Failures restore all J targets.
     */
    if (!(o = json_pack ("{s:s s:n s:f s:I s:s s:i}",
                         "bad", "notajobid",
                         "null", "real", 1.0,
                         "neg", (json_int_t) -1,
                         "good", small_f58,
                         "x", 1)))
        BAIL_OUT ("json_pack failed");
    const char *bad[] = { "bad", "null", "real", "neg" };
    for (int k = 0; k < 4; k++) {
        id = 55;
        id2 = 66;
        errno = 0;
        ok (junpack_ex (o, &error, 0, "{s:J s:J}", "good", &id, bad[k], &id2)
                < 0
            && errno == EPROTO
            && id == 55
            && id2 == 66,
            "unpack: %s value fails and restores targets: %s",
            bad[k],
            error.text);
    }
    id = 55;
    ok (junpack_ex (o, &error, 0, "{s:J s:s}", "good", &id, "x", &s) < 0
        && id == 55,
        "unpack: jansson failure after J restores target: %s",
        error.text);
    id = 55;
    ok (junpack_ex (o, &error, 0, "{s:J s:J}", "good", &id, "missing", &id2)
            < 0
        && id == 55,
        "unpack: missing required key restores target: %s",
        error.text);
    id = 55;
    ok (junpack_ex (o, &error, 0, "{s:J s:x}", "good", &id, "x", &i) < 0
        && id == 55,
        "unpack: unknown specifier fails before touching targets: %s",
        error.text);
    id = 55;
    ok (junpack_ex (o, &error, 0, "{s:J} x", "good", &id) < 0
        && id == 55,
        "unpack: trailing garbage fails: %s",
        error.text);
    ok (junpack_ex (o, &error, 0, "{s:J}", "good", NULL) < 0,
        "unpack: NULL J target fails: %s",
        error.text);
    id = 55;
    ok (junpack_ex (o, &error, 0, "{s?I s?J}", "x", &id, "good", &id) < 0
        && id == 55,
        "unpack: J target shared with I fails: %s",
        error.text);
    ok (junpack_ex (o, &error, 0, "{s?J s?i}", "good", &id, "x", &id) < 0
        && id == 55,
        "unpack: J target overlapping i target fails: %s",
        error.text);
    ok (junpack_ex (o, &error, JSON_VALIDATE_ONLY, "{s:J}", "good", &id) < 0,
        "unpack: J with JSON_VALIDATE_ONLY fails: %s",
        error.text);
    i = 0;
    ok (junpack (o, "{s:i}", "x", &i) == 0 && i == 1,
        "unpack: format without J passes through");
    json_decref (o);
}

static void test_roundtrip (void)
{
    fluid_t ids[] = { 0, 1, 57, 1234, 4294967295ULL, (1ULL << 53) + 1,
                      (1ULL << 63) - 1, 1ULL << 63, big, UINT64_MAX };
    for (int k = 0; k < sizeof (ids) / sizeof (ids[0]); k++) {
        fluid_t id = ids[k] + 1;
        json_t *o = jpack ("{s:J}", "id", ids[k]);
        ok (o != NULL
            && json_is_string (json_object_get (o, "id"))
            && junpack (o, "{s:J}", "id", &id) == 0
            && id == ids[k],
            "round trip %ju: %s", (uintmax_t) ids[k], dump (o));
        json_decref (o);
    }
}

int main (int argc, char *argv[])
{
    plan (NO_PLAN);

    if (fluid_encode (big_f58, sizeof (big_f58), big, FLUID_STRING_F58_PLAIN)
            < 0
        || fluid_encode (small_f58,
                         sizeof (small_f58),
                         small,
                         FLUID_STRING_F58_PLAIN) < 0)
        BAIL_OUT ("fluid_encode failed");

    test_pack ();
    test_unpack ();
    test_roundtrip ();

    done_testing ();
}

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */

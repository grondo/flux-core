/************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, COPYING)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\************************************************************/

/* jpack.c - jansson pack/unpack with a 'J' (FLUID) format specifier
 *
 * Neither function reimplements jansson. Each rewrites 'J' to a native
 * specifier, calls jansson with the caller's va_list unchanged, and then
 * fixes up the 'J' values. Only argument *positions* are computed here,
 * so this code must agree with jansson on the format grammar, but not on
 * how values are converted.
 *
 * Unpack: 'J' becomes 'o'. jansson stores a borrowed json_t * into the
 * caller's fluid_t storage. A pre-pass over the format (all unpack
 * arguments are pointers) locates each 'J' target so it can be set to
 * NULL beforehand and decoded in place afterwards. Targets that jansson
 * did not set (e.g. missing optional key) or a failed unpack get their
 * original value back. A J target may appear only once per format.
 *
 * Pack: 'J' becomes 'I', so jansson builds the complete object with an
 * integer in place of each FLUID. A post-pass walks the format, the
 * va_list (reading every argument with its proper type), and the new
 * object together, replacing each such integer with an F58 string.
 *
 * Any format token not understood by the scanner is rejected before
 * the caller's storage is touched (unpack) or before the result is
 * returned (pack), so a grammar mismatch with a future jansson fails
 * safely rather than misreading the va_list.
 */

#if HAVE_CONFIG_H
#include "config.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>
#include <errno.h>
#include <jansson.h>

#include "fluid.h"
#include "jpack.h"

/* Unpack stores a json_t * in fluid_t storage. Pack passes a fluid_t
 * to jansson where it reads a json_int_t (existing Flux code does the
 * same thing with "I" and flux_jobid_t throughout).
 */
_Static_assert (sizeof (json_t *) <= sizeof (fluid_t),
                "json_t * must fit in fluid_t storage");
_Static_assert (_Alignof (json_t *) <= _Alignof (fluid_t),
                "fluid_t storage must be suitably aligned for json_t *");
_Static_assert (sizeof (json_int_t) == sizeof (fluid_t),
                "json_int_t and fluid_t must have the same size");

static void seterror (json_error_t *error, int errnum, const char *fmt, ...)
{
    if (error) {
        va_list ap;
        memset (error, 0, sizeof (*error));
        error->line = error->column = error->position = -1;
        snprintf (error->source, sizeof (error->source), "<jpack>");
        va_start (ap, fmt);
        vsnprintf (error->text, sizeof (error->text) - 1, fmt, ap);
        va_end (ap);
    }
    errno = errnum;
}

/* Copy fmt with every 'J' replaced by 'c'. Returns NULL with errno set.
 */
static char *fmt_replace_J (const char *fmt, char c)
{
    char *s;
    if (!(s = strdup (fmt)))
        return NULL;
    for (char *p = s; *p; p++) {
        if (*p == 'J')
            *p = c;
    }
    return s;
}

/* Format tokenizer - mirrors jansson's next_token(): space, tab,
 * newline, comma, and colon are ignored everywhere.
 */
struct scanner {
    const char *p;
};

static char next_token (struct scanner *s)
{
    while (*s->p == ' '
           || *s->p == '\t'
           || *s->p == '\n'
           || *s->p == ','
           || *s->p == ':')
        s->p++;
    return *s->p ? *s->p++ : '\0';
}

static char peek_token (struct scanner *s)
{
    struct scanner tmp = *s;
    return next_token (&tmp);
}

/*
 * Unpack
 */

/* An unpack target. J targets are checked against all others, since a
 * J target that is reused (by J or another specifier) would have its
 * json_t pointer misread or overwritten.
 */
struct target {
    void *ptr;
    size_t size;
    bool is_j;
};

struct uscan {
    struct scanner s;
    va_list ap;
    struct target *targets;
    size_t count;
    size_t size;
    size_t jcount;              /* number of J targets */
    json_error_t *error;
};

static int uscan_value (struct uscan *u, char t);

static int uscan_add (struct uscan *u, void *ptr, size_t size, bool is_j)
{
    if (is_j && !ptr) {
        seterror (u->error, EINVAL, "NULL jobid argument");
        return -1;
    }
    if (u->count == u->size) {
        size_t nsize = u->size ? u->size * 2 : 16;
        struct target *targets;
        if (!(targets = realloc (u->targets, nsize * sizeof (*targets)))) {
            seterror (u->error, ENOMEM, "out of memory");
            return -1;
        }
        u->targets = targets;
        u->size = nsize;
    }
    u->targets[u->count].ptr = ptr;
    u->targets[u->count].size = size;
    u->targets[u->count].is_j = is_j;
    u->count++;
    if (is_j)
        u->jcount++;
    return 0;
}

static int uscan_check_alias (struct uscan *u)
{
    for (size_t i = 0; i < u->count; i++) {
        char *lo = u->targets[i].ptr;
        char *hi = lo + u->targets[i].size;

        if (!u->targets[i].is_j)
            continue;
        for (size_t j = 0; j < u->count; j++) {
            char *p = u->targets[j].ptr;
            if (j != i && p < hi && p + u->targets[j].size > lo) {
                seterror (u->error,
                          EINVAL,
                          "J target overlaps another unpack target");
                return -1;
            }
        }
    }
    return 0;
}

static int uscan_container (struct uscan *u, char end)
{
    char t;

    while ((t = next_token (&u->s)) != end) {
        if (t == '!' || t == '*') {
            if ((t = next_token (&u->s)) != end)
                goto error;
            return 0;
        }
        if (end == '}') {
            if (t != 's')
                goto error;
            (void) va_arg (u->ap, const char *);
            if ((t = next_token (&u->s)) == '?')
                t = next_token (&u->s);
        }
        if (uscan_value (u, t) < 0)
            return -1;
    }
    return 0;
error:
    seterror (u->error, EINVAL, "unexpected format at '%c'", t ? t : ' ');
    return -1;
}

static int uscan_value (struct uscan *u, char t)
{
    switch (t) {
        case '{':
            return uscan_container (u, '}');
        case '[':
            return uscan_container (u, ']');
        case 's':
            if (uscan_add (u,
                           va_arg (u->ap, const char **),
                           sizeof (const char *),
                           false) < 0)
                return -1;
            if (peek_token (&u->s) == '%') {
                (void) next_token (&u->s);
                return uscan_add (u,
                                  va_arg (u->ap, size_t *),
                                  sizeof (size_t),
                                  false);
            }
            return 0;
        case 'i':
        case 'b':
            return uscan_add (u, va_arg (u->ap, int *), sizeof (int), false);
        case 'I':
            return uscan_add (u,
                              va_arg (u->ap, json_int_t *),
                              sizeof (json_int_t),
                              false);
        case 'f':
        case 'F':
            return uscan_add (u,
                              va_arg (u->ap, double *),
                              sizeof (double),
                              false);
        case 'o':
        case 'O':
            return uscan_add (u,
                              va_arg (u->ap, json_t **),
                              sizeof (json_t *),
                              false);
        case 'n':
            return 0;
        case 'J':
            return uscan_add (u,
                              va_arg (u->ap, fluid_t *),
                              sizeof (fluid_t),
                              true);
    }
    seterror (u->error, EINVAL, "unexpected format at '%c'", t ? t : ' ');
    return -1;
}

/* Scan the whole format, collecting unpack targets, and validate them.
 */
static int uscan_run (struct uscan *u, const char *fmt, va_list ap)
{
    int rc;

    u->s.p = fmt;
    va_copy (u->ap, ap);
    rc = uscan_value (u, next_token (&u->s));
    va_end (u->ap);
    if (rc < 0)
        return -1;
    if (next_token (&u->s) != '\0') {
        seterror (u->error, EINVAL, "garbage after format string");
        return -1;
    }
    return uscan_check_alias (u);
}

/* Decode a FLUID from a JSON value. Accept an F58 string (RFC 19) or a
 * non-negative integer (legacy encoding).
 */
static int decode_value (json_t *o, fluid_t *idp, json_error_t *error)
{
    const char *s;
    json_int_t i;

    if (json_is_integer (o) && (i = json_integer_value (o)) >= 0) {
        *idp = i;
        return 0;
    }
    if ((s = json_string_value (o))
        && fluid_string_detect_type (s) == FLUID_STRING_F58
        && fluid_decode (s, idp, FLUID_STRING_F58) == 0)
        return 0;
    seterror (error,
              EPROTO,
              s ? "invalid jobid '%s'" : "invalid jobid",
              s);
    return -1;
}

int jvunpack_ex (json_t *root,
                 json_error_t *error,
                 size_t flags,
                 const char *fmt,
                 va_list ap)
{
    struct uscan u = { .error = error };
    fluid_t **slots = NULL;     /* J targets */
    fluid_t *saved = NULL;      /* original values, then decoded values */
    char *xfmt = NULL;
    size_t n = 0;
    int rc = -1;

    if (!fmt || !strchr (fmt, 'J'))
        return json_vunpack_ex (root, error, flags, fmt, ap);

    if ((flags & JSON_VALIDATE_ONLY)) {
        seterror (error, EINVAL, "J is not supported with JSON_VALIDATE_ONLY");
        return -1;
    }
    /* Locate all J targets before modifying any of them.
     */
    if (uscan_run (&u, fmt, ap) < 0)
        goto out;
    if (!(slots = calloc (u.jcount, sizeof (slots[0])))
        || !(saved = calloc (u.jcount * 2, sizeof (saved[0])))
        || !(xfmt = fmt_replace_J (fmt, 'o'))) {
        seterror (error, ENOMEM, "out of memory");
        goto out;
    }
    for (size_t i = 0; i < u.count; i++) {
        if (u.targets[i].is_j) {
            json_t *null = NULL;
            slots[n] = u.targets[i].ptr;
            saved[n] = *slots[n];
            memcpy (slots[n], &null, sizeof (null));
            n++;
        }
    }

    rc = json_vunpack_ex (root, error, flags, xfmt, ap);

    /* Decode into the second half of 'saved' first, so that on failure
     * every target can be restored, since some may hold a raw json_t
     * pointer. A target that jansson did not set (missing optional key)
     * keeps its original value.
     */
    for (size_t i = 0; i < n && rc == 0; i++) {
        json_t *o;

        memcpy (&o, slots[i], sizeof (o));
        saved[n + i] = saved[i];
        if (o && decode_value (o, &saved[n + i], error) < 0)
            rc = -1;
    }
    for (size_t i = 0; i < n; i++)
        *slots[i] = saved[rc == 0 ? n + i : i];
    if (rc < 0)
        errno = EPROTO;
out:
    free (xfmt);
    free (saved);
    free (slots);
    free (u.targets);
    return rc;
}

int junpack_ex (json_t *root,
                json_error_t *error,
                size_t flags,
                const char *fmt,
                ...)
{
    va_list ap;
    int rc;

    va_start (ap, fmt);
    rc = jvunpack_ex (root, error, flags, fmt, ap);
    va_end (ap);
    return rc;
}

int junpack (json_t *root, const char *fmt, ...)
{
    va_list ap;
    int rc;

    va_start (ap, fmt);
    rc = jvunpack_ex (root, NULL, 0, fmt, ap);
    va_end (ap);
    return rc;
}

/*
 * Pack
 */

struct pwalk {
    size_t jcount;          /* number of J values walked so far */
    struct scanner s;
    va_list ap;
    json_error_t *error;
};

static int pwalk_value (struct pwalk *w,
                        char t,
                        json_t *node,
                        json_t **rep,
                        bool *present);

/* Consume a pack string spec whose leading 's' has already been read:
 * s, s#, s%, followed by any number of +, +#, +%. If keyp is non-NULL,
 * return the concatenated string, which the caller must free.
 */
static int pwalk_string (struct pwalk *w, char **keyp)
{
    char *buf = NULL;
    size_t len = 0;

    for (;;) {
        const char *str = va_arg (w->ap, const char *);
        size_t n;
        char t = peek_token (&w->s);

        if (t == '#') {
            (void) next_token (&w->s);
            n = va_arg (w->ap, int);
        }
        else if (t == '%') {
            (void) next_token (&w->s);
            n = va_arg (w->ap, size_t);
        }
        else
            n = str ? strlen (str) : 0;
        if (keyp && str) {
            char *nbuf;
            if (!(nbuf = realloc (buf, len + n + 1))) {
                free (buf);
                seterror (w->error, ENOMEM, "out of memory");
                return -1;
            }
            buf = nbuf;
            memcpy (buf + len, str, n);
            len += n;
            buf[len] = '\0';
        }
        if (peek_token (&w->s) != '+')
            break;
        (void) next_token (&w->s);
    }
    if (keyp) {
        if (!buf) {
            seterror (w->error, EINVAL, "NULL object key");
            return -1;
        }
        *keyp = buf;
    }
    return 0;
}

/* Walk an object. jansson keeps the last value of a duplicate key, so if
 * an object holds a J, the post-pass cannot tell which value of a
 * duplicate key ended up in the result. Detect duplicates by comparing
 * the number of members walked with the size of the result.
 */
static int pwalk_object (struct pwalk *w, json_t *obj)
{
    size_t jcount = w->jcount;
    size_t members = 0;
    char t;

    while ((t = next_token (&w->s)) != '}') {
        json_t *rep = NULL;
        bool present;
        char *key;
        int rc;

        if (t != 's') {
            seterror (w->error, EINVAL, "unexpected format at '%c'",
                      t ? t : ' ');
            return -1;
        }
        if (pwalk_string (w, &key) < 0)
            return -1;
        rc = pwalk_value (w,
                          next_token (&w->s),
                          json_object_get (obj, key),
                          &rep,
                          &present);
        if (rc == 0 && rep && json_object_set_new (obj, key, rep) < 0) {
            seterror (w->error, ENOMEM, "out of memory");
            rc = -1;
        }
        free (key);
        if (rc < 0)
            return -1;
        if (present)
            members++;
    }
    if (w->jcount != jcount && members != json_object_size (obj)) {
        seterror (w->error, EINVAL, "duplicate key in object with J value");
        return -1;
    }
    return 0;
}

static int pwalk_array (struct pwalk *w, json_t *array)
{
    size_t index = 0;
    char t;

    while ((t = next_token (&w->s)) != ']') {
        json_t *rep = NULL;
        bool present;

        if (pwalk_value (w,
                         t,
                         json_array_get (array, index),
                         &rep,
                         &present) < 0)
            return -1;
        if (rep && json_array_set_new (array, index, rep) < 0) {
            seterror (w->error, ENOMEM, "out of memory");
            return -1;
        }
        if (present)
            index++;
    }
    return 0;
}

static json_t *jobid_string (fluid_t id)
{
    char buf[32];
    if (fluid_encode (buf, sizeof (buf), id, FLUID_STRING_F58_PLAIN) < 0)
        return NULL;
    return json_string (buf);
}

/* Consume the argument of an 's' or 'o'/'O' spec that has a '?' or '*'
 * modifier. Set *present to false if '*' omits a NULL value.
 */
static void pwalk_optional (struct pwalk *w, bool is_string, bool *present)
{
    char m = next_token (&w->s);
    bool isnull = is_string ? !va_arg (w->ap, const char *)
                            : !va_arg (w->ap, json_t *);
    if (isnull && m == '*')
        *present = false;
}

/* Walk one value whose first token is t. 'node' is the corresponding
 * value in the packed result. On return, *rep is a replacement value
 * for a 'J' (NULL otherwise), and *present is false if a '*' modifier
 * omitted the value from its container.
 */
static int pwalk_value (struct pwalk *w,
                        char t,
                        json_t *node,
                        json_t **rep,
                        bool *present)
{
    char m;

    *present = true;
    switch (t) {
        case '{':
            return pwalk_object (w, node);
        case '[':
            return pwalk_array (w, node);
        case 's':
            m = peek_token (&w->s);
            if (m == '?' || m == '*') {
                pwalk_optional (w, true, present);
                return 0;
            }
            return pwalk_string (w, NULL);
        case 'n':
            return 0;
        case 'b':
        case 'i':
            (void) va_arg (w->ap, int);
            return 0;
        case 'I':
            (void) va_arg (w->ap, json_int_t);
            return 0;
        case 'f':
            (void) va_arg (w->ap, double);
            return 0;
        case 'o':
        case 'O':
            m = peek_token (&w->s);
            if (m == '?' || m == '*')
                pwalk_optional (w, false, present);
            else
                (void) va_arg (w->ap, json_t *);
            return 0;
        case 'J': {
            fluid_t id = va_arg (w->ap, fluid_t);
            w->jcount++;
            if (!json_is_integer (node)
                || (fluid_t) json_integer_value (node) != id) {
                seterror (w->error,
                          EINVAL,
                          "jobid not found in result (duplicate key?)");
                return -1;
            }
            if (!(*rep = jobid_string (id))) {
                seterror (w->error, ENOMEM, "failed to encode jobid");
                return -1;
            }
            return 0;
        }
    }
    seterror (w->error, EINVAL, "unexpected format at '%c'", t ? t : ' ');
    return -1;
}

json_t *jvpack_ex (json_error_t *error,
                   size_t flags,
                   const char *fmt,
                   va_list ap)
{
    struct pwalk w = { .error = error };
    json_t *root = NULL;
    json_t *rep = NULL;
    char *xfmt;
    bool present;
    int rc;

    if (!fmt || !strchr (fmt, 'J'))
        return json_vpack_ex (error, flags, fmt, ap);

    if (!(xfmt = fmt_replace_J (fmt, 'I'))) {
        seterror (error, ENOMEM, "out of memory");
        return NULL;
    }
    root = json_vpack_ex (error, flags, xfmt, ap);
    free (xfmt);
    if (!root)
        return NULL;

    w.s.p = fmt;
    va_copy (w.ap, ap);
    rc = pwalk_value (&w, next_token (&w.s), root, &rep, &present);
    va_end (w.ap);
    if (rc < 0)
        goto error;
    if (rep) {
        json_decref (root);
        root = rep;
    }
    return root;
error:
    json_decref (root);
    return NULL;
}

json_t *jpack_ex (json_error_t *error, size_t flags, const char *fmt, ...)
{
    va_list ap;
    json_t *o;

    va_start (ap, fmt);
    o = jvpack_ex (error, flags, fmt, ap);
    va_end (ap);
    return o;
}

json_t *jpack (const char *fmt, ...)
{
    va_list ap;
    json_t *o;

    va_start (ap, fmt);
    o = jvpack_ex (NULL, 0, fmt, ap);
    va_end (ap);
    return o;
}

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */

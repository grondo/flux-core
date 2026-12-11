/************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, COPYING)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\************************************************************/

/* jansson pack/unpack with an additional 'J' format specifier for
 * FLUIDs (e.g. jobids).
 *
 * Pack:   'J' (flux_jobid_t) - encode as an RFC 19 F58 string ("fXXX").
 * Unpack: 'J' (flux_jobid_t *) - decode an F58 string, or a non-negative
 *         JSON integer (legacy encoding).
 *
 * Formats without 'J' are passed directly to jansson. 'J' takes no
 * modifiers; use the object key modifier for optional values in unpack,
 * e.g. "{s?J}". 'J' is not supported with JSON_VALIDATE_ONLY.
 *
 * In pack, an object that holds a 'J' value (directly or nested) must
 * not repeat a key.
 *
 * In unpack, a 'J' target may appear only once, and must not also be the
 * target of another specifier.
 */

#ifndef _UTIL_JPACK_H
#define _UTIL_JPACK_H

#include <stdarg.h>
#include <jansson.h>

json_t *jpack (const char *fmt, ...);
json_t *jpack_ex (json_error_t *error, size_t flags, const char *fmt, ...);
json_t *jvpack_ex (json_error_t *error,
                   size_t flags,
                   const char *fmt,
                   va_list ap);

int junpack (json_t *root, const char *fmt, ...);
int junpack_ex (json_t *root,
                json_error_t *error,
                size_t flags,
                const char *fmt,
                ...);
int jvunpack_ex (json_t *root,
                 json_error_t *error,
                 size_t flags,
                 const char *fmt,
                 va_list ap);

#endif /* !_UTIL_JPACK_H */

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */

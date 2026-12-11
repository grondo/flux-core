// SPDX-License-Identifier: LGPL-3.0
//
// Require jvpack_ex()/jvunpack_ex() instead of json_vpack_ex() and
// json_vunpack_ex().
//
// A function that passes a format string and va_list through to jansson
// is a pack/unpack wrapper, and Flux wrappers must support the 'J' FLUID
// format specifier (see src/common/libutil/jpack.h). Only jvpack_ex() and
// jvunpack_ex() do. For a format without 'J' they call jansson directly,
// so using them costs nothing even where 'J' is not needed.
//
// Exempt: jpack.c itself, and unit tests, whose local helpers are not
// part of any Flux API.

@r@
expression list args;
position p;
@@
(
json_vpack_ex@p(args)
|
json_vunpack_ex@p(args)
)

@script:python@
p << r.p;
@@
f = p[0].file
if f.endswith("src/common/libutil/jpack.c") or "/test/" in f:
    cocci.include_match(False)

@depends on r@
expression list r.args;
position r.p;
@@
(
* json_vpack_ex@p(args)
|
* json_vunpack_ex@p(args)
)

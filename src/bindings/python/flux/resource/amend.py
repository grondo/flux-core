###############################################################
# Copyright 2026 Lawrence Livermore National Security, LLC
# (c.f. AUTHORS, NOTICE.LLNS, COPYING)
#
# This file is part of the Flux resource manager framework.
# For details, see https://github.com/flux-framework.
#
# SPDX-License-Identifier: LGPL-3.0
###############################################################

"""Resolve R amenders named in configuration

An *amender* is a callable that adds scheduler-specific data, such as the
RFC 20 ``scheduling`` key, to R. Amenders are named by configuration keys
such as ``fake-resources.amend-r``, see :func:`load_amender`.
"""

import importlib
import os

from flux.importer import import_path


def load_amender(spec):
    """Resolve a TOML ``amend-r`` spec to a callable.

    Two forms are supported:

    * ``module.path:function_name`` — imports ``module.path`` and returns
      its ``function_name`` attribute. Useful when the amender ships with
      a Python package on PYTHONPATH (e.g. a Fluxion JGF helper).

    * Anything without a ``:`` is treated as a filesystem path; the file
      is loaded as a Python module and its ``amend`` callable is returned.
      Useful for ad-hoc test amenders that don't warrant a package.

    The returned callable should have signature ``amend(R, hwloc_xml=None) ->
    R``. It is invoked from :meth:`FakeResources.amend_R` when set via the
    ``amender`` constructor argument.

    Raises :class:`RuntimeError` with a descriptive message on any failure
    (file not found, import error, missing attribute), so configuration
    mistakes surface clearly rather than as a generic ImportError. The
    message does not name the configuration key, callers should add that
    context.
    """
    if ":" in spec:
        mod_name, fn_name = spec.split(":", 1)
        try:
            module = importlib.import_module(mod_name)
        except ImportError as exc:
            raise RuntimeError(f"failed to import module {mod_name!r}: {exc}")
        if not hasattr(module, fn_name):
            raise RuntimeError(f"module {mod_name!r} has no attribute {fn_name!r}")
        return getattr(module, fn_name)

    # File-path form
    path = os.path.expanduser(spec)
    if not os.path.isfile(path):
        raise RuntimeError(f"file not found: {path!r}")
    try:
        module = import_path(path)
    except Exception as exc:
        raise RuntimeError(f"failed to load {path!r}: {exc}")
    if not hasattr(module, "amend"):
        raise RuntimeError(f"file {path!r} has no 'amend' callable at module scope")
    return module.amend


# vi: ts=4 sw=4 expandtab

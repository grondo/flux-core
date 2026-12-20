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

An amender is called with keyword arguments only, as
``amend(R, hwloc_xml=None, topo_get=None) -> R``:

* ``hwloc_xml``, if given, is hwloc XML describing every rank in R. It is
  used for testing and fake resources.
* ``topo_get``, if given, is ``topo_get(ranks) -> {rank: hwloc_xml}``, which
  takes an :class:`flux.idset.IDset` or idset string and fetches the XML of
  those ranks from a real instance. The amender decides which ranks it
  needs, see :func:`rank_groups`.

The amender returns R with its own ``scheduling`` key. Core does not
interpret that key.
"""

import importlib
import json
import os

from flux.idset import IDset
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

    The returned callable must accept the keyword arguments described
    above.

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


def rank_groups(R):
    """Return the groups of ranks in R with identical resources.

    The result is a list of ``(ranks, first_rank)`` tuples, where ``ranks``
    is an :class:`flux.idset.IDset` and ``first_rank`` is its lowest rank.
    R_lite entries with identical ``children`` are merged into one group.
    Groups are ordered by first rank.

    Ranks in a group can be assumed to have the same topology, so an
    amender may ask ``topo_get`` for only the first rank of each group.
    """
    groups = {}
    for entry in R.get("execution", {}).get("R_lite", []):
        key = json.dumps(entry.get("children", {}), sort_keys=True)
        if key not in groups:
            groups[key] = IDset()
        groups[key] |= IDset(entry["rank"])
    result = [(ranks, ranks.first()) for ranks in groups.values()]
    return sorted(result, key=lambda g: g[1])


# vi: ts=4 sw=4 expandtab

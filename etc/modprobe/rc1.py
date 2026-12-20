#############################################################
# Copyright 2025 Lawrence Livermore National Security, LLC
# (c.f. AUTHORS, NOTICE.LLNS, COPYING)
#
# This file is part of the Flux resource manager framework.
# For details, see https://github.com/flux-framework.
#
# SPDX-License-Identifier: LGPL-3.0
##############################################################

import errno
import os
import sys
from pathlib import Path
from subprocess import Popen

import flux.kvs
import flux.subprocess as sp
from flux.modprobe import run_all_rc_scripts, task
from flux.testing.fake_resources import InjectFakeResources


def setup(context):

    backing_module = context.attr_get("content.backing-module")
    if backing_module is not None:
        context.set_alternative("content-backing", backing_module)

    context.load_modules(
        [
            "content",
            "heartbeat",
            "cron",
            "content-backing",
            "kvs",
            "kvs-watch",
            "sdbus",
            "sdbus-sys",
            "sdexec",
            "resource",
            "job-manager",
            "job-list",
            "job-info",
            "job-ingest",
            "job-exec",
        ]
    )

    # Legacy config: If FLUX_SCHED_MODULE=none, no sched modules are loaded.
    if os.environ.get("FLUX_SCHED_MODULE") != "none":
        context.load_modules(["sched", "feasibility"])


@task(
    "check-restore",
    ranks="0",
    before=["content-backing"],
    needs=["content-backing"],
    needs_attrs=["content.restore"],
)
def check_restore(context):
    dumpfile = context.attr_get("content.restore")
    dumplink = None

    if dumpfile == "auto":
        statedir = "."
        if context.attr_get("statedir-cleanup") == "0":
            statedir = context.attr_get("statedir")
        dumplink = Path(f"{statedir}/dump/RESTORE")
        if dumplink.is_symlink():
            dumpfile = dumplink.resolve()
        else:
            dumpfile = None
            dumplink = None

    if dumpfile:
        dumpfile = Path(dumpfile)
        context.setopt("content-backing", "truncate")

    context.set("dumpfile", dumpfile)
    context.set("dumplink", dumplink)


@task(
    "restore",
    ranks="0",
    before=["kvs"],
    after=["content-backing", "check-restore"],
    requires=["check-restore", "content-backing"],
    needs=["content-backing", "check-restore"],
    needs_attrs=["content.restore"],
)
def restore(context):
    dumpfile = context.get("dumpfile", None)
    dumplink = context.get("dumplink", None)
    if not dumpfile:
        return
    print(f"restoring content from {dumpfile}")
    if dumpfile.exists():
        cmd = f"flux restore --sd-notify --quiet --checkpoint --size-limit=100M {dumpfile}"
        context.bash(cmd)
        context.set("dump_restored", True)
    if dumplink and dumplink.exists():
        dumplink.unlink()


@task(
    "post-start-event",
    ranks="0",
    requires=["kvs"],
    after=["content-backing", "kvs"],
    needs=["content-backing"],
)
def post_start_event(context):
    context.bash("flux startlog --post-start-event")


@task(
    "check-clean-shutdown",
    ranks="0",
    after=["post-start-event"],
    requires=["post-start-event"],
    needs=["content-backing"],
)
def check_clean_shutdown(context):
    context.bash("""
    if ! flux startlog --check --quiet; then
        echo "Flux was not shut down properly.  Data may have been lost."
    fi
    """)


# The most common scenario we want to fsck is when the flux instance
# was not shut down cleanly.  In other words, when:
#
# A) a checkpoint exists
# B) a dump was not restored
#
# If a checkpoint does not exist, we can assume this is the first bootup
# of an instance.
#
# If a dump was restored, we can assume the prior instance was shutdown
# cleanly.
#
# Special case: no fsck in recovery mode
@task(
    "fsck",
    ranks="0",
    before=["kvs"],
    after=["content-backing", "restore"],
    requires=["content-backing"],
    needs=["content-backing"],
    needs_attrs=["!broker.recovery-mode"],
)
def fsck(context):
    try:
        flux.kvs.kvs_checkpoint_lookup(context.handle)
    except OSError as e:
        if e.errno != errno.ENOENT:
            raise
        return
    if not context.get("dump_restored", False):
        try:
            # Limit output to only core errors with --quiet
            context.bash("flux fsck --repair --job-aware --quiet")
        except RuntimeError:
            # disable content.dump in rc3
            context.handle.attr_remove("content.dump")
            raise


@task(
    "cron-load",
    ranks="0",
    after=["cron"],
    needs=["cron"],
    needs_attrs=["cron.directory"],
)
def cron_load(context):
    path = Path(context.attr_get("cron.directory"))
    if path.is_dir():
        for file in path.iterdir():
            if file.is_file():
                returncode = Popen(f"flux cron tab < {file}", shell=True).wait()
                if returncode != 0:
                    raise OSError(f"could not load crontab: {file}")


@task("push-cleanup", ranks="0")
def push_cleanup(context):
    if "FLUX_DISABLE_JOB_CLEANUP" in os.environ:
        return
    context.rpc(
        "runat.push",
        {
            "name": "cleanup",
            "commands": [
                "flux queue idle --quiet",
                "flux cancel --user=all --quiet --states RUN",
                "flux resource acquire-mute",
                "flux queue stop --quiet --all --nocheckpoint",
            ],
        },
    ).get()


@task(
    "slurm-expiration-sync", ranks="0", needs_env=["SLURM_JOB_ID"], after=["resource"]
)
def slurm_expiration_sync(context):
    # Check for valid SLURM_JOB_ID before proceeding:
    try:
        jobid = int(context.getenv("SLURM_JOB_ID"))
    except ValueError:
        print("invalid SLURM_JOB_ID. Skipping expiration sync", file=sys.stderr)
        return

    # Force libyogrt backend to flux
    context.setenv("YOGRT_BACKEND", "flux")

    # Launch helper
    sp.rexec_bg(
        context.handle,
        ["flux", "slurm-expiration-sync", f"--jobid={jobid}"],
        label="slurm-sync",
    )


@task(
    "fake-resources",
    ranks="0",
    before=["resource"],
    after=["kvs"],
    needs_config=["fake-resources"],
)
def fake_resources(context):
    """
    Encode synthetic R from the [fake-resources] config table and write it
    to ``resource.R`` in the KVS, then set resource module options that
    prevent verification of the synthetic R against the host's real hwloc
    topology.
    """
    cfg = context.conf_get("fake-resources", {})

    if "nnodes" not in cfg:
        raise RuntimeError("[fake-resources] table requires the 'nnodes' key")

    InjectFakeResources(
        nodes=cfg["nnodes"],
        cores_per_node=cfg.get("cores-per-node", 64),
        gpus_per_node=cfg.get("gpus-per-node", 0),
        host_prefix=cfg.get("host-prefix", "fake"),
        hwloc_xml_path=cfg.get("hwloc-xml-path"),
        amender=cfg.get("amend-r"),
        log=print,
    ).install(context.handle)

    context.setopt("resource", "monitor-force-up noverify", overwrite=True)


@task(
    "amend-R",
    ranks="0",
    after=["resource"],
    before=["sched", "feasibility"],
    needs_config=["resource.amend-r"],
)
def amend_R(context):
    """
    Amend R using the amender named by resource.amend-r and send it to the
    resource module with resource.amend. See flux-config-resource(5).

    While resource.amend-r is set, the resource module holds its first
    resource.acquire response until this task completes, which covers
    acquire clients not listed in before=. The before= remains because a
    scheduler module that blocks in resource.acquire while loading would
    otherwise wait on the hold, occupying a modprobe worker thread (and
    delaying the rest of rc1) until this task finishes. This task depends
    only on the resource module, so it runs concurrently with unrelated
    tasks and never waits on a scheduler.

    The amender is called with keyword arguments only: amend(R,
    topo_get=topo_get) for a real instance, where topo_get fetches
    resource.topo-get from the ranks requested. With [fake-resources],
    fake ranks are not brokers, so it is called with amend(R,
    hwloc_xml=XML), where XML is the contents of fake-resources.hwloc-xml-path
    or None. A fake-resources.amend-r amender runs earlier, in the
    fake-resources task, and this task then replaces its scheduling key.
    """
    # Imported here so instances without resource.amend-r do not pay for them
    from collections.abc import Mapping

    from flux.idset import IDset
    from flux.resource import ResourceJournalConsumer
    from flux.resource.amend import load_amender

    try:
        amender = load_amender(context.conf_get("resource.amend-r"))

        #  The resource-define event carries R once it is defined, whatever
        #  its source.
        consumer = ResourceJournalConsumer(context.handle).start()
        try:
            while True:
                event = consumer.poll()
                if event is None:
                    raise RuntimeError("resource journal ended before R was defined")
                if event.name == "resource-define":
                    R = event.R
                    break
        finally:
            consumer.stop()

        # Any inherited scheduling key is replaced, so do not pass it on
        R = {k: v for k, v in R.items() if k != "scheduling"}

        if context.conf_get("fake-resources") is not None:
            xml = None
            xml_path = context.conf_get("fake-resources.hwloc-xml-path")
            if xml_path is not None:
                with open(xml_path) as f:
                    xml = f.read()
            kwargs = {"hwloc_xml": xml}
        else:

            def topo_get(ranks):
                # Issue all requests before getting any response
                futures = {
                    r: context.rpc("resource.topo-get", nodeid=r)
                    for r in IDset(str(ranks))
                }
                return {r: f.get_str() for r, f in futures.items()}

            kwargs = {"topo_get": topo_get}

        try:
            R = amender(R, **kwargs)
        except TypeError as exc:
            if "unexpected keyword argument" not in str(exc):
                raise
            raise RuntimeError(
                f"amender does not accept {', '.join(kwargs)}: {exc}"
            ) from exc
        if not isinstance(R, Mapping):
            raise RuntimeError(f"amender returned {type(R).__name__}, expected R")
        if R.get("scheduling") is None:
            raise RuntimeError("amender did not set R.scheduling")
    except RuntimeError as exc:
        raise RuntimeError(f"resource.amend-r: {exc}") from exc
    context.rpc("resource.amend", {"scheduling": R["scheduling"]}, nodeid=0).get()


@task("run-all-rc1", after=["*"])
def run_all_rc1(context):
    run_all_rc_scripts(1)

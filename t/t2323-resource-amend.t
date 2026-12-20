#!/bin/sh

test_description='Test resource.amend RPC and resource.amend-r'

# Append --logfile option if FLUX_TESTS_LOGFILE is set in environment:
test -n "$FLUX_TESTS_LOGFILE" && set -- "$@" --logfile
. $(dirname $0)/sharness.sh

test_under_flux 2 full

# Usage: amend_onrank RANK JSON
amend_onrank() {
	flux python -c "import flux,json; print(flux.Flux().rpc(\"resource.amend\",json.loads('$2'),nodeid=$1).get())"
}
# Usage: amend JSON
amend() {
	amend_onrank 0 "$1"
}

test_expect_success 'resource.amend fails without resource.amend-r' '
	test_must_fail amend "{\"scheduling\": {}}" 2>noopt.err &&
	test_debug "cat noopt.err" &&
	grep "requires resource.amend-r" noopt.err
'
test_expect_success 'unload the scheduler and reload resource with amend-r' '
	flux module remove sched-simple &&
	flux config load <<-EOF &&
	[resource]
	amend-r = "unused"
	EOF
	flux module reload resource &&
	flux resource eventlog >define.log &&
	grep resource-define define.log
'
test_expect_success 'resource.amend fails on rank > 0' '
	test_must_fail amend_onrank 1 "{\"scheduling\": {}}" 2>rank.err &&
	test_debug "cat rank.err" &&
	grep "only available on rank 0" rank.err
'
test_expect_success 'resource.amend fails with bad payload' '
	test_must_fail amend "{}" 2>payload.err &&
	test_debug "cat payload.err" &&
	grep "Protocol error" payload.err
'
test_expect_success 'resource.amend fails with non-object scheduling key' '
	test_must_fail amend "{\"scheduling\": 1}" 2>type.err &&
	test_debug "cat type.err" &&
	grep "must be an object" type.err
'
test_expect_success 'resource.amend fails for a guest' '
	test_must_fail bash -c "FLUX_HANDLE_ROLEMASK=0x2 \
	    flux python -c \"import flux; \
	    flux.Flux().rpc(\\\"resource.amend\\\", {\\\"scheduling\\\": {}}, \
	    nodeid=0).get()\"" 2>guest.err &&
	test_debug "cat guest.err" &&
	grep "requires owner credentials" guest.err
'
test_expect_success 'resource.acquire response is held until resource.amend' '
	cat >acquire-amend.py <<-EOF &&
	import flux, json
	from flux.constants import FLUX_RPC_STREAMING
	h = flux.Flux()
	f = h.rpc("resource.acquire", flags=FLUX_RPC_STREAMING)
	#  A resource-update event for an expiration update must neither
	#  release the held response nor prevent amend
	h.rpc("resource.expiration-update", {"expiration": 0.}).get()
	if f.is_ready():
	    raise RuntimeError("acquire response was not held")
	h.rpc("resource.amend", {"scheduling": {"y": 2}}).get()
	print(json.dumps(f.get()["resources"]))
	EOF
	flux python acquire-amend.py >acquired.R &&
	test_debug "jq -S . acquired.R" &&
	jq -e ".scheduling == {\"y\": 2}" acquired.R
'
test_expect_success 'resource-amend event was posted after resource-define' '
	flux resource eventlog >amend.log &&
	test_debug "cat amend.log" &&
	grep "resource-amend" amend.log &&
	grep -n resource-define amend.log | tail -1 | cut -d: -f1 >def.line &&
	grep -n resource-amend amend.log | cut -d: -f1 >amend.line &&
	test $(cat amend.line) -gt $(cat def.line)
'
test_expect_success 'amended R is in the KVS' '
	flux kvs get resource.R | jq -e ".scheduling == {\"y\": 2}"
'
test_expect_success 'resource.amend is accepted only once' '
	test_must_fail amend "{\"scheduling\": {\"z\": 3}}" 2>again.err &&
	test_debug "cat again.err" &&
	grep "accepted only once" again.err &&
	flux kvs get resource.R | jq -e ".scheduling == {\"y\": 2}"
'
test_expect_success 'amended R persists across resource module reload' '
	flux config load </dev/null &&
	flux module reload resource &&
	flux kvs get resource.R | jq -e ".scheduling == {\"y\": 2}" &&
	flux python -c "
import flux, json
from flux.constants import FLUX_RPC_STREAMING
f = flux.Flux().rpc(\"resource.acquire\", flags=FLUX_RPC_STREAMING)
print(json.dumps(f.get()[\"resources\"]))
" >reloaded.R &&
	jq -e ".scheduling == {\"y\": 2}" reloaded.R
'
test_expect_success 'reload sched-simple' '
	flux module reload resource &&
	flux module load sched-simple
'
# Cores per node (all test brokers have the same resources)
ncores=$(( $(flux resource list -no {ncores}) / $(flux resource list -no {nnodes}) ))
test $ncores -ge 2 && test_set_prereq CORES2
test $ncores -ge 3 && test_set_prereq CORES3

# Print the cores in R.scheduling.children[0] of R on stdin
topo_cores() {
	jq -r "[.scheduling.children[0].topo | .. | .cores? // empty] | join(\",\")"
}

test_expect_success 'create amend-r configs' '
	cat >amend.toml <<-EOF &&
	[modules]
	alternatives.sched = "sched-simple"
	[resource]
	amend-r = "flux.resource.TreePool:amend"
	EOF
	cat >bad-amend.toml <<-EOF &&
	[resource]
	amend-r = "NoSuchAmender"
	EOF
	cat >no-sched.py <<-EOF &&
	def amend(R, topo_get=None):
	    return R
	EOF
	cat >no-sched.toml <<-EOF &&
	[resource]
	amend-r = "$(pwd)/no-sched.py"
	EOF
	cat >legacy.py <<-EOF &&
	def amend(R, hwloc_xml=None):
	    R["scheduling"] = {"writer": "legacy"}
	    return R
	EOF
	cat >legacy.toml <<-EOF
	[resource]
	amend-r = "$(pwd)/legacy.py"
	EOF
'
test_expect_success 'amend-r amends R in an exclusive alloc instance' '
	flux alloc -N1 --conf=amend.toml \
	    flux kvs get resource.R >exclusive.R &&
	test_debug "jq -S . exclusive.R" &&
	jq -e ".scheduling.writer == \"TreePool\"" exclusive.R &&
	jq -e ".scheduling.children[0].ranks == \"0\"" exclusive.R
'
test_expect_success 'sched-simple selects TreePool from the amended R' '
	flux alloc -N1 --conf=amend.toml flux dmesg -H >exclusive.dmesg &&
	test_debug "cat exclusive.dmesg" &&
	grep "pool-class=TreePool" exclusive.dmesg
'
test_expect_success 'resource-amend event is in the instance eventlog' '
	flux alloc -N1 --conf=amend.toml flux resource eventlog >inst.log &&
	test_debug "cat inst.log" &&
	grep "resource-amend" inst.log
'
test_expect_success 'amend-r works in an instance with two nodes' '
	flux alloc -N2 --exclusive --conf=amend.toml \
	    flux kvs get resource.R >two.R &&
	test_debug "jq -S . two.R" &&
	jq -e ".scheduling.writer == \"TreePool\"" two.R &&
	jq -e ".scheduling.children | length >= 1" two.R
'
test_expect_success CORES2 'partial alloc instance topology matches allocated cores' '
	flux alloc -n1 -c2 --conf=amend.toml \
	    flux kvs get resource.R >partial.R &&
	test_debug "jq -S . partial.R" &&
	test "$(topo_cores <partial.R)" = "0-1"
'
test_expect_success CORES3 'nested alloc instance replaces inherited scheduling key' '
	flux alloc -n1 -c3 --conf=amend.toml \
	    flux alloc -n1 -c1 --conf=$(pwd)/amend.toml \
	        flux kvs get resource.R >nested.R &&
	test_debug "jq -S . nested.R" &&
	test "$(topo_cores <nested.R)" = "0"
'
test_expect_success 'an amender without topo_get fails instance startup' '
	test_must_fail flux alloc -N1 --conf=legacy.toml true 2>legacy.err &&
	test_debug "cat legacy.err" &&
	grep "resource.amend-r: amender does not accept topo_get" legacy.err
'
test_expect_success 'amend-r with unknown amender fails instance startup' '
	test_must_fail flux alloc -N1 --conf=bad-amend.toml true 2>bad.err &&
	test_debug "cat bad.err" &&
	grep "resource.amend-r: " bad.err
'
test_expect_success 'amend-r without scheduling key result fails startup' '
	test_must_fail flux alloc -N1 --conf=no-sched.toml true 2>nosched.err &&
	test_debug "cat nosched.err" &&
	grep "did not set R.scheduling" nosched.err
'
test_expect_success 'resource.amend-r with fake resources uses hwloc-xml-path' '
	flux start \
	    --conf=fake-resources.nnodes=4 \
	    --conf=fake-resources.hwloc-xml-path=${SHARNESS_TEST_SRCDIR}/hwloc-data/sierra.xml \
	    --conf=resource.amend-r=flux.resource.TreePool:amend \
	    flux kvs get resource.R >fake.R &&
	test_debug "jq -S . fake.R" &&
	jq -e ".scheduling.writer == \"TreePool\"" fake.R &&
	jq -e ".scheduling.children[0].ranks == \"0-3\"" fake.R
'
test_expect_success 'resource.amend-r with fake resources and no XML fails' '
	test_must_fail flux start \
	    --conf=fake-resources.nnodes=4 \
	    --conf=resource.amend-r=flux.resource.TreePool:amend \
	    true 2>fakenoxml.err &&
	test_debug "cat fakenoxml.err" &&
	grep "did not set R.scheduling" fakenoxml.err
'
test_expect_success 'installed treepool config selects TreePool' '
	flux alloc -N1 --conf=treepool flux dmesg -H >treepool.dmesg &&
	test_debug "cat treepool.dmesg" &&
	grep "pool-class=TreePool" treepool.dmesg
'
test_done

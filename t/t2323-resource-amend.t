#!/bin/sh

test_description='Test resource.amend RPC and resource.amend-r hold'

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
test_done

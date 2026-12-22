#!/bin/sh

test_description='Test that GPU ids in hwloc XML match R in subinstances'

. $(dirname $0)/sharness.sh

# tuo.SPX.xml: 4 packages with 1 GPU each, 0000:02:00.0 to 0003:02:00.0.
# Restricting the topology to cores of package 0 reorders the GPUs of the
# other packages in hwloc walk order, so a subinstance with those cores and
# GPU 3 only matches R if its XML records Flux GPU ids.
export FLUX_HWLOC_XMLFILE=${SHARNESS_TEST_SRCDIR}/hwloc-data/tuo.SPX.xml
export FLUX_HWLOC_XMLFILE_NOT_THISSYSTEM=1

# Configure all GPUs and 13 of 96 cores on 2 fake nodes:
mkdir -p conf conf1
flux R encode -r 0-1 -c 0-12 -g 0-3 -H testhost-amd,testhost-amd \
	>conf/R.json
cat >conf/resource.toml <<EOF
[resource]
noverify = true
path = "$(pwd)/conf/R.json"
EOF
flux R encode -r 0 -c 0-12 -g 0-3 -H testhost-amd >conf1/R.json
sed s/conf/conf1/ conf/resource.toml >conf1/resource.toml
mkdir -p conf3
flux R encode -r 0-2 -c 0-12 -g 0-3 -H testhost-amd,testhost-amd,testhost-amd \
	>conf3/R.json
sed s/conf/conf3/ conf/resource.toml >conf3/resource.toml

test_under_flux 2 full --config-path=$(pwd)/conf

test_expect_success 'create script to print GPU PCI addresses from XML' '
	cat >gpu-pci.py <<-EOF
	import flux
	from flux.sdexec.map import HwlocMapper
	h = flux.Flux()
	for rank in range(int(h.attr_get("size"))):
	    xml = h.rpc("resource.topo-get", nodeid=rank).get_str()
	    print(rank, " ".join(HwlocMapper(xml)._all_gpu_addrs()))
	EOF
'
test_expect_success 'create script to print GPU visibility variables' '
	cat >gpu-env.sh <<-"EOF" &&
	#!/bin/sh
	flux run -N1 -n1 -g1 sh -c \
	    "echo CUDA=\${CUDA_VISIBLE_DEVICES-unset} \
	    ROCR=\${ROCR_VISIBLE_DEVICES-unset}"
	EOF
	chmod +x gpu-env.sh
'
test_expect_success 'top level XML has GPUs in PCI order' '
	flux python gpu-pci.py >top.out &&
	test_debug "cat top.out" &&
	cat >top.exp <<-EOF &&
	0 0000:02:00.0 0001:02:00.0 0002:02:00.0 0003:02:00.0
	1 0000:02:00.0 0001:02:00.0 0002:02:00.0 0003:02:00.0
	EOF
	test_cmp top.exp top.out
'
test_expect_success 'run a job using GPUs 0-2 and some cores' '
	jobid=$(flux submit -N2 -n2 -c3 -g3 sleep inf) &&
	flux job wait-event -t 30 $jobid start
'
test_expect_success 'partial node subinstance has GPU 3 in R and XML' '
	flux alloc -N2 -n2 -c2 -g1 \
		sh -c "flux resource list -no {rlist}; flux python gpu-pci.py" \
		>alloc.out &&
	test_debug "cat alloc.out" &&
	cat >alloc.exp <<-EOF &&
	rank[0-1]/core[0-1],gpu3
	0 0000:02:00.0 0001:02:00.0 0002:02:00.0 0003:02:00.0
	1 0000:02:00.0 0001:02:00.0 0002:02:00.0 0003:02:00.0
	EOF
	test_cmp alloc.exp alloc.out
'
test_expect_success 'constrained subinstance has GPU 0 in R and only GPU 3 in XML' '
	flux alloc -N2 -n2 -c2 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		sh -c "flux resource list -no {rlist}; flux python gpu-pci.py" \
		>constrained.out &&
	test_debug "cat constrained.out" &&
	cat >constrained.exp <<-EOF &&
	rank[0-1]/core[0-1],gpu0
	0 0003:02:00.0
	1 0003:02:00.0
	EOF
	test_cmp constrained.exp constrained.out
'
test_expect_success 'constrained subinstance has parent-gpu-ids attribute' '
	flux alloc -N2 -n2 -c2 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		flux exec -r all flux getattr parent-gpu-ids >ids.out &&
	test_debug "cat ids.out" &&
	printf "3\n3\n" >ids.exp &&
	test_cmp ids.exp ids.out
'
test_expect_success 'unconstrained subinstance has no parent-gpu-ids' '
	test_must_fail flux alloc -N1 -n1 -c2 -g1 \
		flux getattr parent-gpu-ids
'
test_expect_success 'constrained subinstance has GPU 3 after resource reload' '
	cat >reload.sh <<-EOF &&
	flux module reload resource
	flux python gpu-pci.py
	EOF
	flux alloc -N1 -n1 -c2 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		sh reload.sh >reload.out &&
	test_debug "cat reload.out" &&
	echo 0 0003:02:00.0 >reload.exp &&
	test_cmp reload.exp reload.out
'
test_expect_success 'nested subinstance of constrained subinstance has GPU 3' '
	flux alloc -N2 -n2 -c2 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		flux alloc -N2 -n2 -c1 -g1 \
		sh -c "flux resource list -no {rlist}; flux python gpu-pci.py" \
		>nested.out &&
	test_debug "cat nested.out" &&
	cat >nested.exp <<-EOF &&
	rank[0-1]/core0,gpu0
	0 0003:02:00.0
	1 0003:02:00.0
	EOF
	test_cmp nested.exp nested.out
'
test_expect_success 'subinstance with norestrict has GPU 3 in R and XML' '
	flux alloc -N2 -n2 -c2 -g1 --conf=resource.norestrict=true \
		sh -c "flux resource list -no {rlist}; flux python gpu-pci.py" \
		>norestrict.out &&
	test_debug "cat norestrict.out" &&
	test_cmp alloc.exp norestrict.out
'
test_expect_success 'subinstance with rediscover has GPUs matching XML' '
	flux alloc -N1 -n1 -c2 -g1 --conf=resource.rediscover=true \
		sh -c "flux resource list -no {rlist}; flux python gpu-pci.py" \
		>rediscover.out &&
	test_debug "cat rediscover.out" &&
	cat >rediscover.exp <<-EOF &&
	rank0/core[0-95],gpu[0-3]
	0 0000:02:00.0 0001:02:00.0 0002:02:00.0 0003:02:00.0
	EOF
	test_cmp rediscover.exp rediscover.out
'
test_expect_success 'unconstrained subinstance sets GPU 3 visible' '
	flux alloc -N1 -n1 -c2 -g1 ./gpu-env.sh >env.out &&
	test_debug "cat env.out" &&
	echo CUDA=unset ROCR=3 >env.exp &&
	test_cmp env.exp env.out
'
test_expect_success 'constrained subinstance sets GPU 0 visible' '
	flux alloc -N1 -n1 -c2 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		./gpu-env.sh >env-constrained.out &&
	test_debug "cat env-constrained.out" &&
	echo CUDA=unset ROCR=0 >env-constrained.exp &&
	test_cmp env-constrained.exp env-constrained.out
'
test_expect_success 'cancel job' '
	flux cancel --all &&
	flux job wait-event -t 30 $jobid clean
'
test_expect_success 'create topology where GPU 3 is the only NVIDIA GPU' '
	sed "/pci_busid=\"0003:02:00.0\"/s/\[1002:74a0\] \[1002:74a0\]/[10de:2330] [10de:2330]/" \
		$FLUX_HWLOC_XMLFILE >mixed.xml &&
	test_must_fail test_cmp $FLUX_HWLOC_XMLFILE mixed.xml
'
test_expect_success 'gpu-env=auto selects nvidia for GPU 3 in subinstances' '
	cat >mixed.sh <<-EOF &&
	flux submit -n1 -c3 -g3 sleep inf >/dev/null
	flux alloc -n1 -c2 -g1 ./gpu-env.sh
	flux alloc -n1 -c2 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		./gpu-env.sh
	flux cancel --all
	EOF
	FLUX_HWLOC_XMLFILE=$(pwd)/mixed.xml \
		flux start --config-path=$(pwd)/conf1 sh mixed.sh >mixed.out &&
	test_debug "cat mixed.out" &&
	cat >mixed.exp <<-EOF &&
	CUDA=3 ROCR=unset
	CUDA=0 ROCR=unset
	EOF
	test_cmp mixed.exp mixed.out
'
# On 3 ranks in a chain (kary:1), so rank 2 gets parent GPU ids from rank 1
# rather than rank 0, hold different GPUs on each rank, so a constrained
# subinstance gets GPU 3 on rank 0, GPU 1 on rank 1, and GPU 0 on rank 2.
test_expect_success 'constrained subinstance has the right GPU on each rank' '
	cat >ranks.sh <<-EOF &&
	flux submit --requires=rank:0 -n1 -c3 -g3 sleep inf >/dev/null
	flux submit --requires=rank:1 -n1 -c1 -g1 sleep inf >/dev/null
	flux alloc -N3 -n3 -c2 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		--broker-opts=-Stbon.topo=kary:1 \
		sh -c "flux resource list -no {rlist}; flux python gpu-pci.py"
	flux cancel --all
	EOF
	flux start -s3 -Stbon.topo=kary:1 --config-path=$(pwd)/conf3 \
		sh ranks.sh >ranks.out &&
	test_debug "cat ranks.out" &&
	cat >ranks.exp <<-EOF &&
	rank[0-2]/core[0-1],gpu0
	0 0003:02:00.0
	1 0001:02:00.0
	2 0000:02:00.0
	EOF
	test_cmp ranks.exp ranks.out
'
# Hold GPUs 0-1, so a constrained subinstance gets GPUs 2-3 as 0-1. In it,
# hold GPU 0, so a constrained subinstance of that gets GPU 3 as 0.
test_expect_success 'constrained subinstance of constrained subinstance has GPU 3' '
	cat >inner.sh <<-EOF &&
	flux submit -n1 -c1 -g1 sleep inf >/dev/null
	flux alloc -n1 -c1 -g1 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		sh -c "flux resource list -no {rlist}; flux python gpu-pci.py"
	flux cancel --all
	EOF
	cat >outer.sh <<-EOF &&
	flux submit -n1 -c1 -g2 sleep inf >/dev/null
	flux alloc -n1 -c3 -g2 \
		--setattr=exec.bulkexec.test-constrained-resources=1 \
		sh inner.sh
	flux cancel --all
	EOF
	flux start --config-path=$(pwd)/conf1 sh outer.sh >nested2.out &&
	test_debug "cat nested2.out" &&
	cat >nested2.exp <<-EOF &&
	rank0/core0,gpu0
	0 0003:02:00.0
	EOF
	test_cmp nested2.exp nested2.out
'
# XML saved from a deeper instance has FluxGPU labels the top level can't
# replace. Make them invalid, so readers fall back to walk order.
test_expect_success 'create topology with invalid labels of a deeper instance' '
	sed "s|<info name=\"Backend\" value=\"RSMI\"/>|&<info name=\"FluxGPU.5\" value=\"x\"/>|" \
		$FLUX_HWLOC_XMLFILE >stale.xml &&
	test $(grep -c FluxGPU.5 stale.xml) -eq 4
'
test_expect_success 'instance starts with GPUs in walk order and warns' '
	cat >stale.sh <<-EOF &&
	flux resource list -no {rlist}
	flux python gpu-pci.py
	flux dmesg -H | grep "not labeling GPUs" | sed "s/.*not labeling/not labeling/"
	EOF
	FLUX_HWLOC_XMLFILE=$(pwd)/stale.xml \
		flux start --config-path=$(pwd)/conf1 sh stale.sh >stale.out &&
	test_debug "cat stale.out" &&
	cat >stale.exp <<-EOF &&
	rank0/core[0-12],gpu[0-3]
	0 0000:02:00.0 0001:02:00.0 0002:02:00.0 0003:02:00.0
	not labeling GPUs in hwloc XML: GPUs already have FluxGPU.5 labels
	EOF
	test_cmp stale.exp stale.out
'
test_done

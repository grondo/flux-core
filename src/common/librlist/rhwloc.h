/************************************************************\
 * Copyright 2020 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, COPYING)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\************************************************************/

#ifndef HAVE_UTIL_RHWLOC_H
#define HAVE_UTIL_RHWLOC_H 1

#include <hwloc.h>
#include <jansson.h>
#include <flux/idset.h>

#include "src/common/libflux/types.h" /* flux_error_t */

typedef enum {
    RHWLOC_NO_RESTRICT = 0x1
} rhwloc_flags_t;

/*  Load local topology with Flux standard flags and filtering
 */
hwloc_topology_t rhwloc_local_topology_load (rhwloc_flags_t flags);

/*  As above, but return hwloc_topoology_t from XML
 *  Topology is restricted to current CPU binding unless RHWLOC_NO_RESTRICT
 *  flag is used.
 */
hwloc_topology_t rhwloc_xml_topology_load (const char *xml,
                                           rhwloc_flags_t flags);

/*  Load local topology and return XML as allocated string
 */
char *rhwloc_local_topology_xml (rhwloc_flags_t flags);

/*  Restrict an XML topology to current CPU binding and return result.
 */
char *rhwloc_topology_xml_restrict (const char *xml);

/*  Return HostName from an hwloc topology object
 */
const char *rhwloc_hostname (hwloc_topology_t topo);

/*  Return the union of cpusets for the cores in idset string `cores`.
 *  Returns heap-allocated hwloc_cpuset_t, or NULL on error.
 *  Caller must free with hwloc_bitmap_free().
 */
hwloc_cpuset_t rhwloc_cores_to_cpuset (hwloc_topology_t topo,
                                       const char *cores,
                                       flux_error_t *errp);

/*  Return idset string for cores in hwloc topology object.
 *  If cpuset is non-NULL, only include cores whose cpuset is included in it.
 */
char * rhwloc_core_idset_string (hwloc_topology_t topo,
                                   hwloc_bitmap_t cpuset);

/*  Walk obj's parent chain and return the first HWLOC_OBJ_PCI_DEVICE
 *  ancestor, or NULL if none.
 */
hwloc_obj_t rhwloc_osdev_get_pcidev (hwloc_obj_t obj);

/*  Return heap-allocated array of unique compute GPU osdev objects from topo
 *  ordered by Flux GPU id (see rhwloc_gpu_label() below), one per physical
 *  GPU (deduplicated by PCI ancestor).  Sets *count_out to the number of
 *  entries.  Returns NULL with *count_out == 0 when no GPUs are present.
 *  Caller must free().
 */
hwloc_obj_t *rhwloc_gpu_objects (hwloc_topology_t topo, int *count_out);

/*  Add a FluxGPU.<level> info attribute to each GPU in topo, set to the
 *  GPU id used by the Flux instance at that level, or -1 if the instance
 *  can't use the GPU. GPUs are first numbered the way the closest
 *  enclosing instance with labels did, usually the instance at level-1,
 *  or in walk order if there are no labels, which is how older Flux
 *  numbers GPUs. If ids is NULL, GPUs keep those ids. Otherwise ids are
 *  GPU ids in that numbering, and those GPUs are renumbered 0..N-1 in
 *  order. All other GPUs are labeled -1. Topologies with no GPUs are left
 *  as is. Labels are never replaced, so fail with EEXIST if any GPU has
 *  labels at this level or above, e.g. in XML saved from a deeper
 *  instance. Fail with EINVAL if level < 0 or level is too deep.
 *
 *  Labels must be added before the topology is restricted, since
 *  restricting reorders GPUs.
 *
 *  rhwloc_gpu_objects() and all functions using it order GPUs by the
 *  labels of the highest level on the first GPU, which is the innermost
 *  instance that added labels, leaving out GPUs labeled -1. They use walk
 *  order if there are no labels, or if those labels are missing on some
 *  GPUs or don't number them 0..N-1.
 */
int rhwloc_gpu_label (hwloc_topology_t topo,
                      int level,
                      const struct idset *ids,
                      flux_error_t *errp);

/*  As above, but load topology from xml and return labeled XML.
 *  Caller must free result.
 */
char *rhwloc_gpu_label_xml (const char *xml,
                            int level,
                            const struct idset *ids,
                            flux_error_t *errp);

/*  Return idset string for all GPUs in hwloc topology object
 */
char * rhwloc_gpu_idset_string (hwloc_topology_t topo);

/*  PCI vendor ids returned by rhwloc_gpu_vendor_id().
 *  AMD GPUs use the ATI vendor id, not the AMD CPU vendor id 0x1022.
 */
#define RHWLOC_PCI_VENDOR_AMD       0x1002
#define RHWLOC_PCI_VENDOR_NVIDIA    0x10de

/*  Return the PCI vendor id shared by the GPUs in ids, or by all GPUs in
 *  topo if ids is NULL, e.g. RHWLOC_PCI_VENDOR_AMD. GPU ids are indices
 *  into the array returned by rhwloc_gpu_objects(). Returns 0 if there
 *  are no GPUs, if an id is not in topo, if any GPU has no PCI device,
 *  or if GPUs come from different vendors.
 */
unsigned int rhwloc_gpu_vendor_id (hwloc_topology_t topo,
                                   const struct idset *ids);

/*  Return the count of resource "type" in topology topo. Takes any
 *  hwloc obj type string or "gpu" for supported GPU types.
 */
int rhwloc_count_type (hwloc_topology_t topo, const char *type);

/*  Return rlist object from local hwloc topology, or from xml if non-NULL.
 */
struct rlist *rlist_from_hwloc (int my_rank, const char *xml);

#endif /* !HAVE_UTIL_RHWLOC */

#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The programs and lists for the Pixel 10's GPU (drivers/gpu/pvr/program and job) on this machine:
# tools/pvr_program_test.c built against the headers under the address and undefined-behaviour sanitizers, its job run
# on tools/pvr_core_model.h's core.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/pvr-program-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -fsanitize=address,undefined \
		-fno-sanitize-recover=all -I "$1" -I tools tools/pvr_program_test.c -o "$2"
}
mkdir "$tmp/src" && cp drivers/gpu/pvr/hakios.pvr_*.h drivers/gpu/pvr/*/hakios.pvr_*.h "$tmp/src/"
build "$tmp/src" "$tmp/pvr_program_test"
"$tmp/pvr_program_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp/src/"*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/hakios.$1.h" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("pvr-program-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 20 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "pvr-program-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "pvr-program-test: caught: $4"
}
mistake pvr_usc 'address << 10' 'address << 11' 'the address from the wrong registers'
mistake pvr_usc 'bytes << 21' 'bytes / 4 << 21' 'words counted for bytes'
mistake pvr_usc '0x8000031cu | wait << 10' '0x8000031cu | wait << 11' 'the end waits for another counter'
mistake pvr_pds '(data / 2) << 3' 'data << 3' 'a constant named by its word'
mistake pvr_pds 'with << 11' 'with << 12' 'the second operand one bit off'
mistake pvr_pds '3u << lane' '1u << lane' 'half of the 64 bits put into the inputs'
mistake pvr_pds '(4 + 2 * (lane + 1))' '(4 + 2 * lane)' 'the halves the wrong way round'
mistake pvr_pds '(input / 4) << 13' 'input << 13' 'inputs counted in ones, not fours'
mistake pvr_pds '(temps + 1) / 2) << 33' '(temps + 1) / 2) << 32' 'the registers of a shader one bit off'
mistake pvr_cdm '((d->data_words + 3) / 4)' '(d->data_words / 4)' 'the last words of the data left out'
mistake pvr_cdm '((d->inputs + 1) / 2)' '(d->inputs / 2)' '... or the last input register'
mistake pvr_cdm 'out[n++] = d->groups[1] - 1;' 'out[n++] = d->groups[1];' 'one row of workgroups too many'
mistake pvr_cdm '(d->local[0] - 1) << 20 | (d->local[1] - 1) << 10' '(d->local[1] - 1) << 20 | (d->local[0] - 1) << 10' 'a workgroup lying on its side'
mistake pvr_cdm 'together < PVR_CDM_TASK ? together : 0' 'together' 'a full task not said as 0'
mistake pvr_cdm 'd->local[i] > PVR_CDM_GROUP_MOST / instances' 'd->local[i] * instances > PVR_CDM_GROUP_MOST' 'a workgroup so large that its size wraps'
mistake pvr_cdm 'PVR_CDM_FENCE | PVR_CDM_WAIT | (end' 'PVR_CDM_FENCE | (end' 'a fence that does not wait'
mistake pvr_cdm '(end ? PVR_CDM_END : 0)' '0' 'a list without an end'
mistake pvr_cdm '(end ? PVR_CDM_ALL_PROCESSORS : 0)' '0' 'the last fence for one processor only'
mistake pvr_cdm 'd->own ? PVR_CDM_SIDE_BY_SIDE_OWN : PVR_CDM_SIDE_BY_SIDE' 'PVR_CDM_SIDE_BY_SIDE' 'eight workgroups with memory of their own in a task'
mistake pvr_cdm '|| (d->meets && instances > PVR_CDM_TASK)' '' 'a large workgroup that meets beside another in a task'
mistake pvr_cdm '(d->meets && instances > PVR_CDM_TASK)' '(instances > PVR_CDM_TASK)' '... said of one that does not'
mistake pvr_cdm 'own = d->own != 0' 'own = 0' 'a workgroup without registers for its setup'
mistake pvr_cdm '!d->meets || tasks < 2' 'true || tasks < 2' 'workgroups that wait for each other for ever'
mistake pvr_cdm '!d->meets || tasks < 2' 'tasks < 2' 'few at once of those that never wait'
mistake pvr_cdm 'registers = d->temps + d->inputs' 'registers = d->temps' 'registers a task has for its inputs left out'
mistake pvr_cdm '(fit - 1) / (tasks - 1)' 'fit / tasks' 'fewer at once than are safe'
mistake pvr_cdm '(fit - 1) / (tasks - 1)' 'fit / (tasks - 1)' 'as many at once as have a task left waiting'
mistake pvr_cdm 'PVR_CDM_SHARED_ROOM / (groups + 1) + 1' 'PVR_CDM_SHARED_ROOM / (groups + 1)' 'room for one workgroup more than is safe'
mistake pvr_cdm 'out[n++] = (uint32_t)(d->arguments >> 32);
		out[n++] = (uint32_t)d->arguments;' 'out[n++] = (uint32_t)d->arguments;
		out[n++] = (uint32_t)(d->arguments >> 32);' 'arguments looked for at a turned round address'
mistake pvr_cdm '(d->arguments & 3) != 0' '0' 'arguments between two words'
mistake pvr_cdm '((registers + PVR_CDM_SHARED_UNIT - 1) / PVR_CDM_SHARED_UNIT)' '(registers / PVR_CDM_SHARED_UNIT)' 'the last shared registers not there'
mistake pvr_cdm 'data | PVR_CDM_ALL_PROCESSORS | after;' 'data | PVR_CDM_ALL_PROCESSORS;' 'caches written back while shaders still store'
mistake pvr_cdm 'data | PVR_CDM_ALL_PROCESSORS | after;' 'data | after;' 'shared registers of one processor'
mistake pvr_cdm 'PVR_CDM_LINK | (uint32_t)(to >> 32)' 'PVR_CDM_LINK' 'a list that goes on at the wrong place'
mistake pvr_launch 'PVR_PDS_UNLESS_SETUP(g->own ? 3 : 2)' 'PVR_PDS_UNLESS_SETUP(2)' 'an instance that takes part in the setup'
mistake pvr_launch '(g->meets ? PVR_GROUP_MEETS : 0)' '0' 'a workgroup that never meets'
mistake pvr_launch 'g->own ? group : 0' '0' 'a setup that is not told which workgroup it is for'
mistake pvr_launch 'g->own ? 4 : g->ids' 'g->ids' 'fewer inputs than a setup has'
mistake pvr_fwif_71_compute 'j->borders >> 2);' 'j->borders);' 'a table'\''s address not shifted'
mistake pvr_fwif_71_compute '(j->stack & 0xff) != 0' '(j->stack & 0x7f) != 0' 'a stack between two places'
mistake pvr_fwif_71_compute 'PVR71_CJ_TIMES, 1);' 'PVR71_CJ_TIMES, 0);' 'a list gone through no times'
mistake pvr_scratch 'w[1] = each;' 'w[1] = 0;' 'scratch without its size'
mistake pvr_fwif_71_compute '	body[PVR71_CJ_FLAGS / 4] = j->flags;' '' 'what the shaders do not told'
mistake pvr_scratch '(128u * each)' '(64u * each)' 'more tasks with scratch than there is of it'
mistake pvr_store_job 'code[0] = PVR_PDS_UNLESS_SETUP(2);' 'code[0] = PVR_PDS_UNLESS_SETUP(1);' 'the store left out: the setup'\''s shader instead'
mistake pvr_store_job '[2] = pvr_pds_inputs(0, 0), [3] = pvr_pds_inputs(2, 1),' '[2] = pvr_pds_inputs(0, 0), [3] = pvr_pds_inputs(2, 0),' 'inputs never said to be complete'
mistake pvr_store_job 'pvr_usc_end(PVR_USC_COUNTER_0);' 'pvr_usc_end(0);' 'a shader over before its store is'
mistake pvr_store_job 'pvr_usc_store(store, 0, 2, bytes);' 'pvr_usc_store(store, 2, 0, bytes);' 'the address stored at the value'
mistake pvr_store_job '.inputs = 4,' '.inputs = 2,' 'fewer inputs asked for than are filled'
mistake pvr_store_job '#define PVR_STORE_STACK         0x800u' '#define PVR_STORE_STACK         0x700u' 'the stack over the interrupted job'
mistake pvr_store_job '(target & (bytes - 1)) != 0' '0' 'a target between two words'
mistake pvr_store_job 'PVR_HEAP_PDS_SIZE - PVR_STORE_PDS_BYTES' 'PVR_HEAP_PDS_SIZE' 'programs over the end of their heap'
echo "pvr-program-test: $n mistakes, all caught"

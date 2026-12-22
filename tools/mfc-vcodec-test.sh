#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The S9's video codec behind the interface every codec of this kernel shares (drivers/media/mfc/hakios.mfc_vcodec.h),
# against the model firmware of tools/mfc-session-test.sh, under the sanitizers; then the same with one rule at a time
# broken. usage: tools/mfc-vcodec-test.sh
set -e
cd "$(dirname "$0")/.."
. tools/wave6/mutate.sh
sources="tools/mfc_vcodec_test.c tools/mfc-session/model.c"
subject=drivers/media/mfc/hakios.mfc_vcodec.h
run
mutant "ten bits in the table" 's/{ VCODEC_HEVC, false, 1u << VCODEC_NV12,/{ VCODEC_HEVC, false, 1u << VCODEC_NV12 | 1u << VCODEC_P010,/'
mutant "an encoder in the table" 's/{ VCODEC_H264, false,/{ VCODEC_H264, true,/'
mutant "a held frame as a wrong state" 's/return s->state == MFC_S_RUNNING ? VCODEC_E_BUSY : VCODEC_E_STATE;/return VCODEC_E_STATE;/'
mutant "a wrong state as a held frame" 's/return s->state == MFC_S_RUNNING ? VCODEC_E_BUSY : VCODEC_E_STATE;/return VCODEC_E_BUSY;/'
mutant "a dead block as a broken session" 's/return mfc_session_dead(s) ? VCODEC_E_DEAD : VCODEC_E_BROKEN;/return VCODEC_E_BROKEN;/'
mutant "a broken session as a dead block" 's/return mfc_session_dead(s) ? VCODEC_E_DEAD : VCODEC_E_BROKEN;/return VCODEC_E_DEAD;/'
mutant "a refused stream as the end" 's/case EBADMSG:   return VCODEC_E_STREAM;/case EBADMSG:   return VCODEC_E_BROKEN;/'
mutant "a new size as an error" 's/case ESTALE:    return VCODEC_E_RESIZED;/case ESTALE:    return VCODEC_E_STREAM;/'
mutant "no frame free as no memory" 's/case ENOSPC:    return VCODEC_E_FULL;/case ENOSPC:    return VCODEC_E_NOMEM;/'
mutant "a wrong state as a wrong number" 's/case ENXIO:     return VCODEC_E_STATE;/case ENXIO:     return VCODEC_E_ARG;/'
mutant "AV1 opened as HEVC" 's/^	if (c->codec != VCODEC_H264 \&\& c->codec != VCODEC_HEVC) {$/	if (0) {/'
mutant "P010 opened" 's/^	if (c->format != VCODEC_NV12) {$/	if (0) {/'
mutant "a session opened twice" 's/^	if (v->s.state != MFC_S_CLOSED \&\& !mfc_session_dead(&v->s)) {$/	if (0) {/'
mutant "HEVC opened as H.264" 's/c->codec == VCODEC_H264 ? MFC_STREAM_H264 : MFC_STREAM_HEVC/MFC_STREAM_H264/'
mutant "decode order not asked for" 's/if (e == 0 \&\& c->decode_order) {/if (0) {/'
mutant "the stream at the session's start" 's/\*at = v->s.cpb_at;/*at = v->s.ctx_at;/'
mutant "ten bits given to an eight-bit block" 's/probe->depth != 8 || //'
mutant "4:2:2 given to a 4:2:0 block" 's/ || probe->chroma != 1) {/) {/'
mutant "the processor's reading not compared" 's/probe != NULL ? &m : NULL);/NULL);/'
mutant "the crop's left not compared" 's/.crop_left = probe->crop_left/.crop_left = 2/'
mutant "the crop's top not compared" 's/.crop_top = probe->crop_top/.crop_top = 6/'
mutant "no buffers" 's/^		e = mfc_session_buffers(&v->s, &v->io);$//'
mutant "the crop's corner at 0" 's/.crop_x = v->s.crop_x, .crop_y = v->s.crop_y/.crop_x = 0, .crop_y = 0/'
mutant "planes as the size shown" 's/.y_bytes = v->s.plane0/.y_bytes = v->s.crop_w * v->s.crop_h/'
mutant "fewer frames than slots" 's/.frames = v->s.slots }/.frames = v->s.min_dpb }/'
mutant "a luma plane past 32 bits" 's/y > 0xffffffffu || //'
mutant "a chroma plane past 32 bits" 's/ || uv > 0xffffffffu//'
mutant "a sync frame not said" 's/(flags & VCODEC_SYNC) ? MFC_FRAME_SYNC : 0/0/'
mutant "a drain not said" 's/(flags & VCODEC_LAST) ? MFC_FRAME_LAST : 0/0/'
mutant "every frame taken" 's/out->taken = r.slot >= 0;/out->taken = true;/'
mutant "no frame taken" 's/out->taken = r.slot >= 0;/out->taken = false;/'
mutant "the end not told" 's/out->finished = r.finished;/out->finished = false;/'
mutant "damage not told" 's/out->damaged = r.shown_damaged;/out->damaged = false;/'
mutant "the shown frame is the one given" 's/v->s.slot_y\[r.shown_slot\]/y/'
mutant "the tag of the one given" 's/out->tag = r.shown_tag;/out->tag = tag;/'
mutant "frames that wait to be shown not held" 's/held = v->s.used | v->s.pending;/held = v->s.used;/'
mutant "references not held" 's/held = v->s.used | v->s.pending;/held = v->s.pending;/'
mutant "every frame ever given held" 's/(held & (1u << i)) \&\& //'
mutant "a flush that does nothing" 's/^	return VCODEC_E_NOTSUP;$/	return VCODEC_OK;/'
done_all

// SPDX-License-Identifier: MIT-0
/* tools/ios27/camera/camera_encode.h: the chip's H.264 encoder in this process (camera_encode.c), and films made with it (camera_film.c) */
#ifndef SCION_CAMERA_ENCODE_H
#define SCION_CAMERA_ENCODE_H

#include <stdbool.h>

/* the video block's H.264 encoder registered with VideoToolbox; false: this kernel has none (or mfc_enc=0) */
bool hakios_register_h264_encoder(void);
/* a session of VideoToolbox's holds the block now (else a film is made in software) */
bool hakios_h264_block_encodes(void);

/* cameracaptured, with that encoder: films as H.264 at 1280x720, once their classes are there; nothing without it */
void scioncam_film(bool encoder);

#endif

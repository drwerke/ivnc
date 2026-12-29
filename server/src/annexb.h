/* SPDX-License-Identifier: GPL-3.0-or-later */
/* From what a hardware encoder hands out (avcC and length prefixed NAL units)
 * to the Annex B stream of the Open H.264 encoding. */
#ifndef IVNC_ANNEXB_H
#define IVNC_ANNEXB_H

#include <stddef.h>
#include <stdint.h>

/* The parameter sets of an avcC record, each after a start code. *length_size
 * receives the size of the NAL length fields. Returns the bytes written, or -1
 * if the record is broken or there is no room. */
long annexb_headers(const uint8_t *avcc, size_t len, int *length_size,
                    uint8_t *out, size_t room);
/* The NAL units of one frame, each after a start code; -1 as above. */
long annexb_frame(const uint8_t *data, size_t len, int length_size,
                  uint8_t *out, size_t room);

#endif

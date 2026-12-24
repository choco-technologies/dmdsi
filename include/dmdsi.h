#ifndef DMDSI_H
#define DMDSI_H

/*
 * dmdsi - a display on the MIPI DSI host, as a DMDRVI driver (/dev/dmdsi0) with the graphics ioctls of dmdrvi_ioctl.h.
 *
 * The keys of its .ini section:
 *   lanes, lane_mbps                                  the link
 *   width, height, pixel_clock, pixel_format=rgb565   the video
 *   hsync_width, hback_porch, hfront_porch, vsync_width, vback_porch, vfront_porch
 *   pin_reset, pin_backlight                          GPIO numbers, -1: none
 *   init0, init1, ...                                 the initialization of the panel: DCS commands "CC" or "CC:PP,PP"
 *                                                     (hexadecimal) and pauses "~ms", separated by spaces
 *   test_pattern=hbars|vbars|ber                      the pattern of the host in place of the frame buffer
 */

#include "dmdsi_types.h"

#endif /* DMDSI_H */

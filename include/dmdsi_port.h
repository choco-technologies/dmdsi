#ifndef DMDSI_PORT_H
#define DMDSI_PORT_H

#include <stddef.h>
#include "dmod.h"
#include "dmdsi_types.h"
#include "dmdsi_port_defs.h"

/** Powers the PHY and starts the link in the command mode, and holds then releases the reset of the panel. 0 or a negative errno. */
dmod_dmdsi_port_api(1.0, int, _start_link, ( const dmdsi_config_t *config ));

/** A DCS write (short or long packet by the number of the parameters), in the command mode */
dmod_dmdsi_port_api(1.0, int, _dcs_write, ( uint8_t command, const uint8_t *params, size_t count ));

/** A DCS read of `count` bytes */
dmod_dmdsi_port_api(1.0, int, _dcs_read, ( uint8_t command, uint8_t *data, size_t count ));

/** The video: the frame buffer (RGB565, in the external RAM) is sent over and over by the DMA; NULL with a pattern */
dmod_dmdsi_port_api(1.0, int, _start_video, ( const dmdsi_config_t *config, const void *framebuffer ));

/** The DMA sends `framebuffer` from the next frame on; returns when it does, so the other buffer may be drawn into */
dmod_dmdsi_port_api(1.0, int, _set_framebuffer, ( const void *framebuffer ));

dmod_dmdsi_port_api(1.0, void, _set_pattern, ( dmdsi_pattern_t pattern ));

/** What the CPU wrote into the frame buffer reaches the memory that the DMA reads */
dmod_dmdsi_port_api(1.0, void, _sync, ( const void *address, size_t size ));

/** Waits for the end of the frame that is being sent */
dmod_dmdsi_port_api(1.0, int, _wait_frame, ( uint32_t timeout_ms ));

dmod_dmdsi_port_api(1.0, void, _get_status, ( dmdsi_status_t *status ));

dmod_dmdsi_port_api(1.0, void, _set_backlight, ( bool on ));

dmod_dmdsi_port_api(1.0, void, _stop, ( void ));

#endif /* DMDSI_PORT_H */

#ifndef DMDSI_TYPES_H
#define DMDSI_TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include "dmdrvi_ioctl.h"

/** Test pattern of the DSI host itself: the picture does not come from a frame buffer */
typedef enum
{
    dmdsi_pattern_none = 0,
    dmdsi_pattern_horizontal_bars,
    dmdsi_pattern_vertical_bars,
    dmdsi_pattern_ber,
} dmdsi_pattern_t;

typedef struct
{
    uint8_t                     lanes;              /**< Data lanes */
    uint32_t                    lane_mbps;          /**< Bit rate of a lane */
    uint32_t                    pixel_clock_hz;
    uint16_t                    width;
    uint16_t                    height;
    uint16_t                    hsync_width, hback_porch, hfront_porch;
    uint16_t                    vsync_width, vback_porch, vfront_porch;
    dmdrvi_gfx_pixel_format_t   pixel_format;       /**< Of the frame buffer: RGB565 */
    int16_t                     pin_reset;          /**< Reset of the panel, low active; -1: none */
    int16_t                     pin_backlight;      /**< On when high; -1: none */
    dmdsi_pattern_t             pattern;
} dmdsi_config_t;

typedef struct
{
    uint32_t    underruns;      /**< Frames the DSI bridge could not get its pixels for in time */
    uint32_t    frames;         /**< Frames seen by dmdsi_ioctl_cmd_get_status and WAIT_VSYNC */
} dmdsi_status_t;

typedef enum
{
    dmdsi_ioctl_cmd_get_status = DMDRVI_IOCTL_CUSTOM_BASE,  /**< arg: dmdsi_status_t* */
    dmdsi_ioctl_cmd_set_pattern,                            /**< arg: const dmdsi_pattern_t* */
    dmdsi_ioctl_cmd_max
} dmdsi_ioctl_cmd_t;

#endif /* DMDSI_TYPES_H */

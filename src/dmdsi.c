#define DMOD_ENABLE_REGISTRATION    ON
#include "dmod.h"
#include "dmdsi.h"
#include "dmdsi_port.h"
#include "dmdrvi.h"
#include "dmini.h"
#include "dmdsi_sequence.h"
#include <errno.h>
#include <string.h>

#define DMDSI_MAGIC             0x44534931U
#define FRAMEBUFFER_HEAP        "psram"
#define FRAMEBUFFER_ALIGNMENT   128U        /* a line of the caches */
#define MAX_INIT_LINES          64
#define VSYNC_TIMEOUT_MS        100U

struct dmdrvi_context
{
    uint32_t        magic;
    dmdsi_config_t  config;
    void           *allocation[2];          /* of the frame buffers */
    uint8_t        *buffers[2];
    uint8_t        *framebuffer;            /* the one that is drawn into (the other one is on the screen) */
    unsigned        draw_index;
    size_t          framebuffer_size;
    bool            display_enabled;
    bool            backlight_on;
};

static int is_valid(dmdrvi_context_t context)
{
    return context != NULL && context->magic == DMDSI_MAGIC;
}

static dmdsi_pattern_t parse_pattern(const char *s)
{
    if (strcmp(s, "hbars") == 0) return dmdsi_pattern_horizontal_bars;
    if (strcmp(s, "vbars") == 0) return dmdsi_pattern_vertical_bars;
    if (strcmp(s, "ber") == 0) return dmdsi_pattern_ber;
    return dmdsi_pattern_none;
}

static uint32_t get_number(dmini_context_t ini, const char *key, uint32_t fallback)
{
    return (uint32_t)dmini_get_int(ini, NULL, key, (int)fallback);
}

static int read_config(dmdsi_config_t *c, dmini_context_t ini)
{
    c->lanes          = (uint8_t)get_number(ini, "lanes", 2);
    c->lane_mbps      = get_number(ini, "lane_mbps", 0);
    c->pixel_clock_hz = get_number(ini, "pixel_clock", 0);
    c->width          = (uint16_t)get_number(ini, "width", 0);
    c->height         = (uint16_t)get_number(ini, "height", 0);
    c->hsync_width    = (uint16_t)get_number(ini, "hsync_width", 1);
    c->hback_porch    = (uint16_t)get_number(ini, "hback_porch", 0);
    c->hfront_porch   = (uint16_t)get_number(ini, "hfront_porch", 0);
    c->vsync_width    = (uint16_t)get_number(ini, "vsync_width", 1);
    c->vback_porch    = (uint16_t)get_number(ini, "vback_porch", 0);
    c->vfront_porch   = (uint16_t)get_number(ini, "vfront_porch", 0);
    c->pin_reset      = (int16_t)dmini_get_int(ini, NULL, "pin_reset", -1);
    c->pin_backlight  = (int16_t)dmini_get_int(ini, NULL, "pin_backlight", -1);
    c->pattern        = parse_pattern(dmini_get_string(ini, NULL, "test_pattern", ""));
    c->pixel_format   = DMDRVI_GFX_PIXEL_FORMAT_RGB565;
    if (c->lane_mbps == 0 || c->pixel_clock_hz == 0 || c->width == 0 || c->height == 0)
    {
        DMOD_LOG_ERROR("dmdsi: lane_mbps, pixel_clock, width and height have to be set\n");
        return -EINVAL;
    }
    if (strcmp(dmini_get_string(ini, NULL, "pixel_format", "rgb565"), "rgb565") != 0)
    {
        DMOD_LOG_ERROR("dmdsi: the only pixel_format is rgb565\n");
        return -ENOTSUP;
    }
    return 0;
}

static int initialize_panel(dmini_context_t ini)
{
    uint8_t id[3] = { 0 };
    if (dmdsi_port_dcs_read(0x04, id, sizeof(id)) == 0)
    {
        DMOD_LOG_INFO("dmdsi: panel id %02X %02X %02X\n", id[0], id[1], id[2]);
    }
    else
    {
        DMOD_LOG_WARN("dmdsi: the panel does not answer a read of its id\n");
    }

    for (int line = 0; line < MAX_INIT_LINES; line++)
    {
        char key[12];
        Dmod_SnPrintf(key, sizeof(key), "init%d", line);
        const char *at = dmini_get_string(ini, NULL, key, NULL);
        if (at == NULL)
            break;
        dmdsi_step_t step;
        int ret = dmdsi_next_step(&at, &step);
        while (ret == 1)
        {
            if (step.pause_ms != 0U)
                Dmod_ThreadSleep(step.pause_ms);
            else if (dmdsi_port_dcs_write(step.command, step.params, step.count) != 0)
            {
                DMOD_LOG_ERROR("dmdsi: %s: the command %02X did not go out\n", key, step.command);
                return -EIO;
            }
            ret = dmdsi_next_step(&at, &step);
        }
        if (ret != 0)
        {
            DMOD_LOG_ERROR("dmdsi: %s is wrong near \"%.8s\"\n", key, at);
            return ret;
        }
    }
    return 0;
}

static int allocate_framebuffer(dmdrvi_context_t context, unsigned index)
{
    context->allocation[index] = Dmod_MallocTagged(FRAMEBUFFER_HEAP, context->framebuffer_size + 2U * FRAMEBUFFER_ALIGNMENT);
    if (context->allocation[index] == NULL)
    {
        DMOD_LOG_ERROR("dmdsi: no %u bytes in the heap \"%s\" for a frame buffer\n", (unsigned)context->framebuffer_size, FRAMEBUFFER_HEAP);
        return -ENOMEM;
    }
    uintptr_t address = ((uintptr_t)context->allocation[index] + FRAMEBUFFER_ALIGNMENT - 1U) & ~(uintptr_t)(FRAMEBUFFER_ALIGNMENT - 1U);
    context->buffers[index] = (uint8_t *)address;
    memset(context->buffers[index], 0, context->framebuffer_size);
    dmdsi_port_sync(context->buffers[index], context->framebuffer_size);
    return 0;
}

/* One buffer on the screen, the other one to draw into */
static int allocate_framebuffers(dmdrvi_context_t context)
{
    context->framebuffer_size = (size_t)context->config.width * context->config.height * 2U;
    int ret = allocate_framebuffer(context, 0);
    if (ret == 0)
        ret = allocate_framebuffer(context, 1);
    if (ret == 0)
    {
        context->draw_index = 1;
        context->framebuffer = context->buffers[1];
    }
    return ret;
}

static int start_display(dmdrvi_context_t context, dmini_context_t ini)
{
    int ret = dmdsi_port_start_link(&context->config);
    if (ret == 0)
        ret = initialize_panel(ini);
    if (ret == 0 && context->config.pattern == dmdsi_pattern_none)
        ret = allocate_framebuffers(context);
    if (ret == 0)
        ret = dmdsi_port_start_video(&context->config, context->buffers[0]);
    if (ret != 0)
    {
        dmdsi_port_stop();
        return ret;
    }
    context->display_enabled = true;
    context->backlight_on = true;
    dmdsi_port_set_backlight(true);
    return 0;
}

static void release(dmdrvi_context_t context)
{
    for (unsigned i = 0; i < 2U; i++)
    {
        if (context->allocation[i] != NULL)
            Dmod_Free(context->allocation[i]);
    }
    context->magic = 0;
    Dmod_Free(context);
}

/* ---- DMOD lifecycle ---- */

int dmod_init(const Dmod_Config_t *Config)
{
    DMOD_LOG_INFO("DMDSI interface module initialized\n");
    return 0;
}

int dmod_deinit(void)
{
    return 0;
}

/* ---- DMDRVI interface ---- */

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, dmdrvi_context_t, _create, ( dmini_context_t config, dmdrvi_dev_num_t* dev_num ))
{
    if (config == NULL || dev_num == NULL)
        return NULL;
    dmdrvi_context_t context = Dmod_Malloc(sizeof(struct dmdrvi_context));
    if (context == NULL)
        return NULL;
    memset(context, 0, sizeof(*context));
    context->magic = DMDSI_MAGIC;

    if (read_config(&context->config, config) != 0 || start_display(context, config) != 0)
    {
        DMOD_LOG_ERROR("dmdsi: the display did not start\n");
        release(context);
        return NULL;
    }
    DMOD_LOG_INFO("dmdsi: %ux%u, %u lanes at %u Mbps, pixel clock %u Hz\n", context->config.width, context->config.height,
                  context->config.lanes, (unsigned)context->config.lane_mbps, (unsigned)context->config.pixel_clock_hz);
    dev_num->flags = DMDRVI_NUM_MAJOR;
    dev_num->major = 0;
    return context;
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, void, _free, ( dmdrvi_context_t context ))
{
    if (!is_valid(context))
        return;
    dmdsi_port_stop();
    release(context);
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, void*, _open, ( dmdrvi_context_t context, int flags, const dmdrvi_dev_num_t* dev_num ))
{
    return is_valid(context) ? context : NULL;
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, void, _close, ( dmdrvi_context_t context, void* handle ))
{
}

/* The part of the frame buffer that `offset` and `size` cover: its length */
static size_t clip(dmdrvi_context_t context, size_t size, dmdrvi_offset_t offset)
{
    if (context->framebuffer == NULL || offset < 0 || (uint64_t)offset >= context->framebuffer_size)
        return 0;
    size_t left = context->framebuffer_size - (size_t)offset;
    return size < left ? size : left;
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, dmdrvi_ssize_t, _read, ( dmdrvi_context_t context, void* handle, void* buffer, size_t size, dmdrvi_offset_t offset ))
{
    if (!is_valid(context) || buffer == NULL || offset < 0)
        return -EINVAL;
    size_t count = clip(context, size, offset);
    memcpy(buffer, context->framebuffer + (size_t)offset, count);
    return (dmdrvi_ssize_t)count;
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, dmdrvi_ssize_t, _write, ( dmdrvi_context_t context, void* handle, const void* buffer, size_t size, dmdrvi_offset_t offset ))
{
    if (!is_valid(context) || buffer == NULL || offset < 0)
        return -EINVAL;
    size_t count = clip(context, size, offset);
    if (count == 0)
        return size == 0 ? 0 : -ENOSPC;
    memcpy(context->framebuffer + (size_t)offset, buffer, count);
    return (dmdrvi_ssize_t)count;
}

/* The drawn buffer goes on the screen and the other one, once the screen has left it, becomes the drawn one */
static int swap_buffers(dmdrvi_context_t context)
{
    if (context->framebuffer == NULL)
        return -ENOTSUP;
    dmdsi_port_sync(context->framebuffer, context->framebuffer_size);
    int ret = dmdsi_port_set_framebuffer(context->framebuffer);
    if (ret == 0)
    {
        context->draw_index ^= 1U;
        context->framebuffer = context->buffers[context->draw_index];
    }
    return ret;
}

/* The drawn area (NULL: everything) becomes visible: swap, then copy the area into the new drawn buffer so that it is as the
 * screen is */
static int present(dmdrvi_context_t context, const dmdrvi_gfx_rect_t *rect)
{
    if (context->framebuffer == NULL)
        return 0;
    uint32_t x = 0, y = 0, w = context->config.width, h = context->config.height;
    if (rect != NULL)
    {
        if (rect->x >= context->config.width || rect->y >= context->config.height || rect->width == 0 || rect->height == 0)
            return 0;
        x = rect->x;
        y = rect->y;
        w = rect->width < context->config.width - x ? rect->width : context->config.width - x;
        h = rect->height < context->config.height - y ? rect->height : context->config.height - y;
    }

    const uint8_t *drawn = context->framebuffer;
    int ret = swap_buffers(context);
    if (ret != 0)
        return ret;
    size_t stride = (size_t)context->config.width * 2U;
    size_t offset = y * stride + x * 2U;
    for (uint32_t line = 0; line < h; line++)
        memcpy(context->framebuffer + offset + line * stride, drawn + offset + line * stride, (size_t)w * 2U);
    dmdsi_port_sync(context->framebuffer + offset, (h - 1U) * stride + (size_t)w * 2U);
    return 0;
}

static int fill_rect(dmdrvi_context_t context, const dmdrvi_gfx_fill_rect_t *rect)
{
    if (context->framebuffer == NULL)
        return -ENOTSUP;
    if (rect->x >= context->config.width || rect->y >= context->config.height)
        return 0;
    uint32_t width = rect->width < context->config.width - rect->x ? rect->width : (uint32_t)context->config.width - rect->x;
    uint32_t height = rect->height < context->config.height - rect->y ? rect->height : (uint32_t)context->config.height - rect->y;
    uint16_t pixel = (uint16_t)(((rect->color >> 8) & 0xF800U) | ((rect->color >> 5) & 0x07E0U) | ((rect->color >> 3) & 0x001FU));

    for (uint32_t line = 0; line < height; line++)
    {
        uint16_t *to = (uint16_t *)context->framebuffer + (size_t)(rect->y + line) * context->config.width + rect->x;
        for (uint32_t column = 0; column < width; column++)
            to[column] = pixel;
    }
    dmdrvi_gfx_rect_t changed = { .x = rect->x, .y = rect->y, .width = (uint16_t)width, .height = (uint16_t)height };
    return present(context, &changed);
}

static void get_info(dmdrvi_context_t context, dmdrvi_gfx_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->width = context->config.width;
    info->height = context->config.height;
    info->pixel_format = context->config.pixel_format;
    info->bytes_per_pixel = 2;
    info->stride = (uint32_t)context->config.width * 2U;
    info->framebuffer_size = info->stride * context->config.height;
    info->buffer_count = 2;
}

static int ioctl_control(dmdrvi_context_t context, int command, void *arg)
{
    switch (command)
    {
        case DMDRVI_IOCTL_GFX_SWAP_BUFFERS:
            return swap_buffers(context);
        case DMDRVI_IOCTL_GFX_PRESENT:
            return present(context, (const dmdrvi_gfx_rect_t *)arg);
        case DMDRVI_IOCTL_GFX_WAIT_VSYNC:
            return dmdsi_port_wait_frame(arg != NULL ? *(const uint32_t *)arg : VSYNC_TIMEOUT_MS);
        case DMDRVI_IOCTL_GFX_FILL_RECT:
            return arg != NULL ? fill_rect(context, (const dmdrvi_gfx_fill_rect_t *)arg) : -EINVAL;
        case DMDRVI_IOCTL_GFX_SET_DISPLAY_ENABLED:
        case DMDRVI_IOCTL_GFX_SET_BACKLIGHT:
            if (arg == NULL)
                return -EINVAL;
            if (command == DMDRVI_IOCTL_GFX_SET_BACKLIGHT)
                context->backlight_on = *(const bool *)arg;
            else
                context->display_enabled = *(const bool *)arg;
            dmdsi_port_set_backlight(context->backlight_on && context->display_enabled);
            return 0;
        case dmdsi_ioctl_cmd_set_pattern:
            if (arg == NULL)
                return -EINVAL;
            dmdsi_port_set_pattern(*(const dmdsi_pattern_t *)arg);
            return 0;
        default:
            return -ENOTTY;
    }
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, int, _ioctl, ( dmdrvi_context_t context, void* handle, int command, void* arg ))
{
    if (!is_valid(context))
        return -EINVAL;
    bool output = command == DMDRVI_IOCTL_GFX_GET_INFO || command == DMDRVI_IOCTL_GFX_GET_FRAMEBUFFER
               || command == DMDRVI_IOCTL_GFX_GET_DISPLAY_ENABLED || command == DMDRVI_IOCTL_GFX_GET_BACKLIGHT
               || command == dmdsi_ioctl_cmd_get_status;
    if (!output)
        return ioctl_control(context, command, arg);
    if (arg == NULL)
        return -EINVAL;

    if (command == DMDRVI_IOCTL_GFX_GET_INFO)
        get_info(context, (dmdrvi_gfx_info_t *)arg);
    else if (command == DMDRVI_IOCTL_GFX_GET_FRAMEBUFFER)
        *(void **)arg = context->framebuffer;
    else if (command == DMDRVI_IOCTL_GFX_GET_DISPLAY_ENABLED)
        *(bool *)arg = context->display_enabled;
    else if (command == DMDRVI_IOCTL_GFX_GET_BACKLIGHT)
        *(bool *)arg = context->backlight_on;
    else
        dmdsi_port_get_status((dmdsi_status_t *)arg);
    return 0;
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, int, _flush, ( dmdrvi_context_t context, void* handle ))
{
    if (!is_valid(context))
        return -EINVAL;
    return present(context, NULL);
}

dmod_dmdrvi_dif_api_declaration(2.0, dmdsi, int, _stat, ( dmdrvi_context_t context, const char* path, dmdrvi_stat_t* stat ))
{
    if (!is_valid(context) || stat == NULL)
        return -EINVAL;
    stat->size = (dmdrvi_size_t)context->framebuffer_size;
    stat->mode = 0666;
    return 0;
}

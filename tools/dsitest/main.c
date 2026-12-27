#define DMOD_ENABLE_REGISTRATION ON
#include "dmod.h"
#include "dmosi.h"
#include "dmdsi.h"
#include <string.h>

#define DEVICE              "/dev/dmdsi0"
#define COPY_BYTES          (1024U * 1024U)
#define SQUARE              96U
#define REPORT_MS           10000U
#define LOAD_EVERY          16U             /* a module is loaded and unloaded every so many steps */
#define LOADED_MODULE       "ls"

static uint32_t parse_seconds(const char *s)
{
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9' && v < 100000U)
        v = v * 10U + (uint32_t)(*s++ - '0');
    return v;
}

static void fill(void *fp, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color)
{
    dmdrvi_gfx_fill_rect_t rect = { .x = (uint16_t)x, .y = (uint16_t)y, .width = (uint16_t)w, .height = (uint16_t)h, .color = color };
    (void)Dmod_Ioctl(fp, DMDRVI_IOCTL_GFX_FILL_RECT, &rect);
}

/* A grid on black with a white frame: a picture that moves or breaks is seen at once on it */
static void draw_background(void *fp, const dmdrvi_gfx_info_t *info)
{
    fill(fp, 0, 0, info->width, info->height, 0xFF000000);
    for (uint32_t x = 0; x < info->width; x += 80U)
        fill(fp, x, 0, 2, info->height, 0xFF606060);
    for (uint32_t y = 0; y < info->height; y += 80U)
        fill(fp, 0, y, info->width, 2, 0xFF606060);
    fill(fp, 0, 0, info->width, 6, 0xFFFFFFFF);
    fill(fp, 0, info->height - 6U, info->width, 6, 0xFFFFFFFF);
    fill(fp, 0, 0, 6, info->height, 0xFFFFFFFF);
    fill(fp, info->width - 6U, 0, 6, info->height, 0xFFFFFFFF);
}

#define TOUCH_DEVICE        "/dev/dmgt9110"
#define DOT                 24U

/* A dot under every finger: where the touch panel says it is must be where the finger is */
static int touch(void *fp, const dmdrvi_gfx_info_t *info, uint32_t seconds)
{
    void *panel = Dmod_FileOpen(TOUCH_DEVICE, "r");
    if (panel == NULL)
    {
        Dmod_Printf("dsitest: cannot open " TOUCH_DEVICE "\n");
        return -1;
    }
    static const uint32_t colors[DMDRVI_INPUT_MAX_CONTACTS > 5 ? DMDRVI_INPUT_MAX_CONTACTS : 5] =
        { 0xFFFF0000, 0xFF00FF00, 0xFF00A0FF, 0xFFFFFF00, 0xFFFF00FF };
    uint32_t start = dmosi_get_tick_count();
    uint32_t touching = 0;
    Dmod_Printf("dsitest: touch the screen for %u s\n", (unsigned)seconds);
    while (dmosi_get_tick_count() - start < seconds * 1000U)
    {
        dmdrvi_input_state_t state;
        memset(&state, 0, sizeof(state));
        if (Dmod_Ioctl(panel, DMDRVI_IOCTL_INPUT_GET_STATE, &state) != 0)
        {
            Dmod_Printf("dsitest: the touch panel does not answer\n");
            break;
        }
        for (uint32_t i = 0; i < state.contact_count && i < 5U; i++)
        {
            uint32_t x = state.contacts[i].x, y = state.contacts[i].y;
            if (x < info->width && y < info->height)
                fill(fp, x > DOT / 2U ? x - DOT / 2U : 0U, y > DOT / 2U ? y - DOT / 2U : 0U, DOT, DOT, colors[i]);
        }
        if (state.contact_count != touching)
        {
            touching = state.contact_count;
            if (touching != 0U)
                Dmod_Printf("dsitest: %u finger(s), the first at %u,%u\n", (unsigned)touching, (unsigned)state.contacts[0].x,
                            (unsigned)state.contacts[0].y);
        }
        dmosi_thread_sleep(10);
    }
    Dmod_FileClose(panel);
    return 0;
}

static void run(void *fp, const dmdrvi_gfx_info_t *info, uint8_t *from, uint8_t *to, uint32_t seconds)
{
    uint32_t start = dmosi_get_tick_count();
    uint32_t reported = start;
    uint32_t x = 8, y = 8, steps = 0, loads = 0;
    int dx = 7, dy = 11;

    while (dmosi_get_tick_count() - start < seconds * 1000U)
    {
        (void)Dmod_Ioctl(fp, DMDRVI_IOCTL_GFX_WAIT_VSYNC, NULL);
        fill(fp, x, y, SQUARE, SQUARE, 0xFF000000);
        if (x + (uint32_t)(SQUARE + 16) >= info->width || x <= 8U)
            dx = x <= 8U ? 7 : -7;
        if (y + (uint32_t)(SQUARE + 16) >= info->height || y <= 8U)
            dy = y <= 8U ? 11 : -11;
        x = (uint32_t)((int)x + dx);
        y = (uint32_t)((int)y + dy);
        fill(fp, x, y, SQUARE, SQUARE, 0xFFFFA000);

        memcpy(to, from, COPY_BYTES);                   /* traffic on the PSRAM beside the display's */
        if (++steps % LOAD_EVERY == 0U)
        {
            if (Dmod_LoadModuleByName(LOADED_MODULE) != NULL)
            {
                (void)Dmod_UnloadModule(LOADED_MODULE, false);
                loads++;
            }
        }

        if (dmosi_get_tick_count() - reported >= REPORT_MS)
        {
            dmdsi_status_t status = { 0 };
            (void)Dmod_Ioctl(fp, dmdsi_ioctl_cmd_get_status, &status);
            reported = dmosi_get_tick_count();
            Dmod_Printf("dsitest: %u s, %u steps, %u module loads, underruns seen: %u\n", (unsigned)((reported - start) / 1000U),
                        (unsigned)steps, (unsigned)loads, (unsigned)status.underruns);
        }
    }
}

int main(int argc, char *argv[])
{
    bool touching = argc > 1 && strcmp(argv[1], "touch") == 0;
    int number = touching ? 2 : 1;
    uint32_t seconds = argc > number ? parse_seconds(argv[number]) : 600U;
    void *fp = Dmod_FileOpen(DEVICE, "r+");
    if (fp == NULL)
    {
        Dmod_Printf("dsitest: cannot open " DEVICE "\n");
        return -1;
    }
    dmdrvi_gfx_info_t info = { 0 };
    if (touching)
    {
        int result = -1;
        if (Dmod_Ioctl(fp, DMDRVI_IOCTL_GFX_GET_INFO, &info) == 0)
        {
            draw_background(fp, &info);
            result = touch(fp, &info, seconds);
        }
        Dmod_FileClose(fp);
        return result;
    }
    uint8_t *from = Dmod_Malloc(COPY_BYTES);
    uint8_t *to = Dmod_Malloc(COPY_BYTES);
    int ret = -1;
    if (from != NULL && to != NULL && Dmod_Ioctl(fp, DMDRVI_IOCTL_GFX_GET_INFO, &info) == 0)
    {
        memset(from, 0x5A, COPY_BYTES);
        draw_background(fp, &info);
        Dmod_Printf("dsitest: %u s of load on the %ux%u display\n", (unsigned)seconds, info.width, info.height);
        run(fp, &info, from, to, seconds);
        ret = 0;
    }
    else
    {
        Dmod_Printf("dsitest: no memory or no display\n");
    }
    Dmod_Free(from);
    Dmod_Free(to);
    Dmod_FileClose(fp);
    return ret;
}

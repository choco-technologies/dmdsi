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
    uint32_t seconds = argc > 1 ? parse_seconds(argv[1]) : 600U;
    void *fp = Dmod_FileOpen(DEVICE, "r+");
    if (fp == NULL)
    {
        Dmod_Printf("dsitest: cannot open " DEVICE "\n");
        return -1;
    }
    dmdrvi_gfx_info_t info = { 0 };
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

#define DMOD_ENABLE_REGISTRATION    ON
#include "dmod.h"
#include "dmdsi_port.h"
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "esp32p4_regs.h"
#include "hal/mipi_dsi_ll.h"
#include "hal/dw_gdma_ll.h"
#include "hal/ldo_ll.h"
#include "rom/cache.h"

/*
 * The MIPI DSI host of the ESP32-P4 (rev 3.x): 2 data lanes.
 *
 *  - The PHY is supplied by LDO_VO3 (2.5 V), its PLL runs from the XTAL; the pixel clock is PLL_F240M divided.
 *  - The video goes from the frame buffer through the DW-GDMA to the DSI bridge. The channel runs a list of one descriptor, the
 *    frame; its interrupt at the end of a frame arms the descriptor again, with the buffer that is to be shown, and starts the
 *    channel (the way ESP-IDF does it - the registers of a running channel cannot be written, so a buffer cannot be exchanged
 *    under its auto reload). The vertical blank is the time it has; what comes late the bridge counts as an underrun.
 */

#define ROM_DELAY_US            0x4fc0003cU
#define ROM_CACHE_WRITEBACK     0x4fc003f4U

#define LDO_PHY_UNIT            2               /* LDO_VO3 */
#define LDO_PHY_MV              2500
#define XTAL_MHZ                40U
#define DPI_SOURCE_HZ           240000000U      /* PLL_F240M */
#define DMA_CHANNEL             0
#define VIRTUAL_CHANNEL         0
#define SIG_GPIO_OUT            256U
#define WAIT_LOOPS              1000000U
#define ESCAPE_CLOCK_MHZ        18U
#define TIMEOUT_CLOCK_MHZ       10U
#define FRAME_TIMEOUT_MS        100U

/* The interrupt of the DW-GDMA (the source 24 of the interrupt matrix) on the line 11 of the CLIC, which nothing else takes */
#define DMA_IRQ_LINE            11U
#define DMA_IRQ_ID              (16U + DMA_IRQ_LINE)
#define INTMTX_DMA_MAP_REG      (0x500D6000U + 4U * 24U)
#define CLIC_INT_CTRL_REG       (0x20801000U + 4U * DMA_IRQ_ID)
#define CLIC_INT_IE             (1U << 8)

#define DMA_HEAP                "dma"           /* dmod-boot's heap of the internal RAM seen without the cache */
#define UNCACHED_OFFSET         0x40000000U     /* its addresses are the hardware's plus this */

static struct
{
    bool        link;
    bool        video;
    int16_t     pin_backlight;
    uint32_t    underruns;
    uint32_t    frames;
    void       *descriptor_memory;
    dw_gdma_link_list_item_t *descriptor;       /* uncached */
    volatile uint32_t next;                     /* the frame buffer the next frame is taken from */
    volatile uint32_t started;                  /* frames the channel has been started for */
} s_dsi = { .pin_backlight = -1 };

static void delay_us(uint32_t us)
{
    ((void (*)(uint32_t))ROM_DELAY_US)(us);
}

/* ---- GPIO of the panel ---- */

static void pin_write(int16_t pin, bool level)
{
    if (pin < 0 || pin >= 32)
        return;
    if (level)
        GPIO.out_w1ts.val = 1U << pin;
    else
        GPIO.out_w1tc.val = 1U << pin;
}

static void pin_output(int16_t pin, bool level)
{
    if (pin < 0 || pin >= 32)
        return;
    pin_write(pin, level);
    IO_MUX.gpio[pin].mcu_sel = 1;               /* the pad is a GPIO */
    GPIO.func_out_sel_cfg[pin].out_sel = SIG_GPIO_OUT;
    GPIO.enable_w1ts.val = 1U << pin;
}

/* ---- Supply and clocks ---- */

uint32_t efuse_hal_chip_revision(void)
{
    uint32_t major = (EFUSE.rd_mac_sys_2.wafer_version_major_hi << 2) | EFUSE.rd_mac_sys_2.wafer_version_major_lo;
    return major * 100U + EFUSE.rd_mac_sys_2.wafer_version_minor;
}

uint32_t efuse_hal_blk_version(void)
{
    return EFUSE.rd_mac_sys_2.blk_version_major * 100U + EFUSE.rd_mac_sys_2.blk_version_minor;
}

static void ldo_start(void)
{
    uint8_t dref = 0, mul = 0;
    bool use_rail = false;

    ldo_ll_enable_current_limit(LDO_PHY_UNIT, true);
    ldo_ll_voltage_to_dref_mul(LDO_PHY_UNIT, LDO_PHY_MV, &dref, &mul, &use_rail);
    ldo_ll_adjust_voltage(LDO_PHY_UNIT, dref, mul, use_rail);
    ldo_ll_set_owner(LDO_PHY_UNIT, LDO_LL_UNIT_OWNER_SW);
    ldo_ll_enable_ripple_suppression(LDO_PHY_UNIT, true);
    ldo_ll_enable(LDO_PHY_UNIT, true);
    ldo_ll_enable_current_limit(LDO_PHY_UNIT, false);
}

static void clocks_start(void)
{
    int __DECLARE_RCC_ATOMIC_ENV __attribute__((unused)) = 0;

    HP_SYS_CLKRST.ref_clk_ctrl2.reg_ref_20m_clk_en = 1;
    HP_SYS_CLKRST.ref_clk_ctrl1.reg_ref_240m_clk_en = 1;
    mipi_dsi_ll_enable_bus_clock(0, true);
    mipi_dsi_ll_reset_register(0);
    mipi_dsi_ll_set_phy_config_clock_source(0, MIPI_DSI_PHY_CFG_CLK_SRC_PLL_F20M);
    mipi_dsi_ll_enable_phy_config_clock(0, true);
    mipi_dsi_ll_set_phy_pllref_clock_source(0, MIPI_DSI_PHY_PLLREF_CLK_SRC_XTAL);
    mipi_dsi_ll_set_phy_pll_ref_clock_div(0, 1);
    mipi_dsi_ll_enable_phy_pllref_clock(0, true);
}

/* ---- PHY ---- */

static void phy_write(uint8_t address, uint8_t value)
{
    mipi_dsi_phy_ll_write_clock(&MIPI_DSI_HOST, 0, false);
    mipi_dsi_phy_ll_write_reg_addr(&MIPI_DSI_HOST, address);
    mipi_dsi_phy_ll_write_clock(&MIPI_DSI_HOST, 1, false);      /* the address is taken at the falling edge */
    mipi_dsi_phy_ll_write_clock(&MIPI_DSI_HOST, 0, false);
    mipi_dsi_phy_ll_write_reg_val(&MIPI_DSI_HOST, value);
    mipi_dsi_phy_ll_write_clock(&MIPI_DSI_HOST, 1, false);      /* the value at the rising one */
    mipi_dsi_phy_ll_write_clock(&MIPI_DSI_HOST, 0, false);
}

/* the ranges of the bit rate of the PHY (soc_mipi_dsi_phy_pll_ranges of ESP-IDF), those around 1.5 Gbps and 1 Gbps */
static int frequency_range(uint32_t mbps)
{
    static const struct { uint16_t from, to; uint8_t select; } ranges[] =
    {
        { 950, 999, 0x0A }, { 1000, 1049, 0x1A }, { 1050, 1099, 0x2A }, { 1100, 1149, 0x3A }, { 1150, 1199, 0x0B },
        { 1200, 1249, 0x1B }, { 1250, 1299, 0x2B }, { 1300, 1349, 0x0C }, { 1350, 1399, 0x1C }, { 1400, 1449, 0x2C },
        { 1450, 1500, 0x3C },
    };
    for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
    {
        if (mbps >= ranges[i].from && mbps <= ranges[i].to)
            return ranges[i].select;
    }
    return -EINVAL;
}

/* f = 40 MHz * M / N, M even, 40 / N of 5 MHz and more */
static int phy_pll_configure(uint32_t mbps)
{
    int range = frequency_range(mbps);
    if (range < 0)
        return range;

    uint32_t n = 1, m = 0, error = UINT32_MAX;
    for (uint32_t try_n = 1; try_n <= XTAL_MHZ / 5U; try_n++)
    {
        uint32_t try_m = (mbps * try_n / XTAL_MHZ) & ~1U;
        uint32_t got = XTAL_MHZ * try_m / try_n;
        if (mbps - got < error)
        {
            error = mbps - got;
            n = try_n;
            m = try_m;
        }
    }
    if (m == 0U)
        return -EINVAL;

    phy_write(0x44, (uint8_t)(range << 1));
    phy_write(0x22, mbps >= 1000U ? 0x88 : 0x80);
    phy_write(0x19, 0x30);                          /* the factors of 0x17 and 0x18 are used */
    phy_write(0x17, (uint8_t)(n - 1U));
    phy_write(0x18, (uint8_t)((m - 1U) & 0x1FU));
    phy_write(0x18, (uint8_t)(0x80U | (((m - 1U) >> 5) & 0x0FU)));
    return 0;
}

static int phy_wait_ready(uint8_t lanes)
{
    for (uint32_t i = 0; i < WAIT_LOOPS; i++)
    {
        if (mipi_dsi_phy_ll_is_pll_locked(&MIPI_DSI_HOST) && mipi_dsi_phy_ll_are_lanes_stopped(&MIPI_DSI_HOST, lanes))
            return 0;
        delay_us(1);
    }
    return -ETIMEDOUT;
}

/* ---- The link, the command mode ---- */

static void host_command_mode(uint32_t mbps)
{
    dsi_host_dev_t *host = &MIPI_DSI_HOST;
    uint32_t byte_mhz = mbps / 8U;

    mipi_dsi_host_ll_enable_video_mode(host, false);
    mipi_dsi_host_ll_set_clock_lane_state(host, MIPI_DSI_LL_CLOCK_LANE_STATE_AUTO);
    mipi_dsi_phy_ll_set_switch_time(host, 50, 104, 46, 128);
    mipi_dsi_host_ll_enable_rx_crc(host, true);
    mipi_dsi_host_ll_enable_rx_ecc(host, true);
    mipi_dsi_host_ll_enable_tx_eotp(host, true, false);
    mipi_dsi_host_ll_set_timeout_clock_division(host, (byte_mhz + TIMEOUT_CLOCK_MHZ / 2U) / TIMEOUT_CLOCK_MHZ);
    mipi_dsi_host_ll_set_escape_clock_division(host, (byte_mhz + ESCAPE_CLOCK_MHZ / 2U) / ESCAPE_CLOCK_MHZ);
    mipi_dsi_host_ll_set_timeout_count(host, 0, 0x7FFF, 0, 0, 0, 0, 0);
    mipi_dsi_phy_ll_set_max_read_time(host, 6000);
    mipi_dsi_phy_ll_set_stop_wait_time(host, 0x3F);

    /* the commands go out in the low power mode, acknowledged */
    mipi_dsi_host_ll_enable_te_ack(host, false);
    mipi_dsi_host_ll_enable_cmd_ack(host, true);
    for (int i = 0; i < 3; i++)
    {
        mipi_dsi_host_ll_set_gen_short_wr_speed_mode(host, i, MIPI_DSI_LL_TRANS_SPEED_LP);
        mipi_dsi_host_ll_set_gen_short_rd_speed_mode(host, i, MIPI_DSI_LL_TRANS_SPEED_LP);
        mipi_dsi_host_ll_set_dcs_short_wr_speed_mode(host, i < 2 ? i : 1, MIPI_DSI_LL_TRANS_SPEED_LP);
    }
    mipi_dsi_host_ll_set_gen_long_wr_speed_mode(host, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_dcs_long_wr_speed_mode(host, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_dcs_short_rd_speed_mode(host, 0, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_mrps_speed_mode(host, MIPI_DSI_LL_TRANS_SPEED_LP);
}

static int wait_command_fifo(void)
{
    for (uint32_t i = 0; i < WAIT_LOOPS; i++)
    {
        if (!mipi_dsi_host_ll_gen_is_cmd_fifo_full(&MIPI_DSI_HOST) && !mipi_dsi_host_ll_gen_is_write_fifo_full(&MIPI_DSI_HOST))
            return 0;
        delay_us(1);
    }
    return -ETIMEDOUT;
}

static int send_packet(mipi_dsi_data_type_t type, uint16_t header)
{
    int ret = wait_command_fifo();
    if (ret == 0)
        mipi_dsi_host_ll_gen_set_packet_header(&MIPI_DSI_HOST, VIRTUAL_CHANNEL, type, (uint8_t)(header >> 8), (uint8_t)header);
    return ret;
}

/* ---- DMOD lifecycle ---- */

int dmod_init(const Dmod_Config_t *Config)
{
    DMOD_LOG_INFO("DMDSI port module initialized (ESP32-P4)\n");
    return 0;
}

int dmod_deinit(void)
{
    return 0;
}

/* ---- Port API ---- */

dmod_dmdsi_port_api_declaration(1.0, int, _start_link, ( const dmdsi_config_t *config ))
{
    if (config == NULL || config->lanes < 1U || config->lanes > MIPI_DSI_LL_MAX_DATA_LANES)
        return -EINVAL;
    if (s_dsi.link)
        return -EBUSY;

    s_dsi.pin_backlight = config->pin_backlight;
    pin_output(config->pin_backlight, false);
    pin_output(config->pin_reset, false);

    Dmod_EnterCritical();
    ldo_start();
    clocks_start();
    Dmod_ExitCritical();
    delay_us(1000);

    mipi_dsi_phy_ll_set_data_lane_number(&MIPI_DSI_HOST, config->lanes);
    mipi_dsi_host_ll_power_on_off(&MIPI_DSI_HOST, true);
    mipi_dsi_phy_ll_power_on_off(&MIPI_DSI_HOST, true);
    mipi_dsi_phy_ll_reset(&MIPI_DSI_HOST);
    mipi_dsi_phy_ll_enable_clock_lane(&MIPI_DSI_HOST, true);
    mipi_dsi_phy_ll_force_pll(&MIPI_DSI_HOST, true);
    mipi_dsi_brg_ll_reset(&MIPI_DSI_BRIDGE);

    int ret = phy_pll_configure(config->lane_mbps);
    if (ret == 0)
        ret = phy_wait_ready(config->lanes);
    if (ret != 0)
    {
        DMOD_LOG_ERROR("dmdsi: the PHY did not lock at %u Mbps (%d)\n", (unsigned)config->lane_mbps, ret);
        return ret;
    }
    host_command_mode(config->lane_mbps);
    s_dsi.link = true;

    /* the reset of the panel, then the time it needs before the first command */
    delay_us(10000);
    pin_write(config->pin_reset, true);
    delay_us(120000);
    return 0;
}

dmod_dmdsi_port_api_declaration(1.0, int, _dcs_write, ( uint8_t command, const uint8_t *params, size_t count ))
{
    if (!s_dsi.link || (params == NULL && count != 0U) || count > 0xFFFEU)
        return -EINVAL;
    if (count == 0U)
        return send_packet(MIPI_DSI_DT_DCS_SHORT_WRITE_0, command);
    if (count == 1U)
        return send_packet(MIPI_DSI_DT_DCS_SHORT_WRITE_1, (uint16_t)(command | ((uint16_t)params[0] << 8)));

    /* a long packet: the command and the parameters as the payload, in words */
    size_t total = count + 1U;
    for (size_t at = 0; at < total; at += 4U)
    {
        uint32_t word = 0;
        for (size_t i = 0; i < 4U && at + i < total; i++)
            word |= (uint32_t)(at + i == 0U ? command : params[at + i - 1U]) << (8U * i);
        int ret = wait_command_fifo();
        if (ret != 0)
            return ret;
        mipi_dsi_host_ll_gen_write_payload_fifo(&MIPI_DSI_HOST, word);
    }
    return send_packet(MIPI_DSI_DT_DCS_LONG_WRITE, (uint16_t)total);
}

dmod_dmdsi_port_api_declaration(1.0, int, _dcs_read, ( uint8_t command, uint8_t *data, size_t count ))
{
    if (!s_dsi.link || s_dsi.video || data == NULL || count == 0U)
        return -EINVAL;

    int ret = send_packet(MIPI_DSI_DT_SET_MAXIMUM_RETURN_PKT, (uint16_t)count);
    if (ret != 0)
        return ret;
    mipi_dsi_host_ll_enable_bta(&MIPI_DSI_HOST, true);
    mipi_dsi_host_ll_gen_set_rx_vcid(&MIPI_DSI_HOST, VIRTUAL_CHANNEL);
    ret = send_packet(MIPI_DSI_DT_DCS_READ_0, command);
    if (ret != 0)
        return ret;

    size_t got = 0;
    for (uint32_t i = 0; i < WAIT_LOOPS / 10U && got < count; i++)
    {
        if (mipi_dsi_host_ll_gen_is_read_cmd_busy(&MIPI_DSI_HOST) || mipi_dsi_host_ll_gen_is_read_fifo_empty(&MIPI_DSI_HOST))
        {
            delay_us(1);
            continue;
        }
        uint32_t word = mipi_dsi_host_ll_gen_read_payload_fifo(&MIPI_DSI_HOST);
        for (int byte = 0; byte < 4 && got < count; byte++)
            data[got++] = (uint8_t)(word >> (8 * byte));
    }
    return got == count ? 0 : -ETIMEDOUT;
}

/* The timing of the host is in byte clocks of the lanes, that of the bridge in pixels */
static void video_timing(const dmdsi_config_t *c)
{
    uint64_t scale_num = (uint64_t)c->lane_mbps * 1000000ULL;
    uint64_t scale_den = (uint64_t)c->pixel_clock_hz * 8ULL;
    uint32_t total = c->hsync_width + c->hback_porch + c->width + c->hfront_porch;

    uint32_t hsw = (uint32_t)((c->hsync_width * scale_num + scale_den / 2U) / scale_den);
    uint32_t hbp = (uint32_t)((c->hback_porch * scale_num + scale_den / 2U) / scale_den);
    uint32_t hfp = (uint32_t)((c->hfront_porch * scale_num + scale_den / 2U) / scale_den);
    uint32_t host_total = (uint32_t)((total * scale_num + scale_den / 2U) / scale_den);
    uint32_t active = host_total - hsw - hbp - hfp;

    mipi_dsi_host_ll_dpi_set_horizontal_timing(&MIPI_DSI_HOST, hsw, hbp, active, hfp);
    mipi_dsi_brg_ll_set_horizontal_timing(&MIPI_DSI_BRIDGE, c->hsync_width, c->hback_porch, c->width, c->hfront_porch);
    mipi_dsi_host_ll_dpi_set_vertical_timing(&MIPI_DSI_HOST, c->vsync_width, c->vback_porch, c->height, c->vfront_porch);
    mipi_dsi_brg_ll_set_vertical_timing(&MIPI_DSI_BRIDGE, c->vsync_width, c->vback_porch, c->height, c->vfront_porch);
}

static uint32_t hardware_address(const void *uncached)
{
    return (uint32_t)(uintptr_t)uncached - UNCACHED_OFFSET;
}

/* One frame: the descriptor with the buffer to show, and the channel on it */
static void dma_send_frame(void)
{
    dw_gdma_link_list_item_t *item = s_dsi.descriptor;

    dw_gdma_ll_lli_set_src_addr(item, s_dsi.next);
    dw_gdma_ll_lli_set_block_markers(item, false, true, true);      /* the last block; the hardware takes "valid" back */
    s_dsi.started++;
    dw_gdma_ll_channel_set_link_list_head_addr(&DW_GDMA, DMA_CHANNEL, hardware_address(item));
    dw_gdma_ll_channel_enable(&DW_GDMA, DMA_CHANNEL, true);
}

static void dma_irq(void)
{
    uint32_t status = dw_gdma_ll_channel_get_intr_status(&DW_GDMA, DMA_CHANNEL);

    dw_gdma_ll_channel_clear_intr(&DW_GDMA, DMA_CHANNEL, status);
    if ((status & DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE) != 0U && s_dsi.video)
        dma_send_frame();
}

DMOD_IRQ_HANDLER(11)
{
    dma_irq();
}

static void dma_irq_enable(bool enable)
{
    volatile uint32_t *map = (volatile uint32_t *)INTMTX_DMA_MAP_REG;
    volatile uint32_t *control = (volatile uint32_t *)CLIC_INT_CTRL_REG;

    Dmod_EnterCritical();
    if (enable)
    {
        *map = DMA_IRQ_ID;
        *control |= CLIC_INT_IE;
    }
    else
    {
        *control &= ~CLIC_INT_IE;
    }
    Dmod_ExitCritical();
}

static int dma_start(const void *framebuffer, uint32_t bytes)
{
    dw_gdma_dev_t *dma = &DW_GDMA;
    int __DECLARE_RCC_ATOMIC_ENV __attribute__((unused)) = 0;

    if (s_dsi.descriptor_memory == NULL)
        s_dsi.descriptor_memory = Dmod_MallocTagged(DMA_HEAP, 2U * sizeof(dw_gdma_link_list_item_t));
    uintptr_t address = ((uintptr_t)s_dsi.descriptor_memory + sizeof(dw_gdma_link_list_item_t) - 1U)
                        & ~(uintptr_t)(sizeof(dw_gdma_link_list_item_t) - 1U);
    if (s_dsi.descriptor_memory == NULL || (address >> 28) != 0x8U)
    {
        DMOD_LOG_ERROR("dmdsi: no memory of the heap \"%s\" for the descriptor of the DMA\n", DMA_HEAP);
        return -ENOMEM;
    }
    s_dsi.descriptor = (dw_gdma_link_list_item_t *)address;
    memset(s_dsi.descriptor, 0, sizeof(*s_dsi.descriptor));

    Dmod_EnterCritical();
    dw_gdma_ll_enable_bus_clock(0, true);
    dw_gdma_ll_reset_register(0);
    Dmod_ExitCritical();
    dw_gdma_ll_reset(dma);
    dw_gdma_ll_enable_controller(dma, true);
    dw_gdma_ll_enable_intr_global(dma, true);

    dw_gdma_ll_channel_set_trans_flow(dma, DMA_CHANNEL, DW_GDMA_ROLE_MEM, DW_GDMA_ROLE_PERIPH_DSI, DW_GDMA_FLOW_CTRL_SELF);
    dw_gdma_ll_channel_set_src_multi_block_type(dma, DMA_CHANNEL, DW_GDMA_BLOCK_TRANSFER_LIST);
    dw_gdma_ll_channel_set_dst_multi_block_type(dma, DMA_CHANNEL, DW_GDMA_BLOCK_TRANSFER_LIST);
    dw_gdma_ll_channel_set_src_handshake_interface(dma, DMA_CHANNEL, DW_GDMA_HANDSHAKE_HW);
    dw_gdma_ll_channel_set_dst_handshake_interface(dma, DMA_CHANNEL, DW_GDMA_HANDSHAKE_HW);
    dw_gdma_ll_channel_set_dst_handshake_periph(dma, DMA_CHANNEL, DW_GDMA_ROLE_PERIPH_DSI);
    dw_gdma_ll_channel_set_priority(dma, DMA_CHANNEL, 1);
    dw_gdma_ll_channel_set_src_outstanding_limit(dma, DMA_CHANNEL, 5);
    dw_gdma_ll_channel_set_dst_outstanding_limit(dma, DMA_CHANNEL, 2);
    dw_gdma_ll_channel_set_link_list_master_port(dma, DMA_CHANNEL, DW_GDMA_LL_MASTER_PORT_MEMORY);

    dw_gdma_link_list_item_t *item = s_dsi.descriptor;
    dw_gdma_ll_lli_set_dst_addr(item, MIPI_DSI_BRG_MEM_BASE);
    dw_gdma_ll_lli_set_src_master_port(item, (intptr_t)framebuffer);
    dw_gdma_ll_lli_set_dst_master_port(item, MIPI_DSI_BRG_MEM_BASE);
    dw_gdma_ll_lli_set_src_burst_mode(item, DW_GDMA_BURST_MODE_INCREMENT);
    dw_gdma_ll_lli_set_dst_burst_mode(item, DW_GDMA_BURST_MODE_FIXED);
    dw_gdma_ll_lli_set_src_trans_width(item, DW_GDMA_TRANS_WIDTH_64);
    dw_gdma_ll_lli_set_dst_trans_width(item, DW_GDMA_TRANS_WIDTH_64);
    dw_gdma_ll_lli_set_src_burst_items(item, DW_GDMA_BURST_ITEMS_512);
    dw_gdma_ll_lli_set_dst_burst_items(item, DW_GDMA_BURST_ITEMS_256);
    dw_gdma_ll_lli_set_src_burst_len(item, 16);
    dw_gdma_ll_lli_set_dst_burst_len(item, 16);
    dw_gdma_ll_lli_set_trans_block_size(item, bytes / 8U);
    dw_gdma_ll_lli_set_link_list_master_port(item, DW_GDMA_LL_MASTER_PORT_MEMORY);

    dw_gdma_ll_channel_enable_intr_generation(dma, DMA_CHANNEL, DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE, true);
    dw_gdma_ll_channel_enable_intr_propagation(dma, DMA_CHANNEL, DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE, true);
    s_dsi.next = (uint32_t)(uintptr_t)framebuffer;
    dma_irq_enable(true);
    return 0;
}

dmod_dmdsi_port_api_declaration(1.0, int, _start_video, ( const dmdsi_config_t *config, const void *framebuffer ))
{
    if (config == NULL || !s_dsi.link || s_dsi.video || config->pixel_clock_hz == 0U)
        return -EINVAL;
    if (framebuffer == NULL && config->pattern == dmdsi_pattern_none)
        return -EINVAL;
    uint32_t divider = (DPI_SOURCE_HZ + config->pixel_clock_hz / 2U) / config->pixel_clock_hz;
    if (divider == 0U || divider > 256U || DPI_SOURCE_HZ / divider != config->pixel_clock_hz)
        return -ENOTSUP;                    /* only the pixel clocks that the 240 MHz divides into exactly */

    dsi_host_dev_t *host = &MIPI_DSI_HOST;
    dsi_brg_dev_t *bridge = &MIPI_DSI_BRIDGE;
    int __DECLARE_RCC_ATOMIC_ENV __attribute__((unused)) = 0;

    Dmod_EnterCritical();
    mipi_dsi_ll_set_dpi_clock_source(0, MIPI_DSI_DPI_CLK_SRC_PLL_F240M);
    mipi_dsi_ll_set_dpi_clock_div(0, divider);
    mipi_dsi_ll_enable_dpi_clock(0, true);
    Dmod_ExitCritical();

    mipi_dsi_host_ll_dpi_set_vcid(host, VIRTUAL_CHANNEL);
    mipi_dsi_host_ll_dpi_set_color_coding(host, LCD_COLOR_FMT_RGB565, 0);
    mipi_dsi_host_ll_dpi_set_timing_polarity(host, false, false, false, false, false);
    mipi_dsi_host_ll_dpi_enable_lp_horizontal_timing(host, true, true);
    mipi_dsi_host_ll_dpi_enable_lp_vertical_timing(host, true, true, true, true);
    mipi_dsi_host_ll_dpi_enable_lp_command(host, true);
    mipi_dsi_host_ll_dpi_enable_frame_ack(host, true);
    mipi_dsi_host_ll_dpi_set_video_burst_type(host, MIPI_DSI_VIDEO_BURST_WITH_SYNC_PULSES);
    mipi_dsi_host_ll_dpi_set_video_packet_pixel_num(host, config->width);
    mipi_dsi_host_ll_dpi_set_trunks_num(host, 0);
    mipi_dsi_host_ll_dpi_set_null_packet_size(host, 0);
    video_timing(config);

    uint32_t frame_lines = config->vsync_width + config->vback_porch + config->height + config->vfront_porch;
    mipi_dsi_brg_ll_set_num_pixel_bits(bridge, (uint32_t)config->width * config->height * 16U);
    mipi_dsi_brg_ll_set_underrun_discard_count(bridge, frame_lines);
    mipi_dsi_brg_ll_set_input_color_format(bridge, LCD_COLOR_FMT_RGB565);
    mipi_dsi_brg_ll_set_output_color_format(bridge, LCD_COLOR_FMT_RGB565, 0);
    mipi_dsi_brg_ll_set_flow_controller(bridge, MIPI_DSI_LL_FLOW_CONTROLLER_DMA);
    mipi_dsi_brg_ll_set_multi_block_number(bridge, 1);
    mipi_dsi_brg_ll_set_burst_len(bridge, 256);
    mipi_dsi_brg_ll_set_empty_threshold(bridge, 1024 - 256);
    mipi_dsi_brg_ll_enable(bridge, true);
    mipi_dsi_brg_ll_update_dpi_config(bridge);

    mipi_dsi_host_ll_set_clock_lane_state(host, MIPI_DSI_LL_CLOCK_LANE_STATE_AUTO);
    if (framebuffer != NULL)
    {
        int ret = dma_start(framebuffer, (uint32_t)config->width * config->height * 2U);
        if (ret != 0)
            return ret;
    }
    mipi_dsi_host_ll_dpi_set_pattern_type(host, (mipi_dsi_pattern_type_t)config->pattern);
    mipi_dsi_host_ll_enable_video_mode(host, true);
    mipi_dsi_brg_ll_enable_dpi_output(bridge, config->pattern == dmdsi_pattern_none);
    mipi_dsi_brg_ll_update_dpi_config(bridge);
    bridge->int_clr.val = UINT32_MAX;
    s_dsi.video = true;
    if (framebuffer != NULL)
        dma_send_frame();
    return 0;
}

dmod_dmdsi_port_api_declaration(1.0, int, _set_framebuffer, ( const void *framebuffer ))
{
    if (!s_dsi.video || s_dsi.descriptor == NULL || framebuffer == NULL)
        return -EINVAL;
    s_dsi.next = (uint32_t)(uintptr_t)framebuffer;
    uint32_t seen = s_dsi.started;
    /* one frame started after the address was set is sent from it; the other buffer is free from then on */
    for (uint32_t waited = 0; waited <= FRAME_TIMEOUT_MS; waited++)
    {
        if (s_dsi.started != seen)
            return 0;
        Dmod_ThreadSleep(1);
    }
    DMOD_LOG_ERROR("dmdsi: the DMA did not start a new frame\n");
    return -ETIMEDOUT;
}

dmod_dmdsi_port_api_declaration(1.0, void, _set_pattern, ( dmdsi_pattern_t pattern ))
{
    if (!s_dsi.video)
        return;
    mipi_dsi_brg_ll_enable_dpi_output(&MIPI_DSI_BRIDGE, pattern == dmdsi_pattern_none);
    mipi_dsi_brg_ll_update_dpi_config(&MIPI_DSI_BRIDGE);
    mipi_dsi_host_ll_dpi_set_pattern_type(&MIPI_DSI_HOST, (mipi_dsi_pattern_type_t)pattern);
}

dmod_dmdsi_port_api_declaration(1.0, void, _sync, ( const void *address, size_t size ))
{
    if (address == NULL || size == 0U)
        return;
    int (*writeback)(uint32_t, uint32_t, uint32_t) = (int (*)(uint32_t, uint32_t, uint32_t))ROM_CACHE_WRITEBACK;
    writeback(CACHE_MAP_L1_DCACHE, (uint32_t)(uintptr_t)address, (uint32_t)size);
    writeback(CACHE_MAP_L2_CACHE, (uint32_t)(uintptr_t)address, (uint32_t)size);
}

static void collect_status(void)
{
    uint32_t raw = MIPI_DSI_BRIDGE.int_raw.val;
    if (raw & 1U)
        s_dsi.underruns++;
    if (raw & 2U)
        s_dsi.frames++;
    MIPI_DSI_BRIDGE.int_clr.val = raw;
}

dmod_dmdsi_port_api_declaration(1.0, int, _wait_frame, ( uint32_t timeout_ms ))
{
    if (!s_dsi.video)
        return -EIO;
    collect_status();                           /* what is left of an earlier frame */
    for (uint32_t waited = 0; waited <= timeout_ms; waited++)
    {
        if (MIPI_DSI_BRIDGE.int_raw.val & 2U)
        {
            collect_status();
            return 0;
        }
        Dmod_ThreadSleep(1);
    }
    return -ETIMEDOUT;
}

dmod_dmdsi_port_api_declaration(1.0, void, _get_status, ( dmdsi_status_t *status ))
{
    collect_status();
    if (status != NULL)
    {
        status->underruns = s_dsi.underruns;
        status->frames = s_dsi.frames;
    }
}

dmod_dmdsi_port_api_declaration(1.0, void, _set_backlight, ( bool on ))
{
    pin_write(s_dsi.pin_backlight, on);
}

dmod_dmdsi_port_api_declaration(1.0, void, _stop, ( void ))
{
    pin_write(s_dsi.pin_backlight, false);
    if (s_dsi.video)
    {
        mipi_dsi_host_ll_enable_video_mode(&MIPI_DSI_HOST, false);
        mipi_dsi_brg_ll_enable_dpi_output(&MIPI_DSI_BRIDGE, false);
        mipi_dsi_brg_ll_update_dpi_config(&MIPI_DSI_BRIDGE);
        s_dsi.video = false;
        dma_irq_enable(false);
        dw_gdma_ll_channel_enable(&DW_GDMA, DMA_CHANNEL, false);
    }
    if (s_dsi.descriptor_memory != NULL)
    {
        Dmod_Free(s_dsi.descriptor_memory);
        s_dsi.descriptor_memory = NULL;
        s_dsi.descriptor = NULL;
    }
    s_dsi.video = false;
    s_dsi.link = false;
}

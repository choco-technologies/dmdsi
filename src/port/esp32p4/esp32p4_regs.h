#ifndef ESP32P4_REGS_H
#define ESP32P4_REGS_H

/* The peripherals that the headers of ESP-IDF take from its linker script (soc/esp32p4/ld/esp32p4.peripherals.ld): a module
 * cannot hold absolute symbols, so they are fixed addresses here. Include before any ll header. */
#include "soc/efuse_struct.h"
#include "soc/gpio_struct.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/io_mux_struct.h"
#include "soc/mipi_dsi_bridge_struct.h"
#include "soc/mipi_dsi_host_struct.h"
#include "soc/pmu_struct.h"
#include "soc/dw_gdma_struct.h"

#define EFUSE               (*(efuse_dev_t *)0x5012D000U)
#define GPIO                (*(gpio_dev_t *)0x500E0000U)
#define HP_SYS_CLKRST       (*(hp_sys_clkrst_dev_t *)0x500E6000U)
#define IO_MUX              (*(io_mux_dev_t *)0x500E1000U)
#define MIPI_DSI_BRIDGE     (*(dsi_brg_dev_t *)0x500A0800U)
#define MIPI_DSI_HOST       (*(dsi_host_dev_t *)0x500A0000U)
#define PMU                 (*(pmu_dev_t *)0x50115000U)
#define DW_GDMA             (*(dw_gdma_dev_t *)0x50081000U)

#endif /* ESP32P4_REGS_H */

/* What the band's code uses of Ambiq's library. The two registers live in memory that no reset clears, as on the chip */
#pragma once
#include <stdint.h>
struct rig_regs { volatile uint32_t SCRATCH0, SCRATCH1; };
extern struct rig_regs rig_regs;
#define MCUCTRL (&rig_regs)
#define SRAM_BASEADDR 0x20000000u
#define TCM_MAX_SIZE 0x60000u
typedef enum { AM_HAL_PWRCTRL_SRAM_NONE } am_hal_pwrctrl_sram_select_e;
typedef struct { am_hal_pwrctrl_sram_select_e eSRAMCfg, eActiveWithMCU, eActiveWithGFX, eActiveWithDISP, eActiveWithDSP, eSRAMRetain; } am_hal_pwrctrl_sram_memcfg_t;
uint32_t am_hal_pwrctrl_sram_config(am_hal_pwrctrl_sram_memcfg_t *c);

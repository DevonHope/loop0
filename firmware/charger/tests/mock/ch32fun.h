/* Stands in for ch32fun's header when src/main.c runs on a computer: the registers it touches. The world behind them is in test_main.c.
 * Registers with side effects are reached through functions, so the model sees every access. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#define FUNCONF_SYSTEM_CORE_CLOCK 24000000
enum { PA1 = 1, PA2 = 2, PC0 = 32, PC1, PC2, PC3, PC4, PC5, PC6, PC7, PD0 = 48, PD1, PD2, PD3, PD4, PD5, PD6, PD7 };
enum { GPIO_CFGLR_IN_ANALOG = 0, GPIO_CFGLR_OUT_10Mhz_PP = 1, GPIO_CFGLR_IN_FLOAT = 4, GPIO_CFGLR_OUT_10Mhz_OD = 5, GPIO_CFGLR_IN_PUPD = 8 };
struct m_iwdg { uint32_t CTLR, PSCR, RLDR, STATR; };
struct m_rcc { uint32_t CFGR0, APB2PCENR, APB2PRSTR, APB1PCENR, RSTSCKR; };
struct m_adc { uint32_t RSQR1, RSQR2, RSQR3, SAMPTR2, CTLR2, STATR, RDATAR; };
struct m_exten { uint32_t EXTEN_CTR; };
struct m_afio { uint32_t EXTICR; };
struct m_exti { uint32_t EVENR, RTENR, FTENR; };
struct m_pwr { uint32_t AWUPSC, AWUWR, AWUCSR, CTLR; };
struct m_pfic { uint32_t SCTLR; };
struct m_syst { uint32_t CNT; };
struct m_iwdg *m_iwdg(void);
struct m_rcc *m_rcc(void);
struct m_adc *m_adc(void);
struct m_syst *m_syst(void);
extern struct m_exten m_exten;
extern struct m_afio m_afio;
extern struct m_exti m_exti;
extern struct m_pwr m_pwr;
extern struct m_pfic m_pfic;
#define IWDG m_iwdg()
#define RCC m_rcc()
#define ADC1 m_adc()
#define SysTick m_syst()
#define EXTEN (&m_exten)
#define AFIO (&m_afio)
#define EXTI (&m_exti)
#define PWR (&m_pwr)
#define PFIC (&m_pfic)
#define IWDG_WriteAccess_Enable 0x5555u
#define CTLR_KEY_Reload 0xAAAAu
#define CTLR_KEY_Enable 0xCCCCu
#define IWDG_PVU 1u
#define IWDG_RVU 2u
#define RCC_APB2Periph_ADC1 0x200u
#define RCC_AFIOEN 1u
#define RCC_APB1Periph_PWR 0x10000000u
#define RCC_LSION 1u
#define RCC_LSIRDY 2u
#define RCC_RMVF 0x01000000u
#define RCC_IWDGRSTF 0x20000000u
#define ADC_ADON 1u
#define ADC_CAL 4u
#define ADC_RSTCAL 8u
#define ADC_EXTSEL 0xE0000u
#define ADC_SWSTART 0x400000u
#define ADC_EOC 2u
#define EXTEN_OPA_EN 0x10000u
#define EXTEN_OPA_NSEL 0x20000u
#define EXTEN_OPA_PSEL 0x40000u
#define EXTI_Line2 4u
#define EXTI_Line4 16u
#define EXTI_Line5 32u
#define EXTI_Line9 512u
#define PWR_AWU_Prescaler_61440 15u
#define PWR_CTLR_PDDS 2u
#define DBGMCU_IWDG_STOP 0x100u
void funDigitalWrite(int pin, int level);
int funDigitalRead(int pin);
void funPinMode(int pin, int mode);
void Delay_Us(int us);
void __WFE(void);
static inline void funGpioInitAll(void) {}
static inline void SystemInit(void) {}
static inline uint32_t __get_DEBUG_CR(void) { return 0; }
static inline void __set_DEBUG_CR(uint32_t v) { (void)v; }

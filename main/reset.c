// SPDX-License-Identifier: GPL-3.0-only

#include <stdio.h>

#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <soc/gpio_periph.h>
#include <soc/gpio_reg.h>
#include <soc/io_mux_reg.h>
#include <soc/rtc_io_reg.h>
#include <esp_log.h>

#include "config.h"
#include "defs.h"
#include "freertos/idf_additions.h"
#include "sd.h"
#include "spi.h"
#include "wifi.h"

// (1) SMC reset, RESB High -> Low
//     Normal reset procedures
//     Don't hold reset, SMC will do that for us
// (2) SMC power off, RESB High -> Low
//     Normal reset procedures
//     Don't hold reset, either:
//         - System is eventually powered back on, SMC holds reset 500ms
//         - Calypso is unplugged

// (3) Power on reset
//     Normal reset procedures
//     Hold reset 500ms, we can't differentiate between
//        power on reset and Calypso reset
// (4) Calypso reset pressed
//     Same as (3)

// Reset procedures
//     Assert RESB
//     Reset SPI bus, to clear in-progress transactions
//     Wait for DOS task to stop and end in-progress transactions
//     (Optionally) Wait 500ms
//     Deassert RESB
//
//     Wait for CDONE high

void do_reset(bool long_reset);
void reset_init();
void default_cfg();
void reload_cfg();

static bool DRAM_ATTR s_reset_done = false;
static bool DRAM_ATTR s_cdone = false;
// software JP1 closed (reset_flash_select), and the CDONE level to go back to
static volatile bool DRAM_ATTR s_jp1 = false;
static int                     s_jp1_level;
// set by reset_isr, cleared by do_reset; the LP message can get lost
static volatile bool DRAM_ATTR s_reset_pending = false;
// we're driving RESB ourselves, ignore our own edge
static volatile bool DRAM_ATTR s_in_reset = false;
static portMUX_TYPE s_cdone_lock = portMUX_INITIALIZER_UNLOCKED;
// for GET /cdone
static volatile uint32_t DRAM_ATTR s_cdone_edges = 0;
static volatile uint32_t DRAM_ATTR s_cdone_isr_claims = 0;
static volatile uint32_t           s_cdone_timer_claims = 0;
static volatile uint32_t           s_cdone_timeout_claims = 0;
// CDONE never read high before the timeout (CDONE LED clamp)
static volatile bool               s_cdone_led_bug = false;
static volatile uint32_t           s_resets = 0;

// VERA's SD card is only on the bus while CDONE is high (U2/U4 on VERA)
#ifdef CONFIG_X_VERA_SD
#define CDONE_KEEP_CARD true
#else
#define CDONE_KEEP_CARD false
#endif

// release: leave CDONE high, but only if it reads high; a clamped level
// leaves U2/U4 half selecting the card and the config flash
static bool IRAM_ATTR cdone_claim(bool release)
{
    bool claimed = false;

    portENTER_CRITICAL_SAFE(&s_cdone_lock);
    // Once per reset, and only after do_reset() has let go of RESB
    if (s_reset_done && !s_cdone) {
        if (!release)
            gpio_set_level(CONFIG_X_GPIO_CDONE, 0);
        s_cdone = true;
        claimed = true;
    }
    portEXIT_CRITICAL_SAFE(&s_cdone_lock);
    return claimed;
}

static void IRAM_ATTR cdone_isr(void *arg)
{
    s_cdone_edges++;
    // with the card kept, a glitch isn't enough: the level has to be high
    if (CDONE_KEEP_CARD && gpio_get_level(CONFIG_X_GPIO_CDONE) == 0)
        return;
    // This ISR tends to get triggered multiple times, only the first
    // one gets through cdone_claim()
    if (cdone_claim(CDONE_KEEP_CARD)) {
        s_cdone_isr_claims++;
        xTaskNotifyIndexedFromISR(g_dos_task, DOS_MAILBOX, DOS_MSG_START, eSetValueWithOverwrite, NULL);
    }
}

static void IRAM_ATTR reset_isr(void *arg)
{
    if (s_in_reset)
        return;

    portENTER_CRITICAL_ISR(&s_cdone_lock);
    gpio_set_level(CONFIG_X_GPIO_CDONE, 1);
    s_reset_done = false;
    s_jp1 = false;
    portEXIT_CRITICAL_ISR(&s_cdone_lock);
    s_reset_pending = true;
    BaseType_t higher_priority_task_woken = pdFALSE;
    xTaskNotifyIndexedFromISR(
        g_lp_task,
        LP_MAILBOX,
        LP_RESET_MSG_RESET_SHORT,
        eSetValueWithoutOverwrite,
        &higher_priority_task_woken);
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

// Hold VERA in reset for the flasher. do_reset() lets go of it again.
void reset_hold()
{
    s_in_reset = true;
    portENTER_CRITICAL(&s_cdone_lock);
    gpio_set_level(CONFIG_X_GPIO_CDONE, 1);
    s_reset_done = false;
    s_jp1 = false;
    portEXIT_CRITICAL(&s_cdone_lock);
    gpio_set_level(CONFIG_X_GPIO_RESET, 0);
}

bool reset_cdone_led_bug()
{
    return s_cdone_led_bug;
}

bool reset_pending()
{
    return s_reset_pending;
}

// Software JP1 ("X-J1"/"X-J0" from the X16): CDONE low sends VERA's SPI select to its
// config flash instead of the card (U2 on VERA), which is all the JP1 jumper does. Boards
// without the jumper (OtterX) need it for CX16-UPDATE. Only while VERA is configured; any
// reset drops it, so a crashed updater can't leave the card unreachable. CDONE has to be
// free again before a warmboot (CTRL bit 7): with it held low the image select is lost.
bool reset_flash_select(bool close)
{
    bool ok = true;

    portENTER_CRITICAL(&s_cdone_lock);
    if (close) {
        if (!s_reset_done || !s_cdone || s_in_reset) {
            ok = false;
        } else if (!s_jp1) {
            s_jp1_level = gpio_get_level(CONFIG_X_GPIO_CDONE) && CDONE_KEEP_CARD && !s_cdone_led_bug;
            s_jp1 = true;
            gpio_set_level(CONFIG_X_GPIO_CDONE, 0);
        }
    } else if (s_jp1) {
        s_jp1 = false;
        gpio_set_level(CONFIG_X_GPIO_CDONE, s_jp1_level);
    }
    portEXIT_CRITICAL(&s_cdone_lock);
    return ok;
}

// Every 300ms from the LP timer: catch a missed CDONE edge and a lost
// reset message. iCE40UP tCONFIG is at most 140 ms after CRESET_B goes high.
void reset_check()
{
#if CONFIG_X_CDONE_TIMEOUT_MS > 0
    static bool       creset_high = false;
    static TickType_t creset_high_since;
#endif

    if (s_reset_pending) {
        xTaskNotifyIndexed(g_lp_task, LP_MAILBOX, LP_RESET_MSG_RESET_SHORT, eSetValueWithoutOverwrite);
        return;
    }
    // the SMC can still be holding RESB after we let go
    if (!s_reset_done || s_cdone || gpio_get_level(CONFIG_X_GPIO_RESET) == 0) {
#if CONFIG_X_CDONE_TIMEOUT_MS > 0
        creset_high = false;
#endif
        return;
    }
    if (gpio_get_level(CONFIG_X_GPIO_CDONE) == 1 && cdone_claim(CDONE_KEEP_CARD)) {
        LOG(reset, "missed CDONE edge");
        s_cdone_timer_claims++;
        xTaskNotifyIndexed(g_dos_task, DOS_MAILBOX, DOS_MSG_START, eSetValueWithOverwrite);
        return;
    }

    // the CDONE LED can clamp it below V_IH, so take it after a timeout
#if CONFIG_X_CDONE_TIMEOUT_MS > 0
    if (!creset_high) {
        creset_high = true;
        creset_high_since = xTaskGetTickCount();
    } else if (xTaskGetTickCount() - creset_high_since >= pdMS_TO_TICKS(CONFIG_X_CDONE_TIMEOUT_MS)
        && cdone_claim(false)) {
        // even with X_VERA_SD, a clamped CDONE can't select the card cleanly
        LOG(reset, "CDONE never read high, taking it");
        s_cdone_timeout_claims++;
        s_cdone_led_bug = true;
        xTaskNotifyIndexed(g_dos_task, DOS_MAILBOX, DOS_MSG_START, eSetValueWithOverwrite);
    }
#endif
}

void reset_init()
{
    gpio_set_intr_type(CONFIG_X_GPIO_RESET, GPIO_INTR_NEGEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_RESET, reset_isr, NULL);

    gpio_set_intr_type(CONFIG_X_GPIO_CDONE, GPIO_INTR_POSEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_CDONE, cdone_isr, NULL);
    gpio_intr_enable(CONFIG_X_GPIO_CDONE);

    spi_start();
    // Need to long reset, since Calypso might have been reset
    // on its own.
    do_reset(true);
}

void reset_handle_msg(uint32_t msg)
{
    bool long_reset = false;
    switch (msg) {
    case LP_RESET_MSG_RESET_LONG:
        long_reset = true;
        // fallthrough
    case LP_RESET_MSG_RESET_SHORT:
        // only reset_isr sends this, it may be handled already
        if (!long_reset && !s_reset_pending)
            break;
        spi_end();
        spi_start();
        do_reset(long_reset);
        break;
    case LP_RESET_MSG_START_SOFT: {
        // the host only answers while it polls us, don't wait on it forever
        TickType_t start = xTaskGetTickCount();
        g_reset_byte = 1;
        while (!lp_task_wait_for_timeout(LP_RESET_MSG_CONT_SOFT, pdMS_TO_TICKS(100))) {
            if (reset_pending() || xTaskGetTickCount() - start > pdMS_TO_TICKS(5000)) {
                LOG(reset, "soft reset abandoned");
                g_reset_byte = 0;
                return;
            }
        }

        xTaskNotifyIndexed(g_dos_task,
            DOS_MAILBOX,
            DOS_MSG_STOP_LP,
            eSetValueWithOverwrite);
        lp_task_wait_for(LP_MSG_ACK);

        spi_end();
        spi_start();

        xTaskNotifyIndexed(g_dos_task,
            DOS_MAILBOX,
            DOS_MSG_START,
            eSetValueWithOverwrite);

        g_reset_byte = 2;
        spi_slave_hd_write_buffer(SPI2_HOST, 2, (uint8_t *)&g_reset_byte, 1);

        break;
    }
    default:
        break;
    }
}

void do_reset(bool long_reset)
{
    s_in_reset = true;
    s_reset_pending = false;
    s_resets++;
    portENTER_CRITICAL(&s_cdone_lock);
    gpio_set_level(CONFIG_X_GPIO_CDONE, 1);
    s_reset_done = false;
    s_jp1 = false;
    portEXIT_CRITICAL(&s_cdone_lock);
    gpio_set_level(CONFIG_X_GPIO_RESET, 0);

    LOG_IF(reset, "resetting");

    while (g_dos_task == NULL)
        vTaskDelay(1);
    xTaskNotifyIndexed(g_dos_task, DOS_MAILBOX, DOS_MSG_STOP_LP, eSetValueWithOverwrite);
    // don't hold the X16 in reset forever if the DOS task is stuck
    if (!lp_task_wait_for_timeout(LP_MSG_ACK, pdMS_TO_TICKS(3000)))
        LOG(reset, "DOS task didn't stop within 3 s, releasing reset anyway");

    if (long_reset)
        vTaskDelay(pdMS_TO_TICKS(500));

    portENTER_CRITICAL(&s_cdone_lock);
    s_reset_done = true;
    s_cdone = false;
    portEXIT_CRITICAL(&s_cdone_lock);
    gpio_set_level(CONFIG_X_GPIO_RESET, 1);
    s_in_reset = false;
}

// Text for GET /cdone: CDONE as the ESP sees it (released, D7 lit, it should
// read 1) and the reset and SPI counters. Takes about 1 s.
int reset_cdone_report(char *buf, size_t len)
{
    unsigned fast = 0, slow = 0;
    int      n;

    // back to back, a few ms: catches noise around the threshold
    for (int i = 0; i < 10000; i++)
        fast += gpio_get_level(CONFIG_X_GPIO_CDONE);
    // one per tick for 1 s
    for (int i = 0; i < 1000; i++) {
        slow += gpio_get_level(CONFIG_X_GPIO_CDONE);
        vTaskDelay(1);
    }

    n = snprintf(buf, len,
        "cdone now:       %d\n"
        "cdone fast high: %u / 10000\n"
        "cdone slow high: %u / 1000 (1 s)\n"
        "creset now:      %d\n"
        "reset done:      %d\n"
        "cdone claimed:   %d (ours: low, or left high in VERA SD mode)\n"
        "reset pending:   %d\n"
        "in reset:        %d\n"
        "resets:          %lu\n"
        "cdone edges:     %lu\n"
        "claims by edge:  %lu\n"
        "claims by timer: %lu (read high)\n"
        "claims by timeout: %lu\n"
        "VERA SD mode:    %d (CDONE left high when it reads high)\n"
        "CDONE LED bug:   %d (never read high, forced low after %d ms)\n"
        "SCLK filter:     %d (drops clock glitches from the shared bus)\n"
        "SPI rx dropped:  %u (misframed DOS requests, answered not present)\n"
        "SPI rx merged:   %u (unfinished request, the last one used)\n"
        "SPI timing (us): %lu cycles, work %llu, collect %llu; %lu gaps %llu\n",
        gpio_get_level(CONFIG_X_GPIO_CDONE), fast, slow,
        gpio_get_level(CONFIG_X_GPIO_RESET),
        s_reset_done, s_cdone, s_reset_pending, s_in_reset,
        (unsigned long)s_resets, (unsigned long)s_cdone_edges,
        (unsigned long)s_cdone_isr_claims, (unsigned long)s_cdone_timer_claims,
        (unsigned long)s_cdone_timeout_claims, (int)CDONE_KEEP_CARD,
        (int)s_cdone_led_bug, CONFIG_X_CDONE_TIMEOUT_MS,
        (REG_READ(GPIO_PIN_MUX_REG[CONFIG_X_GPIO_FPGA_SCLK]) & FILTER_EN) != 0,
        g_spi_rx_bad, g_spi_rx_merged, (unsigned long)g_spi_cycles,
        (unsigned long long)g_spi_t_work, (unsigned long long)g_spi_t_collect,
        (unsigned long)g_spi_gaps, (unsigned long long)g_spi_t_gap);
    if (n < 0 || (size_t)n >= len)
        return n;

#if CONFIG_X_GPIO_CDONE == 14
    // the pin's live setup, to rule out a bad pad config
    uint32_t iomux = REG_READ(IO_MUX_GPIO14_REG);
    uint32_t pin = REG_READ(GPIO_PIN14_REG);
    uint32_t outsel = REG_READ(GPIO_FUNC14_OUT_SEL_CFG_REG);
    uint32_t rtc = REG_READ(RTC_IO_TOUCH_PAD14_REG);

    n += snprintf(buf + n, len - n,
        "\nGPIO14 registers\n"
        "IO_MUX:          0x%08lx\n"
        "  input enable:  %d\n"
        "  pull-up:       %d\n"
        "  pull-down:     %d\n"
        "  function:      %lu (1 = GPIO)\n"
        "  drive:         %lu\n"
        "  filter:        %d\n"
        "GPIO_PIN14:      0x%08lx (open drain %d, int type %lu)\n"
        "out sel:         0x%08lx (sig %lu, 256 = GPIO_OUT)\n"
        "out enable:      %d\n"
        "out level:       %d\n"
        "in level:        %d\n"
        "RTC pad:         0x%08lx (rtc mux %d, rtc pu %d, rtc pd %d)\n",
        (unsigned long)iomux,
        (iomux & FUN_IE) != 0, (iomux & FUN_PU) != 0, (iomux & FUN_PD) != 0,
        (unsigned long)((iomux >> MCU_SEL_S) & MCU_SEL),
        (unsigned long)((iomux >> FUN_DRV_S) & FUN_DRV),
        (iomux & FILTER_EN) != 0,
        (unsigned long)pin, (pin & GPIO_PIN14_PAD_DRIVER) != 0,
        (unsigned long)((pin >> GPIO_PIN14_INT_TYPE_S) & GPIO_PIN14_INT_TYPE),
        (unsigned long)outsel, (unsigned long)(outsel & GPIO_FUNC14_OUT_SEL),
        (int)((REG_READ(GPIO_ENABLE_REG) >> 14) & 1),
        (int)((REG_READ(GPIO_OUT_REG) >> 14) & 1),
        (int)((REG_READ(GPIO_IN_REG) >> 14) & 1),
        (unsigned long)rtc, (rtc & RTC_IO_TOUCH_PAD14_MUX_SEL) != 0,
        (rtc & RTC_IO_TOUCH_PAD14_RUE) != 0, (rtc & RTC_IO_TOUCH_PAD14_RDE) != 0);
#endif
    return n;
}

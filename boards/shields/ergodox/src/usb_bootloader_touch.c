/*
 * 1200-baud USB CDC ACM touch bootloader entry for nRF52840 (Adafruit UF2 bootloader).
 *
 * Polls UART line control without registering any RX/TX IRQ callback so ZMK Studio
 * RPC (studio-rpc-usb-uart) continues to own the CDC ACM data path uninterrupted.
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/logging/log.h>

#ifdef CONFIG_SOC_FAMILY_NRF
#include <soc.h>
#endif

#if IS_ENABLED(CONFIG_USB_DEVICE_STACK) && !IS_ENABLED(CONFIG_ZMK_USB) && \
    !IS_ENABLED(CONFIG_USB_DEVICE_INITIALIZE_AT_BOOT)
#include <zephyr/usb/usb_device.h>
#endif

LOG_MODULE_REGISTER(usb_bl_touch, CONFIG_ZMK_LOG_LEVEL);

#define DFU_MAGIC_UF2_RESET 0x57
#define POLL_INTERVAL_VBUS_MS 100
#define POLL_INTERVAL_IDLE_MS 1000

/*
 * Prefer ZMK Studio's CDC ACM UART when present so both share the single interface;
 * otherwise fall back to any enabled zephyr,cdc-acm-uart node (used on peripherals).
 */
#if DT_HAS_CHOSEN(zmk_studio_rpc_uart)
#if DT_NODE_HAS_COMPAT(DT_CHOSEN(zmk_studio_rpc_uart), zephyr_cdc_acm_uart) && \
    DT_NODE_HAS_STATUS(DT_CHOSEN(zmk_studio_rpc_uart), okay)
#define USB_BL_CDC_NODE DT_CHOSEN(zmk_studio_rpc_uart)
#endif
#endif

#if !defined(USB_BL_CDC_NODE) && DT_HAS_COMPAT_STATUS_OKAY(zephyr_cdc_acm_uart)
#define USB_BL_CDC_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_cdc_acm_uart)
#endif

#if !defined(USB_BL_CDC_NODE)
#warning "usb_bootloader_touch: no okay zephyr,cdc-acm-uart node found; 1200-baud touch disabled"
#elif !defined(CONFIG_UART_LINE_CTRL)
#warning "usb_bootloader_touch: CONFIG_UART_LINE_CTRL is disabled; 1200-baud touch disabled"
#else

static const struct device *const cdc_dev = DEVICE_DT_GET(USB_BL_CDC_NODE);
static struct k_work_delayable touch_poll_work;
static bool rebooting;

static inline bool usb_vbus_present(void) {
#if defined(CONFIG_SOC_FAMILY_NRF) && defined(NRF_POWER) && \
    defined(POWER_USBREGSTATUS_VBUSDETECT_Msk)
    return (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0U;
#else
    return true;
#endif
}

static void touch_poll_handler(struct k_work *work) {
    ARG_UNUSED(work);

    if (rebooting) {
        return;
    }

    if (!usb_vbus_present()) {
        k_work_reschedule(&touch_poll_work, K_MSEC(POLL_INTERVAL_IDLE_MS));
        return;
    }

    if (!device_is_ready(cdc_dev)) {
        k_work_reschedule(&touch_poll_work, K_MSEC(POLL_INTERVAL_VBUS_MS));
        return;
    }

    uint32_t dtr = 0;
    uint32_t baud = 0;

    (void)uart_line_ctrl_get(cdc_dev, UART_LINE_CTRL_DTR, &dtr);
    int ret_baud = uart_line_ctrl_get(cdc_dev, UART_LINE_CTRL_BAUD_RATE, &baud);

    if (ret_baud == 0 && baud == 1200U) {
        rebooting = true;
        LOG_INF("1200-baud touch detected (dtr=%u); rebooting into UF2 bootloader", dtr);
#if defined(CONFIG_SOC_FAMILY_NRF) && defined(NRF_POWER)
        NRF_POWER->GPREGRET = DFU_MAGIC_UF2_RESET;
#endif
        sys_reboot(SYS_REBOOT_COLD);
        return;
    }

    k_work_reschedule(&touch_poll_work, K_MSEC(POLL_INTERVAL_VBUS_MS));
}

static int usb_bootloader_touch_init(void) {
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK) && !IS_ENABLED(CONFIG_ZMK_USB) && \
    !IS_ENABLED(CONFIG_USB_DEVICE_INITIALIZE_AT_BOOT)
    /*
     * Split peripherals have CONFIG_ZMK_USB=n, so ZMK's USB HID stack does not
     * call usb_enable(). Enable the USB device stack here so CDC ACM enumerates
     * when plugged in (safe if already enabled elsewhere).
     */
    int usb_ret = usb_enable(NULL);
    if (usb_ret != 0 && usb_ret != -EALREADY) {
        LOG_WRN("usb_enable failed: %d", usb_ret);
    }
#endif

    k_work_init_delayable(&touch_poll_work, touch_poll_handler);
    k_work_reschedule(&touch_poll_work, K_MSEC(POLL_INTERVAL_VBUS_MS));
    LOG_DBG("USB 1200-baud bootloader touch polling started");
    return 0;
}

SYS_INIT(usb_bootloader_touch_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif /* USB_BL_CDC_NODE && CONFIG_UART_LINE_CTRL */

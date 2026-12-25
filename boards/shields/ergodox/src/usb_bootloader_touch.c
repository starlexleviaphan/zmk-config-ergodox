/*
 * 1200-baud USB CDC ACM touch bootloader entry for nRF52840 (Adafruit UF2 bootloader).
 *
 * Uses Zephyr's event-driven CDC ACM DTE rate callback so there is no idle polling
 * on battery-powered halves and no RX/TX IRQ conflict with ZMK Studio RPC.
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart/cdc_acm.h>
#include <zephyr/sys/atomic.h>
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
#define REBOOT_DELAY_MS 50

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
#elif !IS_ENABLED(CONFIG_CDC_ACM_DTE_RATE_CALLBACK_SUPPORT)
#warning "usb_bootloader_touch: CONFIG_CDC_ACM_DTE_RATE_CALLBACK_SUPPORT is disabled; 1200-baud touch disabled"
#else

static const struct device *const cdc_dev = DEVICE_DT_GET(USB_BL_CDC_NODE);
static struct k_work_delayable reboot_work;
static atomic_t reboot_scheduled = ATOMIC_INIT(0);

static void reboot_work_handler(struct k_work *work) {
    ARG_UNUSED(work);

    LOG_INF("1200-baud touch detected; rebooting into UF2 bootloader (magic=0x%02x)",
            DFU_MAGIC_UF2_RESET);

#if IS_ENABLED(CONFIG_NRF_STORE_REBOOT_TYPE_GPREGRET)
    /*
     * Zephyr's nRF52 sys_arch_reboot(type) writes `type` directly to GPREGRET.
     * Passing SYS_REBOOT_COLD (1) would overwrite 0x57; pass the magic value directly.
     */
    sys_reboot(DFU_MAGIC_UF2_RESET);
#elif defined(CONFIG_SOC_FAMILY_NRF) && defined(NRF_POWER)
    NRF_POWER->GPREGRET = DFU_MAGIC_UF2_RESET;
    sys_reboot(SYS_REBOOT_COLD);
#else
    sys_reboot(SYS_REBOOT_COLD);
#endif
}

static void dte_rate_cb(const struct device *dev, uint32_t rate) {
    ARG_UNUSED(dev);

    if (rate == 1200U && atomic_cas(&reboot_scheduled, 0, 1)) {
        k_work_reschedule(&reboot_work, K_MSEC(REBOOT_DELAY_MS));
    }
}

static int usb_bootloader_touch_init(void) {
    k_work_init_delayable(&reboot_work, reboot_work_handler);

    if (!device_is_ready(cdc_dev)) {
        LOG_WRN("CDC ACM device not ready; 1200-baud touch disabled");
        return -ENODEV;
    }

    int cb_ret = cdc_acm_dte_rate_callback_set(cdc_dev, dte_rate_cb);
    if (cb_ret != 0) {
        LOG_WRN("cdc_acm_dte_rate_callback_set failed: %d", cb_ret);
        return cb_ret;
    }

#if IS_ENABLED(CONFIG_USB_DEVICE_STACK) && !IS_ENABLED(CONFIG_ZMK_USB) && \
    !IS_ENABLED(CONFIG_USB_DEVICE_INITIALIZE_AT_BOOT)
    /*
     * Split peripherals have CONFIG_ZMK_USB=n, so ZMK's USB HID stack does not
     * call usb_enable(). Enable the USB device stack here after registering the
     * DTE rate callback so CDC ACM enumerates cleanly when plugged in.
     */
    int usb_ret = usb_enable(NULL);
    if (usb_ret != 0 && usb_ret != -EALREADY) {
        LOG_WRN("usb_enable failed: %d", usb_ret);
    }
#endif

    LOG_DBG("USB 1200-baud bootloader touch callback registered");
    return 0;
}

SYS_INIT(usb_bootloader_touch_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif /* USB_BL_CDC_NODE && CONFIG_CDC_ACM_DTE_RATE_CALLBACK_SUPPORT */

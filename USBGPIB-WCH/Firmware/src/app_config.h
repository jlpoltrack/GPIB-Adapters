#ifndef APP_CONFIG_H_
#define APP_CONFIG_H_

/* USBGPIB-WCH identity for gpib-core */

#define APP_FW_VERSION       "0.4.0" /* the release tag without "v"; APP_USB_BCD holds only X.Y */
#define APP_PROLOGIX_VERSION "USBGPIB-WCH version " APP_FW_VERSION " (Prologix GPIB-USB compatible)"

/* WARNING: 1209:0001 is the pid.codes test PID, for private testing only. It is not unique and must not ship on
 * boards that are distributed: register a PID at pid.codes and put it here. */
#define APP_USB_VID          0x1209
#define APP_USB_PID          0x0001
#define APP_USB_BCD          0x0040 /* firmware v0.4 (0.2 skipped: the family shares the release number) */
#define APP_USB_MANUFACTURER "USBGPIB-WCH"
#define APP_USB_PRODUCT      "USB GPIB adapter"
#define APP_DFU_ATTR         DFU_ATTR_WILL_DETACH /* detach lands in WCH's ROM ISP, not a DFU device */

#endif /* APP_CONFIG_H_ */

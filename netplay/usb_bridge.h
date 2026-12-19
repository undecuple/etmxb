#ifndef ETM_USB_BRIDGE_H
#define ETM_USB_BRIDGE_H

#include "etm_session.h"

/* The session owner supplies a completed pair. NULL restores offline input.
 * USB reads never drive the network or advance simulation time. */
void etm_usb_publish(const etm_report seats[2]);
int etm_usb_local(etm_report *report);
void etm_usb_counts(unsigned counts[2]);

#endif

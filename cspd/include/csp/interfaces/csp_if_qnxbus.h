/*
 * CSP over QNX message passing.
 *
 * cspd is a resource manager that owns the node's CSP bus. A process joins
 * the bus by opening /dev/csp/bus and claiming an address. From then on:
 *
 *   write(fd, frame, len)   sends one CSP frame to the bus
 *   read(fd, buf, size)     blocks until one CSP frame arrives for this node
 *
 * Both are single QNX messages (MsgSend) to cspd. Frames use the normal CSP
 * wire format, header included.
 */
#pragma once

#include <csp/csp.h>
#include <csp/csp_interface.h>
#include <devctl.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CSP_QNXBUS_DEFAULT_PATH "/dev/csp/bus"
#define CSP_QNXBUS_NAME_MAX     16

/** Sent with DCMD_CSP_ATTACH to claim an address on the bus. */
typedef struct {
	uint16_t addr;                       /**< Address this process wants */
	uint16_t reserved;
	char name[CSP_QNXBUS_NAME_MAX];      /**< Shown in /dev/csp/nodes */
} csp_qnxbus_attach_t;

/** Returned by DCMD_CSP_INFO. */
typedef struct {
	uint16_t router_addr;                /**< Address of cspd itself */
	uint16_t netmask;                    /**< Network bits of the bus subnet */
	uint16_t mtu;                        /**< Largest frame accepted, in bytes */
	uint8_t version;                     /**< CSP header version (1 or 2) */
	uint8_t reserved;
} csp_qnxbus_info_t;

#define DCMD_CSP_ATTACH __DIOT(_DCMD_MISC, 0x40, csp_qnxbus_attach_t)
#define DCMD_CSP_INFO   __DIOF(_DCMD_MISC, 0x41, csp_qnxbus_info_t)

/**
 * Join the bus served by cspd and register it as a libcsp interface.
 *
 * The interface becomes the default route. If cspd goes away the interface
 * keeps trying to rejoin with the same address; frames sent meanwhile are
 * dropped and counted in tx_error. See csp_qnxbus_is_connected().
 *
 * The address belongs to the calling process. A child made with fork()
 * cannot use it and must join under an address of its own.
 *
 * @param path      bus device, NULL for #CSP_QNXBUS_DEFAULT_PATH
 * @param addr      CSP address to claim
 * @param node_name short name shown in /dev/csp/nodes
 * @param iface     set to the new interface, may be NULL
 * @return #CSP_ERR_NONE, #CSP_ERR_DRIVER if the bus cannot be opened or
 *         cspd will not give this process the address, #CSP_ERR_USED if the
 *         address is taken, #CSP_ERR_INVAL if the address is not on the bus
 *         or cspd runs another CSP version or a larger frame size.
 */
int csp_qnxbus_open_and_add_interface(const char * path, uint16_t addr, const char * node_name, csp_iface_t ** iface);

/**
 * Route received frames on the interface's own receive thread.
 *
 * libcsp normally hands every received frame to a separate router thread,
 * which the application runs in a loop around csp_route_work(). That costs a
 * thread switch per frame. A node whose only interface is this one does not
 * need it: with this enabled, do not start a router thread at all.
 *
 * It is for nodes that use connectionless CSP only. libcsp's routing step is
 * also what runs its RDP timers, so with this enabled retransmissions and
 * connection timeouts happen only when a frame arrives. Do not enable it
 * together with a router thread or other interfaces, and do not send to the
 * loopback address (0): each such frame leaves one bus frame waiting for
 * the next arrival.
 *
 * @return #CSP_ERR_NONE, or #CSP_ERR_INVAL for another kind of interface
 */
int csp_qnxbus_route_inline(csp_iface_t * iface, int enable);

/**
 * Whether the interface is joined to cspd right now.
 *
 * @return 1 if joined, 0 while cspd is away or for another kind of interface
 */
int csp_qnxbus_is_connected(csp_iface_t * iface);

/**
 * Leave the bus: stops the receive thread, removes the interface from
 * libcsp and releases the address. The caller must have stopped sending
 * through the interface first.
 *
 * @return #CSP_ERR_NONE, or #CSP_ERR_INVAL for another kind of interface
 */
int csp_qnxbus_close(csp_iface_t * iface);

#ifdef __cplusplus
}
#endif

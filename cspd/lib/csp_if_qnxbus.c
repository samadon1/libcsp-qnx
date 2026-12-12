/*
 * libcsp interface that reaches the CSP bus through cspd, using QNX message
 * passing. See csp_if_qnxbus.h.
 */

#include <csp/interfaces/csp_if_qnxbus.h>

#include <csp/csp_id.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define REJOIN_PERIOD_US 200000

typedef struct {
	csp_iface_t iface;
	csp_qnxbus_attach_t attach;
	char * path;
	volatile int fd;
	pthread_t rx_thread;
} qnxbus_t;

/* Opens the bus and claims the address. Returns 0 or an errno value. */
static int qnxbus_join(qnxbus_t * bus, csp_qnxbus_info_t * info) {

	int fd = open(bus->path, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		return errno;
	}

	int ret = EOK;
	if (info != NULL) {
		ret = devctl(fd, DCMD_CSP_INFO, info, sizeof(*info), NULL);
	}
	if (ret == EOK) {
		ret = devctl(fd, DCMD_CSP_ATTACH, &bus->attach, sizeof(bus->attach), NULL);
	}
	if (ret != EOK) {
		close(fd);
		return ret;
	}

	bus->fd = fd;
	return EOK;
}

static int qnxbus_tx(csp_iface_t * iface, uint16_t via, csp_packet_t * packet, int from_me) {

	(void)via;
	(void)from_me;
	qnxbus_t * bus = iface->driver_data;

	csp_id_prepend(packet);
	if (write(bus->fd, packet->frame_begin, packet->frame_length) != (ssize_t)packet->frame_length) {
		iface->tx_error++;
	}
	csp_buffer_free(packet);

	return CSP_ERR_NONE;
}

static void * qnxbus_rx(void * param) {

	qnxbus_t * bus = param;

	while (1) {
		csp_packet_t * packet = csp_buffer_get(0);
		if (packet == NULL) {
			usleep(10000);
			continue;
		}

		int header_size = csp_id_setup_rx(packet);
		ssize_t len = read(bus->fd, packet->frame_begin, sizeof(packet->data) + header_size);

		if (len < header_size) {
			csp_buffer_free(packet);
			if (len < 0 && errno == EINTR) {
				continue;
			}
			if (len >= 0) {
				bus->iface.frame++;
				continue;
			}
			/* cspd is gone. Rejoin with the same address when it is back. */
			close(bus->fd);
			while (qnxbus_join(bus, NULL) != EOK) {
				usleep(REJOIN_PERIOD_US);
			}
			continue;
		}

		packet->frame_length = len;
		if (csp_id_strip(packet) != 0) {
			bus->iface.frame++;
			csp_buffer_free(packet);
			continue;
		}

		csp_qfifo_write(packet, &bus->iface, NULL);
	}

	return NULL;
}

int csp_qnxbus_open_and_add_interface(const char * path, uint16_t addr, const char * node_name, csp_iface_t ** iface) {

	qnxbus_t * bus = calloc(1, sizeof(*bus));
	if (bus == NULL) {
		return CSP_ERR_NOMEM;
	}

	bus->path = strdup(path ? path : CSP_QNXBUS_DEFAULT_PATH);
	bus->attach.addr = addr;
	strncpy(bus->attach.name, node_name ? node_name : "node", sizeof(bus->attach.name) - 1);

	csp_qnxbus_info_t info;
	int ret = qnxbus_join(bus, &info);
	if (ret != EOK) {
		free(bus->path);
		free(bus);
		if (ret == EADDRINUSE) {
			return CSP_ERR_USED;
		}
		return (ret == EINVAL || ret == EADDRNOTAVAIL) ? CSP_ERR_INVAL : CSP_ERR_DRIVER;
	}

	bus->iface.name = "QNXBUS";
	bus->iface.addr = addr;
	bus->iface.netmask = info.netmask;
	bus->iface.driver_data = bus;
	bus->iface.nexthop = qnxbus_tx;
	bus->iface.is_default = 1;
	csp_iflist_add(&bus->iface);

	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	ret = pthread_create(&bus->rx_thread, &attr, qnxbus_rx, bus);
	pthread_attr_destroy(&attr);
	if (ret != 0) {
		csp_iflist_remove(&bus->iface);
		close(bus->fd);
		free(bus->path);
		free(bus);
		return CSP_ERR_NOMEM;
	}

	if (iface != NULL) {
		*iface = &bus->iface;
	}
	return CSP_ERR_NONE;
}

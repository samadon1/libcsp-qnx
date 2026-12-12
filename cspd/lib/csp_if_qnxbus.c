/*
 * libcsp interface that reaches the CSP bus through cspd, using QNX message
 * passing. See csp_if_qnxbus.h.
 */

#include <csp/interfaces/csp_if_qnxbus.h>

#include <csp/csp_id.h>
#include <csp/csp_iflist.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>

#define REJOIN_PERIOD_US 200000
#define TX_TIMEOUT_NS    1000000000ULL

typedef struct {
	csp_iface_t iface;
	csp_qnxbus_attach_t attach;
	char * path;
	char ifname[CSP_IFLIST_NAME_MAX + 1];
	pthread_t rx_thread;
	volatile int route_inline;

	/* The descriptor is replaced when cspd restarts. Senders hold the lock
	 * for reading around write(), so a frame can never go to a descriptor
	 * that was closed and has since become some other file. */
	pthread_rwlock_t fd_lock;
	int fd; /* -1 while cspd is away */
} qnxbus_t;

static size_t qnxbus_frame_max(void) {
	return CSP_BUFFER_SIZE + (size_t)csp_id_get_header_size();
}

/* Opens the bus, checks that cspd and this process agree on the frame
 * format, and claims the address. Returns the descriptor in *out, and 0 or
 * an errno value. */
static int qnxbus_join(qnxbus_t * bus, csp_qnxbus_info_t * info, int * out) {

	int fd = open(bus->path, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		return errno;
	}

	int ret = devctl(fd, DCMD_CSP_INFO, info, sizeof(*info), NULL);
	if (ret == EOK && (info->version != csp_conf.version || info->mtu > qnxbus_frame_max())) {
		ret = EPROTO;
	}
	if (ret == EOK) {
		ret = devctl(fd, DCMD_CSP_ATTACH, &bus->attach, sizeof(bus->attach), NULL);
	}
	if (ret != EOK) {
		close(fd);
		return ret;
	}

	*out = fd;
	return EOK;
}

static int qnxbus_tx(csp_iface_t * iface, uint16_t via, csp_packet_t * packet, int from_me) {

	(void)via;
	(void)from_me;
	qnxbus_t * bus = iface->driver_data;
	ssize_t sent = -1;

	csp_id_prepend(packet);

	pthread_rwlock_rdlock(&bus->fd_lock);
	if (bus->fd >= 0) {
		/* write() is a message to cspd. If cspd is stopped or stuck, give
		 * up after a while: the caller is often this node's own router. */
		uint64_t timeout = TX_TIMEOUT_NS;
		TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &timeout, NULL);
		sent = write(bus->fd, packet->frame_begin, packet->frame_length);
	}
	pthread_rwlock_unlock(&bus->fd_lock);

	if (sent != (ssize_t)packet->frame_length) {
		iface->tx_error++;
	}
	csp_buffer_free(packet);

	return CSP_ERR_NONE;
}

static void qnxbus_free_packet(void * packet) {
	csp_buffer_free(packet);
}

static void qnxbus_set_fd(qnxbus_t * bus, int fd) {
	pthread_rwlock_wrlock(&bus->fd_lock);
	int old = bus->fd;
	bus->fd = fd;
	pthread_rwlock_unlock(&bus->fd_lock);
	if (old >= 0) {
		close(old);
	}
}

/* The thread may only be cancelled (by csp_qnxbus_close) while it waits in
 * read() or sleeps. Everywhere else it holds locks inside libcsp. */
static void * qnxbus_rx(void * param) {

	qnxbus_t * bus = param;
	bool fresh = false; /* joined, nothing read yet */
	int unused;

	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &unused);

	while (1) {
		csp_packet_t * packet = csp_buffer_get(0);
		if (packet == NULL) {
			pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &unused);
			usleep(10000);
			pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &unused);
			continue;
		}

		int header_size = csp_id_setup_rx(packet);
		ssize_t len;
		int error;

		pthread_cleanup_push(qnxbus_free_packet, packet);
		pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &unused);
		len = read(bus->fd, packet->frame_begin, sizeof(packet->data) + (size_t)header_size);
		error = errno;
		pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &unused);
		pthread_cleanup_pop(0);

		if (len >= header_size) {
			fresh = false;
			packet->frame_length = (uint16_t)len;
			if (csp_id_strip(packet) != 0) {
				bus->iface.frame++;
				csp_buffer_free(packet);
				continue;
			}
			csp_qfifo_write(packet, &bus->iface, NULL);
			if (bus->route_inline) {
				/* Route it here and now, on this thread, at the priority
				 * this thread has. No hand-over to a router thread. */
				csp_route_work();
			}
			continue;
		}

		csp_buffer_free(packet);
		if (len >= 0) {
			bus->iface.frame++;
			continue;
		}
		if (error == EINTR) {
			continue;
		}
		bus->iface.rx_error++;
		if (error == EAGAIN || error == EBUSY || error == EMSGSIZE) {
			/* cspd is there and said no. Rejoining would not help. */
			pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &unused);
			usleep(10000);
			pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &unused);
			continue;
		}

		/* cspd is gone. Rejoin with the same address when it is back. Try
		 * at once the first time, unless the last join never got a frame
		 * through: then something is wrong and hurrying makes it worse. */
		qnxbus_set_fd(bus, -1);
		while (1) {
			csp_qnxbus_info_t info;
			int fd;
			if (fresh) {
				pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &unused);
				usleep(REJOIN_PERIOD_US);
				pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &unused);
			}
			fresh = true;
			if (qnxbus_join(bus, &info, &fd) == EOK) {
				bus->iface.netmask = info.netmask;
				qnxbus_set_fd(bus, fd);
				break;
			}
		}
	}

	return NULL;
}

int csp_qnxbus_open_and_add_interface(const char * path, uint16_t addr, const char * node_name, csp_iface_t ** iface) {

	static unsigned int instances;

	qnxbus_t * bus = calloc(1, sizeof(*bus));
	if (bus == NULL) {
		return CSP_ERR_NOMEM;
	}
	bus->path = strdup(path ? path : CSP_QNXBUS_DEFAULT_PATH);
	if (bus->path == NULL) {
		free(bus);
		return CSP_ERR_NOMEM;
	}
	bus->fd = -1;
	bus->attach.addr = addr;
	strncpy(bus->attach.name, node_name ? node_name : "node", sizeof(bus->attach.name) - 1);

	/* libcsp refuses, silently, a second interface with the same name. */
	if (instances == 0) {
		strcpy(bus->ifname, "QNXBUS");
	} else {
		snprintf(bus->ifname, sizeof(bus->ifname), "QBUS%u", instances % 1000);
	}
	if (csp_iflist_get_by_name(bus->ifname) != NULL) {
		free(bus->path);
		free(bus);
		return CSP_ERR_ALREADY;
	}

	csp_qnxbus_info_t info;
	int fd;
	int ret = qnxbus_join(bus, &info, &fd);
	if (ret != EOK) {
		free(bus->path);
		free(bus);
		if (ret == EADDRINUSE) {
			return CSP_ERR_USED;
		}
		return (ret == EINVAL || ret == EADDRNOTAVAIL || ret == EPROTO) ? CSP_ERR_INVAL : CSP_ERR_DRIVER;
	}
	bus->fd = fd;
	pthread_rwlock_init(&bus->fd_lock, NULL);

	bus->iface.name = bus->ifname;
	bus->iface.addr = addr;
	bus->iface.netmask = info.netmask;
	bus->iface.driver_data = bus;
	bus->iface.nexthop = qnxbus_tx;
	bus->iface.is_default = 1;
	csp_iflist_add(&bus->iface);

	if (pthread_create(&bus->rx_thread, NULL, qnxbus_rx, bus) != 0) {
		csp_iflist_remove(&bus->iface);
		close(bus->fd);
		pthread_rwlock_destroy(&bus->fd_lock);
		free(bus->path);
		free(bus);
		return CSP_ERR_NOMEM;
	}
	instances++;

	if (iface != NULL) {
		*iface = &bus->iface;
	}
	return CSP_ERR_NONE;
}

int csp_qnxbus_route_inline(csp_iface_t * iface, int enable) {

	if (iface == NULL || iface->nexthop != qnxbus_tx) {
		return CSP_ERR_INVAL;
	}
	((qnxbus_t *)iface->driver_data)->route_inline = enable;
	return CSP_ERR_NONE;
}

int csp_qnxbus_is_connected(csp_iface_t * iface) {

	if (iface == NULL || iface->nexthop != qnxbus_tx) {
		return 0;
	}
	qnxbus_t * bus = iface->driver_data;
	pthread_rwlock_rdlock(&bus->fd_lock);
	int connected = bus->fd >= 0;
	pthread_rwlock_unlock(&bus->fd_lock);
	return connected;
}

int csp_qnxbus_close(csp_iface_t * iface) {

	if (iface == NULL || iface->nexthop != qnxbus_tx) {
		return CSP_ERR_INVAL;
	}
	qnxbus_t * bus = iface->driver_data;

	pthread_cancel(bus->rx_thread);
	pthread_join(bus->rx_thread, NULL);
	csp_iflist_remove(&bus->iface);
	qnxbus_set_fd(bus, -1); /* cspd releases the address here */

	pthread_rwlock_destroy(&bus->fd_lock);
	free(bus->path);
	free(bus);
	return CSP_ERR_NONE;
}

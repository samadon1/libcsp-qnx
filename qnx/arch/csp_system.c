/*
 * System hooks for QNX 8.0.
 *
 * Replaces src/arch/posix/csp_system.c, which depends on Linux only
 * interfaces (sysinfo(), reboot(), linux/reboot.h).
 */

#include <csp/csp_hooks.h>

#include <stdint.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/sysmgr.h>

/*
 * On QNX the process manager reports the amount of free system RAM as the
 * size of the /proc directory, so a stat() is all that is needed.
 */
uint32_t csp_memfree_hook(void) {
	struct stat st;

	if (stat("/proc", &st) != 0) {
		return 0;
	}
	if ((uint64_t)st.st_size > UINT32_MAX) {
		return UINT32_MAX;
	}
	return (uint32_t)st.st_size;
}

unsigned int csp_ps_hook(csp_packet_t * packet) {
	(void)packet;
	return 0;
}

/* Needs the PROCMGR_AID_REBOOT ability (root by default). */
void csp_reboot_hook(void) {
	sync();
	sysmgr_reboot();
}

void csp_shutdown_hook(void) {
	sync();
	sysmgr_reboot();
}

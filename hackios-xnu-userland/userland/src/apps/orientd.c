/* orientd: publish SpringBoard's active interface orientation to the kernel performance overlay.
 *
 * The scanout keeps the panel's portrait geometry in every interface orientation, so the kernel
 * cannot infer this state from frame size or swap rectangles. SBGetInterfaceOrientation answers
 * the logical orientation, including forced landscape in games and orientation lock. The daemon
 * polls it only while kern.annibale.fb_overlay is enabled and refreshes the kernel value once a
 * second; the kernel treats a value older than three seconds as unavailable and uses its own
 * accelerometer fallback.
 */
#include <dlfcn.h>
#include <mach/mach.h>
#include <stdio.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

extern kern_return_t bootstrap_look_up2(mach_port_t bp, const char *service_name,
                                        mach_port_t *sp, int pids, unsigned long long flags);

static mach_port_t server_port = MACH_PORT_NULL;
static int (*query_orientation)(mach_port_t, int *);

static int
resolve_service(void)
{
	static const char *names[] = {
		"com.apple.springboard.services",
		"com.apple.springboardservices.services",
		"com.apple.SpringBoard.services",
	};
	static void *services;

	if (server_port != MACH_PORT_NULL && query_orientation != NULL) {
		return 0;
	}
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && server_port == MACH_PORT_NULL; i++) {
		(void)bootstrap_look_up2(bootstrap_port, names[i], &server_port, 0, 0);
	}
	if (server_port == MACH_PORT_NULL) {
		return -1;
	}
	if (services == NULL) {
		services = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices", RTLD_NOW);
	}
	if (services == NULL) {
		return -1;
	}
	if (query_orientation == NULL) {
		query_orientation = (int (*)(mach_port_t, int *))dlsym(services, "SBGetInterfaceOrientation");
	}
	return query_orientation != NULL ? 0 : -1;
}

static int
read_orientation(void)
{
	int orientation = -1;
	int ret;

	if (resolve_service() != 0) {
		return -1;
	}
	ret = query_orientation(server_port, &orientation);
	if (ret != 0 || orientation < 1 || orientation > 4) {
		mach_port_deallocate(mach_task_self(), server_port);
		server_port = MACH_PORT_NULL;
		return -1;
	}
	return orientation;
}

static uint64_t
monotonic_ms(void)
{
	struct timespec now;

	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
		return 0;
	}
	return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static int
overlay_enabled(void)
{
	int enabled = 0;
	size_t size = sizeof(enabled);

	return sysctlbyname("kern.annibale.fb_overlay", &enabled, &size, NULL, 0) == 0 && enabled != 0;
}

int
main(void)
{
	int published = -1;
	uint64_t published_at = 0;

	for (;;) {
		int enabled = overlay_enabled();

		if (enabled) {
			int orientation = read_orientation();
			uint64_t now = monotonic_ms();

			if (orientation > 0 &&
			    (orientation != published || published_at == 0 || now - published_at >= 1000)) {
				if (sysctlbyname("kern.annibale.fb_orientation", NULL, NULL,
				    &orientation, sizeof(orientation)) == 0) {
					published = orientation;
					published_at = now;
				}
			}
		} else {
			published = -1;
			published_at = 0;
		}
		usleep(enabled ? 250000 : 1000000);
	}
}

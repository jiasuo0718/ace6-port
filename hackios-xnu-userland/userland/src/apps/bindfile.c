/*
 * bindfile SRC TARGET: show one regular file over another for the life of the boot.
 *
 * Run from /etc/rc before launchd, as a child of init on the booted root. A bindfs mount
 * covers TARGET (a file on the read-only iOS volume) with SRC (a copy staged on the data
 * volume, or in this image); nothing on the system volume is written and the overlay
 * disappears on the next boot. Used to swap VirtualAudio's graph_configurations.plist:
 * its mic configurations carry a 'fiid' device property the port's dspg graphs do not
 * define, which makes route activation throw and fall back to the null output device.
 *
 * A missing SRC is not an error (the boot simply keeps the volume's own file).
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>

int
main(int argc, char **argv)
{
	struct stat st;

	if (argc != 3) {
		fprintf(stderr, "usage: bindfile SRC TARGET\n");
		return 2;
	}
	if (stat(argv[1], &st) != 0) {
		printf("bindfile: %s not staged (%s), keeping the volume's file\n", argv[1], strerror(errno));
		return 0;
	}
	if (!S_ISREG(st.st_mode)) {
		printf("bindfile: %s is not a regular file\n", argv[1]);
		return 1;
	}
	if (stat(argv[2], &st) != 0) {
		printf("bindfile: target %s: %s\n", argv[2], strerror(errno));
		return 1;
	}
	if (mount("bindfs", argv[2], MNT_RDONLY, (void *)argv[1]) != 0) {
		printf("bindfile: bindfs %s on %s: %s\n", argv[1], argv[2], strerror(errno));
		return 1;
	}
	printf("bindfile: %s on %s\n", argv[1], argv[2]);
	return 0;
}
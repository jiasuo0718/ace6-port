/*
 * annibale-logd: a small root HTTP server for the on-phone Ace6 log viewer.
 *
 * Listens on 127.0.0.1:47321 and serves the kernel/loader log that the app's "本次日志" tab
 * shows. The kernel exposes the snapshot as kern.annibale.log (bsd/dev/annibale/
 * annibale_threads.c); reading the old "fastboot oem log" path is not touched.
 *
 * Every 30 seconds, if the log changed, the daemon saves its last 512 KB to
 * /private/var/annibale/lastboot.log. On the next boot it renames that to prevboot.log before
 * starting, so after a hang or a watchdog reset "上次重启" still has the end of the previous
 * boot's log instead of it disappearing with RAM.
 *
 * GET /log      current kernel log (text/plain)
 * GET /prevlog  previous boot's saved tail (text/plain), 404 if none
 * GET /status   one-line status
 *
 * Started from /annibale/etc/rc.jobs as root, next to annsh.
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define LOGD_PORT        47321
#define LOG_DIR          "/private/var/annibale"
#define LAST_LOG         LOG_DIR "/lastboot.log"
#define PREV_LOG         LOG_DIR "/prevboot.log"
#define BOOT_COUNT_FILE  LOG_DIR "/boot-count"
#define PANIC_LOG        "/private/var/db/panic.log"
#define SAVE_INTERVAL    30
#define DIAG_INTERVAL    30
#define KEEP_BYTES       (512 * 1024)
#define DIAG_MAX_BYTES   (4 * 1024 * 1024 - 8192)
#define DIAG_CRASH_FILES 3
#define DIAG_CRASH_EACH  (128 * 1024)
#define DIAG_PANIC_MAX   (512 * 1024)
#define APP_IPA          "/annibale/share/Ace6Logs.ipa"
#define STAGE_DIR        "/private/var/tmp/ipa"
#define STAGE_IPA        STAGE_DIR "/Ace6Logs.ipa"
#define APP_MARKER       LOG_DIR "/ace6logs-installed"

static uint64_t saved_hash;
static size_t saved_len;
static int saved_initialized;
static time_t staged_at;
static uint64_t diag_hash;
static size_t diag_len;
static int diag_initialized;
static int diag_ok;
static int diag_fail_reported;
static size_t diag_saved_bytes;
static time_t last_diag_save;
static unsigned boot_count;
static size_t prev_panic_bytes;
static int collected_crash_files;

static void
say(const char *fmt, ...)
{
	char text[240];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	if (n <= 0) {
		return;
	}
	if ((size_t)n >= sizeof(text)) {
		n = (int)sizeof(text) - 1;
	}
	(void)sysctlbyname("kern.annibale.say", NULL, NULL, text, (size_t)n + 1);
}

static int
sysctl_get(const char *name, char **out, size_t *outlen)
{
	size_t size = 0;
	char *buf;
	int error;

	*out = NULL;
	*outlen = 0;
	if (sysctlbyname(name, NULL, &size, NULL, 0) != 0) {
		return -1;
	}
	if (size == 0) {
		buf = calloc(1, 1);
		if (buf == NULL) {
			return -1;
		}
		*out = buf;
		return 0;
	}
	buf = malloc(size + 1);
	if (buf == NULL) {
		return -1;
	}
	error = sysctlbyname(name, buf, &size, NULL, 0);
	if (error != 0) {
		free(buf);
		return -1;
	}
	buf[size] = '\0';
	*out = buf;
	*outlen = size;
	return 0;
}

static int
write_all(int fd, const void *data, size_t length)
{
	const char *p = data;

	while (length > 0) {
		ssize_t n = write(fd, p, length);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		p += n;
		length -= (size_t)n;
	}
	return 0;
}

static int
send_all(int fd, const void *data, size_t length)
{
	const char *p = data;

	while (length > 0) {
		ssize_t n = send(fd, p, length, 0);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		p += n;
		length -= (size_t)n;
	}
	return 0;
}

static void
send_response(int fd, int status, const char *reason, const char *type, const char *body, size_t length)
{
	char header[512];
	int n = snprintf(header, sizeof(header),
	    "HTTP/1.1 %d %s\r\n"
	    "Content-Type: %s\r\n"
	    "Content-Length: %zu\r\n"
	    "Cache-Control: no-store\r\n"
	    "Connection: close\r\n"
	    "\r\n",
	    status, reason, type, length);
	if (n <= 0 || (size_t)n >= sizeof(header)) {
		return;
	}
	if (send_all(fd, header, (size_t)n) == 0 && length > 0) {
		(void)send_all(fd, body, length);
	}
}

static void
send_text(int fd, int status, const char *reason, const char *text)
{
	send_response(fd, status, reason, "text/plain; charset=utf-8", text, strlen(text));
}

static int
read_file(const char *path, char **out, size_t *outlen)
{
	int fd = open(path, O_RDONLY);
	struct stat st;
	char *buf;
	size_t got = 0;

	*out = NULL;
	*outlen = 0;
	if (fd < 0) {
		return -1;
	}
	if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > 2 * 1024 * 1024) {
		close(fd);
		return -1;
	}
	buf = malloc((size_t)st.st_size + 1);
	if (buf == NULL) {
		close(fd);
		return -1;
	}
	while (got < (size_t)st.st_size) {
		ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			free(buf);
			close(fd);
			return -1;
		}
		if (n == 0) {
			break;
		}
		got += (size_t)n;
	}
	close(fd);
	buf[got] = '\0';
	*out = buf;
	*outlen = got;
	return 0;
}

static uint64_t
fnv1a(const void *data, size_t length)
{
	const uint8_t *p = data;
	uint64_t hash = 1469598103934665603ULL;

	while (length-- > 0) {
		hash ^= *p++;
		hash *= 1099511628211ULL;
	}
	return hash;
}

/* Save the tail of the current kernel log once it has changed, atomically. */
static void
save_lastboot(void)
{
	char *log = NULL;
	size_t len = 0;
	uint64_t hash;
	const char *tail;
	size_t tail_len;
	char tmp[] = LAST_LOG ".tmp";
	int fd;

	if (sysctl_get("kern.annibale.log", &log, &len) != 0) {
		return;
	}
	tail = log;
	tail_len = len;
	if (tail_len > KEEP_BYTES) {
		tail += tail_len - KEEP_BYTES;
		tail_len = KEEP_BYTES;
	}
	hash = fnv1a(tail, tail_len);
	if (saved_initialized && hash == saved_hash && tail_len == saved_len) {
		free(log);
		return;
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		int ok = write_all(fd, tail, tail_len) == 0;
		if (ok) {
			(void)fsync(fd);
		}
		close(fd);
		if (ok && rename(tmp, LAST_LOG) == 0) {
			saved_hash = hash;
			saved_len = tail_len;
			saved_initialized = 1;
		} else {
			(void)unlink(tmp);
		}
	}
	free(log);
}

struct textbuf {
	char *data;
	size_t len;
	size_t cap;
	int overflow;
};

static int
tb_reserve(struct textbuf *tb, size_t extra)
{
	size_t need, cap;
	char *p;

	if (extra > SIZE_MAX - tb->len) {
		tb->overflow = 1;
		return -1;
	}
	need = tb->len + extra + 1;
	if (need > DIAG_MAX_BYTES) {
		tb->overflow = 1;
		return -1;
	}
	if (need <= tb->cap) {
		return 0;
	}
	cap = tb->cap ? tb->cap : 65536;
	while (cap < need && cap < DIAG_MAX_BYTES) {
		cap *= 2;
	}
	if (cap > DIAG_MAX_BYTES) {
		cap = DIAG_MAX_BYTES;
	}
	p = realloc(tb->data, cap);
	if (p == NULL) {
		return -1;
	}
	tb->data = p;
	tb->cap = cap;
	return 0;
}

static void
tb_appendn(struct textbuf *tb, const char *s, size_t n)
{
	if (tb->overflow || n == 0) {
		return;
	}
	if (n > DIAG_MAX_BYTES - tb->len) {
		n = DIAG_MAX_BYTES - tb->len;
		tb->overflow = 1;
	}
	if (tb_reserve(tb, n) != 0) {
		return;
	}
	memcpy(tb->data + tb->len, s, n);
	tb->len += n;
	tb->data[tb->len] = '\0';
}

static void
tb_appendf(struct textbuf *tb, const char *fmt, ...)
{
	char tmp[512];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n <= 0) {
		return;
	}
	if ((size_t)n >= sizeof(tmp)) {
		n = (int)sizeof(tmp) - 1;
	}
	tb_appendn(tb, tmp, (size_t)n);
}

static void
tb_append_file(struct textbuf *tb, const char *path, size_t max_bytes)
{
	int fd = open(path, O_RDONLY);
	struct stat st;
	char buf[16384];
	size_t got = 0;
	ssize_t n;

	if (fd < 0) {
		tb_appendf(tb, "(could not open %s: %s)\n", path, strerror(errno));
		return;
	}
	if (fstat(fd, &st) != 0) {
		close(fd);
		tb_appendf(tb, "(could not stat %s: %s)\n", path, strerror(errno));
		return;
	}
	while (got < max_bytes) {
		size_t want = sizeof(buf);
		if (want > max_bytes - got) {
			want = max_bytes - got;
		}
		n = read(fd, buf, want);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			tb_appendf(tb, "(read error on %s: %s)\n", path, strerror(errno));
			break;
		}
		if (n == 0) {
			break;
		}
		tb_appendn(tb, buf, (size_t)n);
		got += (size_t)n;
	}
	close(fd);
	if (st.st_size > 0 && (off_t)got < st.st_size) {
		tb_appendf(tb, "\n... [truncated, file is %lld bytes]\n", (long long)st.st_size);
	}
}

static int
file_size(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0 || st.st_size < 0) {
		return 0;
	}
	return st.st_size > 0x7fffffff ? 0x7fffffff : (int)st.st_size;
}

static int
has_crash_suffix(const char *name)
{
	size_t n = strlen(name);

	return (n > 4 && strcmp(name + n - 4, ".ips") == 0) ||
	       (n > 6 && strcmp(name + n - 6, ".crash") == 0);
}

struct crash_file {
	char path[512];
	char name[128];
	time_t stamp;
	time_t mtime;
	off_t size;
};

/* Pull YYYY-MM-DD-HHMMSS (or separated time fields) out of iOS crash file names. */
static time_t
crash_name_time(const char *name)
{
	const char *p = name;

	while (p[0] != '\0' && p[1] != '\0' && p[2] != '\0' && p[3] != '\0' && p[4] != '\0') {
		if (isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
		    isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) && p[4] == '-' &&
		    isdigit((unsigned char)p[5]) && isdigit((unsigned char)p[6]) && p[7] == '-' &&
		    isdigit((unsigned char)p[8]) && isdigit((unsigned char)p[9])) {
			int year = (p[0] - '0') * 1000 + (p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0');
			int mon = (p[5] - '0') * 10 + (p[6] - '0');
			int mday = (p[8] - '0') * 10 + (p[9] - '0');
			int vals[3] = { -1, -1, -1 };
			int got = 0;
			const char *q = p + 10;
			while (*q != '\0' && !isdigit((unsigned char)*q)) {
				q++;
			}
			if (year >= 2000 && year < 2100 && mon >= 1 && mon <= 12 &&
			    mday >= 1 && mday <= 31) {
				/* A single 6-digit HHMMSS run or up to three 2-digit runs. */
				const char *run = q;
				while (isdigit((unsigned char)*run)) {
					run++;
				}
				if (run - q >= 6) {
					vals[0] = (q[0] - '0') * 10 + (q[1] - '0');
					vals[1] = (q[2] - '0') * 10 + (q[3] - '0');
					vals[2] = (q[4] - '0') * 10 + (q[5] - '0');
				} else {
					while (got < 3 && *q != '\0') {
						if (isdigit((unsigned char)q[0]) && isdigit((unsigned char)q[1])) {
							vals[got++] = (q[0] - '0') * 10 + (q[1] - '0');
							q += 2;
							while (*q != '\0' && !isdigit((unsigned char)*q)) {
								q++;
							}
						} else {
							break;
						}
					}
				}
				if (vals[0] >= 0 && vals[0] < 24 && vals[1] >= 0 && vals[1] < 60 &&
				    vals[2] >= 0 && vals[2] < 60) {
					struct tm tm;
					memset(&tm, 0, sizeof(tm));
					tm.tm_year = year - 1900;
					tm.tm_mon = mon - 1;
					tm.tm_mday = mday;
					tm.tm_hour = vals[0];
					tm.tm_min = vals[1];
					tm.tm_sec = vals[2];
					tm.tm_isdst = -1;
					time_t t = mktime(&tm);
					if (t != (time_t)-1) {
						return t;
					}
				}
			}
		}
		p++;
	}
	return 0;
}

static int
crash_compare(const void *a, const void *b)
{
	const struct crash_file *ca = a, *cb = b;

	if (ca->stamp != 0 && cb->stamp != 0 && ca->stamp != cb->stamp) {
		return ca->stamp < cb->stamp ? 1 : -1;
	}
	if ((ca->stamp != 0) != (cb->stamp != 0)) {
		return ca->stamp != 0 ? -1 : 1;
	}
	if (ca->mtime < cb->mtime) {
		return 1;
	}
	if (ca->mtime > cb->mtime) {
		return -1;
	}
	return strcmp(ca->name, cb->name);
}

static int
collect_crashes(struct crash_file *out, int cap)
{
	static const char *const dirs[] = {
		"/private/var/mobile/Library/Logs/CrashReporter",
		"/Library/Logs/CrashReporter",
		"/private/var/logs/CrashReporter",
	};
	int count = 0;

	for (size_t d = 0; d < sizeof(dirs) / sizeof(dirs[0]); d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *de;

		if (dir == NULL) {
			continue;
		}
		while ((de = readdir(dir)) != NULL && count < cap) {
			struct stat st;
			struct crash_file *cf;

			if (de->d_name[0] == '.' || !has_crash_suffix(de->d_name)) {
				continue;
			}
			cf = &out[count];
			if (snprintf(cf->path, sizeof(cf->path), "%s/%s", dirs[d], de->d_name) >=
			    (int)sizeof(cf->path)) {
				continue;
			}
			if (stat(cf->path, &st) != 0 || !S_ISREG(st.st_mode)) {
				continue;
			}
			strlcpy(cf->name, de->d_name, sizeof(cf->name));
			cf->stamp = crash_name_time(cf->name);
			cf->mtime = st.st_mtime;
			cf->size = st.st_size;
			count++;
		}
		closedir(dir);
	}
	if (count > 1) {
		qsort(out, (size_t)count, sizeof(out[0]), crash_compare);
	}
	return count;
}

static unsigned
read_boot_count(void)
{
	char buf[32];
	int fd = open(BOOT_COUNT_FILE, O_RDONLY);
	ssize_t n;
	unsigned value = 0;

	if (fd < 0) {
		return 0;
	}
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) {
		return 0;
	}
	buf[n] = '\0';
	value = (unsigned)strtoul(buf, NULL, 10);
	return value;
}

static void
bump_boot_count(void)
{
	char buf[32];
	char tmp[] = BOOT_COUNT_FILE ".tmp";
	int fd;
	int n;

	boot_count = read_boot_count() + 1;
	n = snprintf(buf, sizeof(buf), "%u\n", boot_count);
	if (n <= 0 || (size_t)n >= sizeof(buf)) {
		return;
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		int ok = write_all(fd, buf, (size_t)n) == 0;
		if (ok) {
			(void)fsync(fd);
		}
		close(fd);
		if (ok) {
			(void)rename(tmp, BOOT_COUNT_FILE);
		} else {
			(void)unlink(tmp);
		}
	}
}

/*
 * Build one diagnostic text bundle: kernel log, previous panic log, and the newest userspace
 * crash reports. It is persisted in darwin_nvram through kern.annibale.diag_log so the Android
 * export script can pull it after switching slots, without iOS or a network being available.
 */
static void
save_diag(void)
{
	struct textbuf tb;
	struct crash_file crashes[64];
	char *klog = NULL;
	size_t klog_len = 0;
	char stamp[64] = "unknown";
	struct tm tmv;
	struct utsname un;
	struct timespec mono;
	time_t now;
	int ncrash;
	uint64_t hash;
	int error;

	memset(&tb, 0, sizeof(tb));
	last_diag_save = time(NULL);
	if (sysctl_get("kern.annibale.log", &klog, &klog_len) != 0) {
		return;
	}
	now = time(NULL);
	memset(&tmv, 0, sizeof(tmv));
	if (localtime_r(&now, &tmv) != NULL) {
		(void)strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S %z", &tmv);
	}
	memset(&un, 0, sizeof(un));
	(void)uname(&un);
	memset(&mono, 0, sizeof(mono));
	(void)clock_gettime(CLOCK_MONOTONIC, &mono);
	ncrash = collect_crashes(crashes, (int)(sizeof(crashes) / sizeof(crashes[0])));
	collected_crash_files = ncrash;
	prev_panic_bytes = (size_t)file_size(PANIC_LOG);

	tb_appendf(&tb,
	    "ACE6 DIAGNOSTIC BUNDLE v1\n"
	    "saved_unix: %lld\n"
	    "saved_local: %s\n"
	    "boot_count: %u\n"
	    "uptime_sec: %lld\n"
	    "kernel: %s %s %s\n"
	    "log_bytes: %zu\n"
	    "crash_files: %d\n"
	    "previous_panic_bytes: %zu\n",
	    (long long)now, stamp, boot_count, (long long)mono.tv_sec,
	    un.sysname, un.release, un.machine, klog_len, ncrash, prev_panic_bytes);
	tb_appendf(&tb, "\n--- KERNEL LOG ---\n");
	tb_appendn(&tb, klog, klog_len);
	if (klog_len == 0 || klog[klog_len - 1] != '\n') {
		tb_appendn(&tb, "\n", 1);
	}
	free(klog);

	tb_appendf(&tb, "\n--- PREVIOUS PANIC LOG ---\n");
	if (access(PANIC_LOG, R_OK) == 0) {
		tb_append_file(&tb, PANIC_LOG, DIAG_PANIC_MAX);
	} else {
		tb_appendf(&tb, "(none)\n");
	}
	tb_appendf(&tb, "\n--- CRASH REPORTER ---\n");
	if (ncrash <= 0) {
		tb_appendf(&tb, "(no .ips/.crash files found)\n");
	} else {
		int listed = ncrash < 12 ? ncrash : 12;
		for (int i = 0; i < listed; i++) {
			tb_appendf(&tb, "- %s (%lld bytes, mtime %lld)\n",
			    crashes[i].path, (long long)crashes[i].size, (long long)crashes[i].mtime);
		}
		for (int i = 0; i < ncrash && i < DIAG_CRASH_FILES; i++) {
			tb_appendf(&tb, "\n### %s ###\n", crashes[i].path);
			tb_append_file(&tb, crashes[i].path, DIAG_CRASH_EACH);
		}
	}
	if (tb.overflow) {
		const char note[] = "\n... [diagnostic bundle truncated to fit the nvram slot]\n";
		if (tb.len + sizeof(note) - 1 < DIAG_MAX_BYTES) {
			memcpy(tb.data + tb.len, note, sizeof(note) - 1);
			tb.len += sizeof(note) - 1;
			tb.data[tb.len] = '\0';
		}
	}
	if (tb.data == NULL || tb.len == 0) {
		free(tb.data);
		return;
	}
	hash = fnv1a(tb.data, tb.len);
	if (diag_initialized && hash == diag_hash && tb.len == diag_len) {
		free(tb.data);
		return;
	}
	error = sysctlbyname("kern.annibale.diag_log", NULL, NULL, tb.data, tb.len);
	if (error == 0) {
		diag_hash = hash;
		diag_len = tb.len;
		diag_initialized = 1;
		diag_ok = 1;
		diag_saved_bytes = tb.len;
		diag_fail_reported = 0;
	} else {
		diag_ok = 0;
		if (!diag_fail_reported) {
			diag_fail_reported = 1;
			say("annibale-logd: diag persist failed: %s", strerror(errno));
		}
	}
	free(tb.data);
}

/*
 * Is Ace6Logs.app already in the user app container directory? If so, mark the one-shot
 * auto-install done and remove the staged IPA so the TrollStore watcher does not reinstall it.
 */
static int
app_installed(void)
{
	DIR *dir = opendir("/private/var/containers/Bundle/Application");
	struct dirent *de;
	int found = 0;

	if (dir == NULL) {
		return 0;
	}
	while ((de = readdir(dir)) != NULL) {
		char path[512];
		struct stat st;

		if (de->d_name[0] == '.') {
			continue;
		}
		if (snprintf(path, sizeof(path), "/private/var/containers/Bundle/Application/%s/Ace6Logs.app",
		    de->d_name) >= (int)sizeof(path)) {
			continue;
		}
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			found = 1;
			break;
		}
	}
	closedir(dir);
	if (found) {
		int fd = open(APP_MARKER, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			close(fd);
		}
		(void)unlink(STAGE_IPA);
		staged_at = 0;
	}
	return found;
}

/* Copy the bundled IPA into trollstorehelper watch's directory once per fresh data volume. */
static void
stage_app_once(void)
{
	struct stat st;
	char tmp[] = STAGE_IPA ".tmp";

	if (access(APP_MARKER, F_OK) == 0 || app_installed()) {
		return;
	}
	if (stat(STAGE_IPA, &st) == 0 && st.st_size > 0) {
		if (staged_at == 0) {
			staged_at = time(NULL);
		}
		return;
	}
	if (stat(APP_IPA, &st) != 0 || st.st_size <= 0) {
		return;
	}
	(void)mkdir(STAGE_DIR, 0755);
	int in = open(APP_IPA, O_RDONLY);
	if (in < 0) {
		return;
	}
	int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (out < 0) {
		close(in);
		return;
	}
	int ok = 1;
	for (;;) {
		char buf[65536];
		ssize_t n = read(in, buf, sizeof(buf));
		if (n == 0) {
			break;
		}
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			ok = 0;
			break;
		}
		if (write_all(out, buf, (size_t)n) != 0) {
			ok = 0;
			break;
		}
	}
	if (ok) {
		(void)fsync(out);
	}
	close(in);
	close(out);
	if (ok && rename(tmp, STAGE_IPA) == 0) {
		staged_at = time(NULL);
		say("annibale-logd: staged %s for TrollStore install", STAGE_IPA);
	} else {
		(void)unlink(tmp);
	}
}

static void
prepare_storage(void)
{
	struct stat st;

	(void)mkdir(LOG_DIR, 0755);
	(void)mkdir("/private/var/tmp", 0755);
	(void)mkdir(STAGE_DIR, 0755);
	if (stat(LAST_LOG, &st) == 0 && st.st_size > 0) {
		(void)rename(LAST_LOG, PREV_LOG);
	}
}

static void
handle_request(int fd, const char *method, const char *path)
{
	char *log = NULL;
	size_t len = 0;

	if (strcmp(method, "GET") != 0) {
		send_text(fd, 405, "Method Not Allowed", "only GET is supported\n");
		return;
	}
	if (strcmp(path, "/log") == 0) {
		if (sysctl_get("kern.annibale.log", &log, &len) != 0) {
			send_text(fd, 503, "Service Unavailable",
			    "当前内核没有 kern.annibale.log 接口。\n请刷入带本机日志接口的 v14 镜像。\n");
			return;
		}
		send_response(fd, 200, "OK", "text/plain; charset=utf-8", log, len);
		free(log);
		return;
	}
	if (strcmp(path, "/prevlog") == 0) {
		if (read_file(PREV_LOG, &log, &len) != 0) {
			send_text(fd, 404, "Not Found", "还没有上次开机保存下来的日志。\n");
			return;
		}
		send_response(fd, 200, "OK", "text/plain; charset=utf-8", log, len);
		free(log);
		return;
	}
	if (strcmp(path, "/diag") == 0) {
		if (last_diag_save == 0 || time(NULL) - last_diag_save >= 5) {
			save_diag();
		}
		if (sysctl_get("kern.annibale.diag_log", &log, &len) != 0 || len == 0) {
			send_text(fd, 404, "Not Found", "还没有持久化的诊断包。\n");
			return;
		}
		send_response(fd, 200, "OK", "text/plain; charset=utf-8", log, len);
		free(log);
		return;
	}
	if (strcmp(path, "/panic") == 0) {
		if (read_file(PANIC_LOG, &log, &len) != 0 || len == 0) {
			send_text(fd, 404, "Not Found", "没有上次开机的 panic 日志。\n");
			return;
		}
		send_response(fd, 200, "OK", "text/plain; charset=utf-8", log, len);
		free(log);
		return;
	}
	if (strcmp(path, "/status") == 0) {
		struct stat st;
		char body[512];
		int prev = 0;
		int n;

		if (stat(PREV_LOG, &st) == 0 && st.st_size > 0) {
			prev = (int)(st.st_size > 0x7fffffff ? 0x7fffffff : st.st_size);
		}
		if (sysctl_get("kern.annibale.log", &log, &len) != 0) {
			n = snprintf(body, sizeof(body),
			    "{\"ok\":false,\"kernel_log\":false,\"prev_bytes\":%d,\"diag_ok\":%s,"
			    "\"diag_bytes\":%zu,\"boot_count\":%u,\"crash_files\":%d,\"panic_bytes\":%zu}\n",
			    prev, diag_ok ? "true" : "false", diag_saved_bytes, boot_count,
			    collected_crash_files, prev_panic_bytes);
		} else {
			n = snprintf(body, sizeof(body),
			    "{\"ok\":true,\"kernel_log\":true,\"log_bytes\":%zu,\"prev_bytes\":%d,"
			    "\"diag_ok\":%s,\"diag_bytes\":%zu,\"boot_count\":%u,\"crash_files\":%d,"
			    "\"panic_bytes\":%zu}\n",
			    len, prev, diag_ok ? "true" : "false", diag_saved_bytes, boot_count,
			    collected_crash_files, prev_panic_bytes);
		}
		free(log);
		if (n > 0 && (size_t)n < sizeof(body)) {
			send_response(fd, 200, "OK", "application/json; charset=utf-8", body, (size_t)n);
		}
		return;
	}
	send_text(fd, 404, "Not Found", "Ace6 logd: GET /log, /prevlog, /diag, /panic or /status\n");
}

static void
handle_connection(int fd)
{
	char buf[2048];
	size_t used = 0;
	struct timeval tv = { 2, 0 };

	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	for (;;) {
		ssize_t n;
		char *line_end;

		if (used >= sizeof(buf) - 1) {
			break;
		}
		n = recv(fd, buf + used, sizeof(buf) - 1 - used, 0);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return;
		}
		if (n == 0) {
			break;
		}
		used += (size_t)n;
		buf[used] = '\0';
		line_end = strstr(buf, "\r\n\r\n");
		if (line_end == NULL) {
			line_end = strstr(buf, "\n\n");
		}
		if (line_end != NULL) {
			break;
		}
	}
	buf[used] = '\0';
	if (used == 0) {
		return;
	}
	if (strncmp(buf, "GET ", 4) == 0) {
		char path[256];
		const char *start = buf + 4;
		size_t i = 0;

		while (start[i] != '\0' && start[i] != ' ' && start[i] != '\r' && start[i] != '\n' && i < sizeof(path) - 1) {
			path[i] = start[i];
			i++;
		}
		path[i] = '\0';
		{
			char *q = strchr(path, '?');
			if (q != NULL) {
				*q = '\0';
			}
		}
		handle_request(fd, "GET", path);
	} else {
		char method[16];
		size_t i = 0;

		while (buf[i] != '\0' && buf[i] != ' ' && i < sizeof(method) - 1) {
			method[i] = buf[i];
			i++;
		}
		method[i] = '\0';
		handle_request(fd, method, "/");
	}
}

int
main(void)
{
	int server;
	struct sockaddr_in addr;
	int one = 1;
	time_t last_save, last_diag;

	signal(SIGPIPE, SIG_IGN);
	prepare_storage();
	bump_boot_count();
	stage_app_once();
	server = socket(AF_INET, SOCK_STREAM, 0);
	if (server < 0) {
		say("annibale-logd: socket: %s", strerror(errno));
		return 1;
	}
	(void)setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(LOGD_PORT);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(server, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(server, 16) != 0) {
		say("annibale-logd: bind/listen on 127.0.0.1:%d: %s", LOGD_PORT, strerror(errno));
		close(server);
		return 1;
	}
	say("annibale-logd: listening on 127.0.0.1:%d", LOGD_PORT);
	last_save = time(NULL) - SAVE_INTERVAL + 5;
	last_diag = time(NULL);
	save_diag();
	for (;;) {
		fd_set fds;
		struct timeval tv = { 1, 0 };
		int ready;
		time_t now;

		FD_ZERO(&fds);
		FD_SET(server, &fds);
		ready = select(server + 1, &fds, NULL, NULL, &tv);
		if (ready > 0 && FD_ISSET(server, &fds)) {
			int client = accept(server, NULL, NULL);
			if (client >= 0) {
				handle_connection(client);
				close(client);
			}
		}
		now = time(NULL);
		if (now - last_save >= SAVE_INTERVAL) {
			save_lastboot();
			last_save = now;
		}
		if (now - last_diag >= DIAG_INTERVAL) {
			save_diag();
			last_diag = now;
		}
		if (staged_at != 0 && now - staged_at >= 5) {
			/* The watcher removes the IPA once it has installed it; poll for the result. */
			if (app_installed() || access(STAGE_IPA, F_OK) != 0) {
				if (!app_installed()) {
					int fd = open(APP_MARKER, O_WRONLY | O_CREAT | O_TRUNC, 0644);
					if (fd >= 0) {
						close(fd);
					}
				}
				staged_at = 0;
			}
		}
	}
	return 0;
}

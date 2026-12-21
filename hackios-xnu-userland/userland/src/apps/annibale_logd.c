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
#include <time.h>
#include <unistd.h>

#define LOGD_PORT        47321
#define LOG_DIR          "/private/var/annibale"
#define LAST_LOG         LOG_DIR "/lastboot.log"
#define PREV_LOG         LOG_DIR "/prevboot.log"
#define SAVE_INTERVAL    30
#define KEEP_BYTES       (512 * 1024)
#define APP_IPA          "/annibale/share/Ace6Logs.ipa"
#define STAGE_DIR        "/private/var/tmp/ipa"
#define STAGE_IPA        STAGE_DIR "/Ace6Logs.ipa"
#define APP_MARKER       LOG_DIR "/ace6logs-installed"

static uint64_t saved_hash;
static size_t saved_len;
static int saved_initialized;
static time_t staged_at;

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
	if (strcmp(path, "/status") == 0) {
		struct stat st;
		char body[256];
		int prev = 0;
		int n;

		if (stat(PREV_LOG, &st) == 0 && st.st_size > 0) {
			prev = (int)(st.st_size > 0x7fffffff ? 0x7fffffff : st.st_size);
		}
		if (sysctl_get("kern.annibale.log", &log, &len) != 0) {
			n = snprintf(body, sizeof(body), "{\"ok\":false,\"kernel_log\":false,\"prev_bytes\":%d}\n", prev);
		} else {
			n = snprintf(body, sizeof(body), "{\"ok\":true,\"kernel_log\":true,\"log_bytes\":%zu,\"prev_bytes\":%d}\n",
			    len, prev);
		}
		free(log);
		if (n > 0 && (size_t)n < sizeof(body)) {
			send_response(fd, 200, "OK", "application/json; charset=utf-8", body, (size_t)n);
		}
		return;
	}
	send_text(fd, 404, "Not Found", "Ace6 logd: GET /log, /prevlog or /status\n");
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
	time_t last_save;

	signal(SIGPIPE, SIG_IGN);
	prepare_storage();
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

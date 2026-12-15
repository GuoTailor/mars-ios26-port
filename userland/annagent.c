/*
 * annagent: the in-guest half of the host control channel.
 *
 * Launched by launchd as root.  Polls kern.annibale.cmd (filled by the
 * loader's "oem sh TEXT" command through loader_live.cmd), runs the command
 * and writes the output back as framed lines through kern.annibale.agent
 * ("AGENT <seq> O <line>", then "AGENT <seq> E <status>"), which ends up in
 * the kernel log ring the host reads with "oem log".
 *
 * The system root carries no shell, so this is a small command interpreter:
 * builtins for the things needed to look at and drive the system (ls, cat,
 * echo, id, uname, stat, sysctl, hexdump, help) and "exec PATH ARGS..." for
 * any binary that is on the root.  If /bin/sh is ever present, "sh TEXT"
 * runs it.
 */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/utsname.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <poll.h>
#include <stdarg.h>

static uint64_t g_seq;
static unsigned long g_sent;

static void
send_line(const char *tag, const char *text)
{
	char buf[240];

	snprintf(buf, sizeof(buf), "%llu %s %s", (unsigned long long)g_seq, tag, text);
	sysctlbyname("kern.annibale.agent", NULL, NULL, buf, strlen(buf));
}

static void
send_str(const char *tag, const char *text)
{
	send_line(tag, text);
}

/* Stream bytes as "O" lines, chunking long lines at 160 bytes. */
struct outbuf {
	char line[161];
	size_t used;
};

static void
out_flush(struct outbuf *o)
{
	o->line[o->used] = '\0';
	if (o->used != 0) {
		send_line("O", o->line);
		g_sent += o->used;
	}
	o->used = 0;
}

static void
out_bytes(struct outbuf *o, const char *data, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)data[i];
		if (c == '\r') {
			continue;
		}
		if (c == '\n') {
			out_flush(o);
			continue;
		}
		if (c < 0x20 && c != '\t') {
			c = '.';
		}
		o->line[o->used++] = (char)c;
		if (o->used == sizeof(o->line) - 1) {
			out_flush(o);
		}
	}
}

static void
out_string(struct outbuf *o, const char *s)
{
	out_bytes(o, s, strlen(s));
	out_bytes(o, "\n", 1);
}

/* Touch events for the phone's virtual touch screen: records written to /dev/annibale-touch
 * (bsd/sys/annibale_input.h) are read by libannibale-touch.dylib inside backboardd and become
 * digitizer HID events.  Coordinates are given in display points, 1125 x 2436 logical pixels. */
#define TOUCH_DEVICE "/dev/annibale-touch"
#define TOUCH_DOWN 1
#define TOUCH_MOVE 2
#define TOUCH_UP 3
#define BUTTON_DOWN 4
#define BUTTON_UP 5
#define DISPLAY_W 1125
#define DISPLAY_H 2436

struct agent_touch {
	uint64_t time;
	uint32_t type, finger, x, y;
};

static uint32_t
touch_norm(const char *text, uint32_t extent, int *ok)
{
	char *end = NULL;
	long v = strtol(text, &end, 10);

	if (end == text || *end != '\0' || v < 0) {
		*ok = 0;
		return 0;
	}
	if ((unsigned long)v > extent) {
		v = extent;
	}
	return (uint32_t)((unsigned long)v * 65535UL / extent);
}

static int
touch_emit(int fd, uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	struct agent_touch t;

	memset(&t, 0, sizeof(t));
	t.type = type;
	t.finger = finger;
	t.x = x;
	t.y = y;
	return write(fd, &t, sizeof(t)) == (ssize_t)sizeof(t) ? 0 : -1;
}

static int
builtin_tap(int argc, char **argv, struct outbuf *o)
{
	int ok = 1;
	uint32_t x, y;
	unsigned long hold = argc > 3 ? strtoul(argv[3], NULL, 10) : 60;
	int fd;

	if (argc < 3) {
		out_string(o, "tap: need X Y [hold-ms] (1125x2436 display points)");
		return 2;
	}
	x = touch_norm(argv[1], DISPLAY_W, &ok);
	y = touch_norm(argv[2], DISPLAY_H, &ok);
	if (!ok) {
		out_string(o, "tap: coordinates must be numbers");
		return 2;
	}
	if (hold > 10000) {
		hold = 10000;
	}
	fd = open(TOUCH_DEVICE, O_WRONLY);
	if (fd < 0) {
		char line[160];
		snprintf(line, sizeof(line), "touch: %s: %s", TOUCH_DEVICE, strerror(errno));
		out_string(o, line);
		return 1;
	}
	int rc = touch_emit(fd, TOUCH_DOWN, 0, x, y);
	if (rc == 0) {
		usleep((useconds_t)(hold * 1000));
		rc = touch_emit(fd, TOUCH_UP, 0, x, y);
	}
	if (rc != 0) {
		out_string(o, "touch: write failed");
	}
	close(fd);
	return rc == 0 ? 0 : 1;
}

static int
builtin_swipe(int argc, char **argv, struct outbuf *o)
{
	int ok = 1;
	int32_t x1, y1, x2, y2;
	int steps = argc > 5 ? atoi(argv[5]) : 12;
	int step_us = argc > 6 ? atoi(argv[6]) * 1000 : 12000;
	int fd, rc = 0;

	if (argc < 5) {
		out_string(o, "swipe: need X1 Y1 X2 Y2 [steps] [step-ms]");
		return 2;
	}
	x1 = (int32_t)touch_norm(argv[1], DISPLAY_W, &ok);
	y1 = (int32_t)touch_norm(argv[2], DISPLAY_H, &ok);
	x2 = (int32_t)touch_norm(argv[3], DISPLAY_W, &ok);
	y2 = (int32_t)touch_norm(argv[4], DISPLAY_H, &ok);
	if (!ok) {
		out_string(o, "swipe: coordinates must be numbers");
		return 2;
	}
	if (steps < 1) {
		steps = 1;
	}
	if (steps > 200) {
		steps = 200;
	}
	if (step_us < 1000) {
		step_us = 1000;
	}
	if (step_us > 200000) {
		step_us = 200000;
	}
	fd = open(TOUCH_DEVICE, O_WRONLY);
	if (fd < 0) {
		char line[160];
		snprintf(line, sizeof(line), "touch: %s: %s", TOUCH_DEVICE, strerror(errno));
		out_string(o, line);
		return 1;
	}
	rc = touch_emit(fd, TOUCH_DOWN, 0, (uint32_t)x1, (uint32_t)y1);
	for (int i = 1; rc == 0 && i <= steps; i++) {
		uint32_t x = (uint32_t)(x1 + (int64_t)(x2 - x1) * i / steps);
		uint32_t y = (uint32_t)(y1 + (int64_t)(y2 - y1) * i / steps);
		usleep((useconds_t)step_us);
		rc = touch_emit(fd, TOUCH_MOVE, 0, x, y);
	}
	if (rc == 0) {
		rc = touch_emit(fd, TOUCH_UP, 0, (uint32_t)x2, (uint32_t)y2);
	}
	if (rc != 0) {
		out_string(o, "touch: write failed");
	}
	close(fd);
	return rc == 0 ? 0 : 1;
}

static int
builtin_button(int argc, char **argv, struct outbuf *o)
{
	int id = argc > 1 ? atoi(argv[1]) : 0;
	unsigned long hold = argc > 2 ? strtoul(argv[2], NULL, 10) : 80;
	int fd, rc;

	if (id < 1 || id > 4) {
		out_string(o, "button: need 1 (lock/side) 2 (volume up) 3 (volume down) 4 (home) [hold-ms]");
		return 2;
	}
	if (hold > 10000) {
		hold = 10000;
	}
	fd = open(TOUCH_DEVICE, O_WRONLY);
	if (fd < 0) {
		char line[160];
		snprintf(line, sizeof(line), "touch: %s: %s", TOUCH_DEVICE, strerror(errno));
		out_string(o, line);
		return 1;
	}
	rc = touch_emit(fd, BUTTON_DOWN, (uint32_t)id, 0, 0);
	if (rc == 0) {
		usleep((useconds_t)(hold * 1000));
		rc = touch_emit(fd, BUTTON_UP, (uint32_t)id, 0, 0);
	}
	if (rc != 0) {
		out_string(o, "touch: write failed");
	}
	close(fd);
	return rc == 0 ? 0 : 1;
}

static int
builtin_down(int argc, char **argv, struct outbuf *o)
{
	int ok = 1;
	uint32_t x, y;
	int fd, rc;

	if (argc < 3) {
		out_string(o, "down: need X Y");
		return 2;
	}
	x = touch_norm(argv[1], DISPLAY_W, &ok);
	y = touch_norm(argv[2], DISPLAY_H, &ok);
	if (!ok) {
		out_string(o, "down: coordinates must be numbers");
		return 2;
	}
	fd = open(TOUCH_DEVICE, O_WRONLY);
	if (fd < 0) {
		out_string(o, "touch: cannot open device");
		return 1;
	}
	rc = touch_emit(fd, TOUCH_DOWN, 0, x, y);
	close(fd);
	if (rc != 0) {
		out_string(o, "touch: write failed");
	}
	return rc == 0 ? 0 : 1;
}

static int
builtin_move(int argc, char **argv, struct outbuf *o)
{
	int ok = 1;
	uint32_t x, y;
	int fd, rc;

	if (argc < 3) {
		out_string(o, "move: need X Y");
		return 2;
	}
	x = touch_norm(argv[1], DISPLAY_W, &ok);
	y = touch_norm(argv[2], DISPLAY_H, &ok);
	if (!ok) {
		out_string(o, "move: coordinates must be numbers");
		return 2;
	}
	fd = open(TOUCH_DEVICE, O_WRONLY);
	if (fd < 0) {
		out_string(o, "touch: cannot open device");
		return 1;
	}
	rc = touch_emit(fd, TOUCH_MOVE, 0, x, y);
	close(fd);
	if (rc != 0) {
		out_string(o, "touch: write failed");
	}
	return rc == 0 ? 0 : 1;
}

static int
builtin_up(int argc, char **argv, struct outbuf *o)
{
	int ok = 1, fd, rc;
	uint32_t x = 0, y = 0;

	if (argc > 2) {
		x = touch_norm(argv[1], DISPLAY_W, &ok);
		y = touch_norm(argv[2], DISPLAY_H, &ok);
		if (!ok) {
			out_string(o, "up: coordinates must be numbers");
			return 2;
		}
	}
	fd = open(TOUCH_DEVICE, O_WRONLY);
	if (fd < 0) {
		out_string(o, "touch: cannot open device");
		return 1;
	}
	rc = touch_emit(fd, TOUCH_UP, 0, x, y);
	close(fd);
	if (rc != 0) {
		out_string(o, "touch: write failed");
	}
	return rc == 0 ? 0 : 1;
}

static int
find_exec(const char *name, char *path, size_t size)
{
	static const char *const dirs[] = { "/bin/", "/usr/bin/", "/sbin/", "/usr/sbin/", "/usr/libexec/" };

	if (strchr(name, '/') != NULL) {
		snprintf(path, size, "%s", name);
		return access(path, X_OK) == 0 ? 0 : -1;
	}
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		snprintf(path, size, "%s%s", dirs[i], name);
		if (access(path, X_OK) == 0) {
			return 0;
		}
	}
	return -1;
}

/* Run a program, forwarding its stdout+stderr through the output channel.  Returns its exit status. */
static int
run_program(char **argv, struct outbuf *o)
{
	int fds[2];
	pid_t pid;
	char path[512];
	char message[512];
	int status = 0, timed_out = 0;

	if (argv[0] == NULL || find_exec(argv[0], path, sizeof(path)) != 0) {
		snprintf(message, sizeof(message), "no such command: %s", argv[0] ? argv[0] : "");
		out_string(o, message);
		return 127;
	}
	if (pipe(fds) != 0) {
		out_string(o, "pipe failed");
		return 126;
	}
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		out_string(o, "fork failed");
		return 126;
	}
	if (pid == 0) {
		dup2(fds[1], STDOUT_FILENO);
		dup2(fds[1], STDERR_FILENO);
		close(fds[0]);
		close(fds[1]);
		execv(path, argv);
		dprintf(STDERR_FILENO, "execv %s: %s\n", path, strerror(errno));
		_exit(127);
	}
	close(fds[1]);
	for (int ticks = 0; ; ticks++) {
		struct pollfd p = { .fd = fds[0], .events = POLLIN };
		char buf[4096];
		ssize_t n;
		int pr = poll(&p, 1, 200);

		if (pr > 0 && (p.revents & (POLLIN | POLLHUP))) {
			n = read(fds[0], buf, sizeof(buf));
			if (n > 0) {
				out_bytes(o, buf, (size_t)n);
				if (g_sent > 128 * 1024) {
					out_string(o, "(output truncated)");
					kill(pid, SIGKILL);
					break;
				}
				continue;
			}
			if (n == 0) {
				break;
			}
		}
		if (ticks > 150) { /* 30 s */
			timed_out = 1;
			kill(pid, SIGKILL);
			break;
		}
	}
	close(fds[0]);
	if (waitpid(pid, &status, 0) < 0) {
		status = 0;
	}
	out_flush(o);
	if (timed_out) {
		return 124;
	}
	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	if (WIFSIGNALED(status)) {
		return 128 + WTERMSIG(status);
	}
	return 1;
}

static int
split_args(char *line, char **argv, int max)
{
	int argc = 0;

	while (*line && argc + 1 < max) {
		while (*line == ' ' || *line == '\t') {
			line++;
		}
		if (*line == '\0') {
			break;
		}
		if (*line == '"') {
			line++;
			argv[argc++] = line;
			while (*line && *line != '"') {
				line++;
			}
			if (*line == '"') {
				*line++ = '\0';
			}
		} else {
			argv[argc++] = line;
			while (*line && *line != ' ' && *line != '\t') {
				line++;
			}
			if (*line) {
				*line++ = '\0';
			}
		}
	}
	argv[argc] = NULL;
	return argc;
}

static int
builtin_ls(int argc, char **argv, struct outbuf *o)
{
	const char *path = argc > 1 && argv[1][0] != '-' ? argv[1] : ".";
	int detailed = argc > 1 && strcmp(argv[1], "-l") == 0;
	char line[512];

	if (detailed && argc > 2) {
		path = argv[2];
	}
	DIR *d = opendir(path);
	if (d == NULL) {
		snprintf(line, sizeof(line), "ls: %s: %s", path, strerror(errno));
		out_string(o, line);
		return 1;
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (detailed) {
			char full[1024];
			struct stat st;
			snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
			if (stat(full, &st) == 0) {
				snprintf(line, sizeof(line), "%o %8llu %s", st.st_mode & 07777,
				    (unsigned long long)st.st_size, de->d_name);
			} else {
				snprintf(line, sizeof(line), "? %s", de->d_name);
			}
		} else {
			snprintf(line, sizeof(line), "%s", de->d_name);
		}
		out_string(o, line);
	}
	closedir(d);
	return 0;
}

static int
builtin_cat(int argc, char **argv, struct outbuf *o)
{
	char buf[4096];
	char line[512];

	if (argc < 2) {
		out_string(o, "cat: need a path");
		return 2;
	}
	int fd = open(argv[1], O_RDONLY);
	if (fd < 0) {
		snprintf(line, sizeof(line), "cat: %s: %s", argv[1], strerror(errno));
		out_string(o, line);
		return 1;
	}
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0) {
			break;
		}
		out_bytes(o, buf, (size_t)n);
		if (g_sent > 128 * 1024) {
			out_string(o, "(output truncated)");
			break;
		}
	}
	out_bytes(o, "\n", 1);
	close(fd);
	return 0;
}

static int
builtin_hexdump(int argc, char **argv, struct outbuf *o)
{
	unsigned char buf[512];
	char line[512];
	size_t max = 256;

	if (argc < 2) {
		out_string(o, "hexdump: need a path");
		return 2;
	}
	if (argc > 2) {
		max = (size_t)strtoul(argv[2], NULL, 0);
	}
	if (max > sizeof(buf)) {
		max = sizeof(buf);
	}
	int fd = open(argv[1], O_RDONLY);
	if (fd < 0) {
		snprintf(line, sizeof(line), "hexdump: %s: %s", argv[1], strerror(errno));
		out_string(o, line);
		return 1;
	}
	ssize_t n = read(fd, buf, max);
	close(fd);
	if (n < 0) {
		n = 0;
	}
	for (ssize_t off = 0; off < n; off += 16) {
		char *p = line;
		size_t left = sizeof(line);
		int k = snprintf(p, left, "%04lx:", (unsigned long)off);
		p += k;
		left -= (size_t)k;
		for (int i = 0; i < 16 && off + i < n; i++) {
			k = snprintf(p, left, " %02x", buf[off + i]);
			p += k;
			left -= (size_t)k;
		}
		out_string(o, line);
	}
	return 0;
}

/*
 * pull PATH: write the file the host pushed through the loader ("oem push" and a download,
 * kern.annibale.inbox: "SEQ LEN\n" and LEN bytes) to PATH.
 */
static int
builtin_pull(int argc, char **argv, struct outbuf *o)
{
	const size_t cap = (16u << 20) + 256;
	char line[256];
	char *buf, *end, *data;
	unsigned long long seq, len;
	size_t got = cap, avail, off;
	ssize_t n;
	int fd;

	if (argc < 2) {
		out_string(o, "pull: need a path");
		return 2;
	}
	buf = malloc(cap);
	if (buf == NULL) {
		out_string(o, "pull: out of memory");
		return 1;
	}
	if (sysctlbyname("kern.annibale.inbox", buf, &got, NULL, 0) != 0) {
		snprintf(line, sizeof(line), "pull: kern.annibale.inbox: %s", strerror(errno));
		out_string(o, line);
		free(buf);
		return 1;
	}
	seq = strtoull(buf, &end, 10);
	if (end == buf || *end != ' ') {
		out_string(o, "pull: bad inbox header");
		free(buf);
		return 1;
	}
	{
		char *num = end + 1;

		len = strtoull(num, &end, 10);
		if (end == num || *end != '\n' || end >= buf + got) {
			out_string(o, "pull: bad inbox header");
			free(buf);
			return 1;
		}
	}
	data = end + 1;
	avail = got - (size_t)(data - buf);
	if (seq == 0 || len == 0) {
		snprintf(line, sizeof(line), "pull: empty inbox (seq %llu)", seq);
		out_string(o, line);
		free(buf);
		return 1;
	}
	if (len > avail) {
		snprintf(line, sizeof(line), "pull: inbox says %llu bytes, %lu came", len, (unsigned long)avail);
		out_string(o, line);
		free(buf);
		return 1;
	}
	fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		snprintf(line, sizeof(line), "pull: %s: %s", argv[1], strerror(errno));
		out_string(o, line);
		free(buf);
		return 1;
	}
	for (off = 0; off < len; off += (size_t)n) {
		n = write(fd, data + off, len - off);
		if (n <= 0) {
			snprintf(line, sizeof(line), "pull: write %s: %s", argv[1], strerror(errno));
			out_string(o, line);
			close(fd);
			free(buf);
			return 1;
		}
	}
	close(fd);
	snprintf(line, sizeof(line), "pulled %llu bytes (seq %llu) to %s", len, seq, argv[1]);
	out_string(o, line);
	free(buf);
	return 0;
}

static int
builtin_sysctl(int argc, char **argv, struct outbuf *o)
{
	char line[512];

	if (argc < 2) {
		out_string(o, "sysctl: need a name");
		return 2;
	}
	size_t len = 0;
	if (sysctlbyname(argv[1], NULL, &len, NULL, 0) != 0 || len > (1u << 20)) {
		snprintf(line, sizeof(line), "sysctl: %s: %s", argv[1], strerror(errno));
		out_string(o, line);
		return 1;
	}
	if (len == 0) {
		out_string(o, "sysctl: empty");
		return 0;
	}
	char *buf = malloc(len + 1);
	if (buf == NULL) {
		out_string(o, "sysctl: out of memory");
		return 1;
	}
	if (sysctlbyname(argv[1], buf, &len, NULL, 0) != 0) {
		snprintf(line, sizeof(line), "sysctl: %s: %s", argv[1], strerror(errno));
		out_string(o, line);
		free(buf);
		return 1;
	}
	buf[len] = '\0';
	int printable = 1;
	for (size_t i = 0; i < len; i++) {
		if (buf[i] != '\0' && buf[i] != '\n' && buf[i] != '\t' &&
		    ((unsigned char)buf[i] < 0x20 || (unsigned char)buf[i] >= 0x7f)) {
			printable = 0;
			break;
		}
	}
	if (printable) {
		char *s = buf;
		while (len > 0 && buf[len - 1] == '\0') {
			len--;
		}
		buf[len] = '\0';
		out_bytes(o, s, strlen(s));
		out_bytes(o, "\n", 1);
	} else if (len == 4) {
		uint32_t v;
		memcpy(&v, buf, sizeof(v));
		snprintf(line, sizeof(line), "%u (0x%x)", v, v);
		out_string(o, line);
	} else if (len == 8) {
		uint64_t v;
		memcpy(&v, buf, sizeof(v));
		snprintf(line, sizeof(line), "%llu (0x%llx)", (unsigned long long)v, (unsigned long long)v);
		out_string(o, line);
	} else {
		char *p = line;
		size_t left = sizeof(line);
		int k = snprintf(p, left, "len=%zu hex:", len);
		p += k;
		left -= (size_t)k;
		for (size_t i = 0; i < len && i < 64; i++) {
			k = snprintf(p, left, " %02x", (unsigned char)buf[i]);
			p += k;
			left -= (size_t)k;
		}
		out_string(o, line);
	}
	free(buf);
	return 0;
}

static void
builtin_id(struct outbuf *o)
{
	char line[160];

	snprintf(line, sizeof(line), "uid=%u euid=%u gid=%u egid=%u pid=%d",
	    (unsigned)getuid(), (unsigned)geteuid(), (unsigned)getgid(), (unsigned)getegid(), getpid());
	out_string(o, line);
}

static void
builtin_uname(struct outbuf *o)
{
	struct utsname u;
	char line[512];

	if (uname(&u) != 0) {
		out_string(o, "uname failed");
		return;
	}
	snprintf(line, sizeof(line), "%s %s %s %s %s", u.sysname, u.nodename, u.release, u.version, u.machine);
	out_string(o, line);
}

static int
builtin_stat(int argc, char **argv, struct outbuf *o)
{
	struct stat st;
	char line[512];

	if (argc < 2) {
		out_string(o, "stat: need a path");
		return 2;
	}
	if (stat(argv[1], &st) != 0) {
		snprintf(line, sizeof(line), "stat: %s: %s", argv[1], strerror(errno));
		out_string(o, line);
		return 1;
	}
	snprintf(line, sizeof(line), "mode=%o size=%llu uid=%u gid=%u ino=%llu",
	    st.st_mode, (unsigned long long)st.st_size, (unsigned)st.st_uid,
	    (unsigned)st.st_gid, (unsigned long long)st.st_ino);
	out_string(o, line);
	return 0;
}

static void
builtin_echo(int argc, char **argv, struct outbuf *o)
{
	char line[512];
	size_t used = 0;

	line[0] = '\0';
	for (int i = 1; i < argc; i++) {
		size_t l = strlen(argv[i]);
		if (used + l + 2 >= sizeof(line)) {
			break;
		}
		if (used != 0) {
			line[used++] = ' ';
		}
		memcpy(line + used, argv[i], l);
		used += l;
		line[used] = '\0';
	}
	out_string(o, line);
}

static void
run_command(uint64_t seq, char *cmd)
{
	struct outbuf o = { .used = 0 };
	char argvbuf[512];
	char *argv[32];
	int argc, rc = 0;
	char status[64];

	g_seq = seq;
	g_sent = 0;
	send_line("S", "start");

	if (strncmp(cmd, "sh ", 3) == 0 || strncmp(cmd, "shell ", 6) == 0) {
		if (access("/bin/sh", X_OK) == 0) {
			char *shargv[4] = { "/bin/sh", "-c", cmd + (cmd[0] == 's' && cmd[1] == 'h' ? 3 : 6), NULL };
			rc = run_program(shargv, &o);
		} else {
			out_string(&o, "no /bin/sh in this root; use builtins or exec");
			rc = 127;
		}
		out_flush(&o);
		snprintf(status, sizeof(status), "rc=%d", rc);
		send_line("E", status);
		return;
	}
	snprintf(argvbuf, sizeof(argvbuf), "%s", cmd);
	argc = split_args(argvbuf, argv, 32);
	if (argc == 0) {
		send_line("E", "rc=0");
		return;
	}
	if (strcmp(argv[0], "help") == 0 || strcmp(argv[0], "?") == 0) {
		out_string(&o, "builtins: ls [-l] [path] cat path hexdump path [bytes] echo text id uname stat path sysctl name pull path");
		out_string(&o, "          tap X Y [ms] swipe X1 Y1 X2 Y2 [steps] [ms] button 1-4 [ms] down/move/up X Y");
		out_string(&o, "          exec program [args...] sh text (needs /bin/sh)");
	} else if (strcmp(argv[0], "ls") == 0) {
		rc = builtin_ls(argc, argv, &o);
	} else if (strcmp(argv[0], "cat") == 0) {
		rc = builtin_cat(argc, argv, &o);
	} else if (strcmp(argv[0], "hexdump") == 0) {
		rc = builtin_hexdump(argc, argv, &o);
	} else if (strcmp(argv[0], "echo") == 0) {
		builtin_echo(argc, argv, &o);
	} else if (strcmp(argv[0], "id") == 0) {
		builtin_id(&o);
	} else if (strcmp(argv[0], "uname") == 0) {
		builtin_uname(&o);
	} else if (strcmp(argv[0], "stat") == 0) {
		rc = builtin_stat(argc, argv, &o);
	} else if (strcmp(argv[0], "sysctl") == 0) {
		rc = builtin_sysctl(argc, argv, &o);
	} else if (strcmp(argv[0], "pull") == 0) {
		rc = builtin_pull(argc, argv, &o);
	} else if (strcmp(argv[0], "tap") == 0) {
		rc = builtin_tap(argc, argv, &o);
	} else if (strcmp(argv[0], "swipe") == 0) {
		rc = builtin_swipe(argc, argv, &o);
	} else if (strcmp(argv[0], "button") == 0) {
		rc = builtin_button(argc, argv, &o);
	} else if (strcmp(argv[0], "down") == 0) {
		rc = builtin_down(argc, argv, &o);
	} else if (strcmp(argv[0], "move") == 0) {
		rc = builtin_move(argc, argv, &o);
	} else if (strcmp(argv[0], "up") == 0) {
		rc = builtin_up(argc, argv, &o);
	} else if (strcmp(argv[0], "ps") == 0) {
		char *psargv[3] = { "/bin/ps", "-ax", NULL };
		rc = run_program(psargv, &o);
	} else if (strcmp(argv[0], "df") == 0) {
		char *dfargv[3] = { "/bin/df", "-h", NULL };
		rc = run_program(dfargv, &o);
	} else if (strcmp(argv[0], "exec") == 0 && argc > 1) {
		rc = run_program(argv + 1, &o);
	} else {
		rc = run_program(argv, &o);
	}
	out_flush(&o);
	snprintf(status, sizeof(status), "rc=%d", rc);
	send_line("E", status);
}

/* ---- Procursus rootless prefix: /jb in the read-only image, copied to /private/var/jb ----
 * /private/var is a memory-backed volume that starts empty at every boot, so the prefix
 * (130 MB, 6900 files) is copied once per boot; Sileo and dpkg/apt then work on /var/jb as on
 * a rootless jailbreak.  /var/jb/prep.sh runs the bootstrap's per-boot preparation. */
#define JB_SOURCE "/jb"
#define JB_DEST "/private/var/jb"
#define JB_MARKER "/private/var/jb/.annprep"

static void
jb_log(const char *fmt, ...)
{
	char text[200];
	va_list ap;
	uint64_t saved = g_seq;

	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	g_seq = 0;
	send_line("L", text);
	g_seq = saved;
}

static int
jb_copy_file(const char *src, const char *dst, mode_t mode)
{
	int in = open(src, O_RDONLY), out;
	char buf[65536];
	ssize_t n;

	if (in < 0) {
		return -1;
	}
	out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (out < 0) {
		close(in);
		return -1;
	}
	while ((n = read(in, buf, sizeof(buf))) > 0) {
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(out, buf + off, (size_t)(n - off));
			if (w <= 0) {
				close(in);
				close(out);
				return -1;
			}
			off += w;
		}
	}
	close(in);
	if (n < 0) {
		close(out);
		return -1;
	}
	fchmod(out, mode & 07777);
	fchown(out, 0, 0);
	close(out);
	return 0;
}

static int
jb_copy_tree(const char *src, const char *dst)
{
	DIR *d = opendir(src);
	struct dirent *de;
	struct stat st;

	if (d == NULL) {
		return -1;
	}
	while ((de = readdir(d)) != NULL) {
		char s[1024], t[1024];

		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
			continue;
		}
		snprintf(s, sizeof(s), "%s/%s", src, de->d_name);
		snprintf(t, sizeof(t), "%s/%s", dst, de->d_name);
		if (lstat(s, &st) != 0) {
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			if (mkdir(t, 0700) != 0 && errno != EEXIST) {
				closedir(d);
				return -1;
			}
			chown(t, 0, 0);
			if (jb_copy_tree(s, t) != 0) {
				closedir(d);
				return -1;
			}
			chmod(t, st.st_mode & 07777);
		} else if (S_ISLNK(st.st_mode)) {
			char target[1024];
			ssize_t l = readlink(s, target, sizeof(target) - 1);

			if (l < 0) {
				continue;
			}
			target[l] = '\0';
			unlink(t);
			if (symlink(target, t) != 0) {
				closedir(d);
				return -1;
			}
		} else if (S_ISREG(st.st_mode)) {
			unlink(t);
			if (jb_copy_file(s, t, st.st_mode) != 0) {
				closedir(d);
				return -1;
			}
		}
	}
	closedir(d);
	return 0;
}

static void
jb_remove_tree(const char *path)
{
	struct stat st;

	if (lstat(path, &st) != 0) {
		return;
	}
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		struct dirent *de;

		if (d != NULL) {
			while ((de = readdir(d)) != NULL) {
				char child[1024];

				if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
					continue;
				}
				snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
				jb_remove_tree(child);
			}
			closedir(d);
		}
		rmdir(path);
	} else {
		unlink(path);
	}
}

/* Run /var/jb/prep.sh and put its output into the kernel log as AGENT 0 L lines. */
static void
jb_run_prep(void)
{
	int fds[2];
	pid_t pid;

	if (pipe(fds) != 0) {
		return;
	}
	pid = fork();
	if (pid == 0) {
		char *argv[] = { "/var/jb/bin/sh", "/var/jb/prep.sh", NULL };
		char *envp[] = { "PATH=/var/jb/bin:/var/jb/usr/bin:/var/jb/usr/sbin:/var/jb/sbin:/bin:/usr/bin:/sbin:/usr/sbin",
		    "HOME=/var/root", NULL };

		dup2(fds[1], STDOUT_FILENO);
		dup2(fds[1], STDERR_FILENO);
		close(fds[0]);
		close(fds[1]);
		execve(argv[0], argv, envp);
		_exit(127);
	}
	close(fds[1]);
	if (pid > 0) {
		char line[161];
		size_t used = 0;
		char buf[512];
		ssize_t n;
		int status;

		while ((n = read(fds[0], buf, sizeof(buf))) > 0) {
			for (ssize_t i = 0; i < n; i++) {
				if (buf[i] == '\r') {
					continue;
				}
				if (buf[i] == '\n' || used == sizeof(line) - 1) {
					line[used] = '\0';
					if (used != 0) {
						jb_log("prep: %s", line);
					}
					used = 0;
					if (buf[i] != '\n') {
						line[used++] = buf[i];
					}
				} else {
					line[used++] = buf[i];
				}
			}
		}
		if (used != 0) {
			line[used] = '\0';
			jb_log("prep: %s", line);
		}
		close(fds[0]);
		if (waitpid(pid, &status, 0) > 0) {
			jb_log("prep done rc=%d", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
		}
	} else {
		close(fds[0]);
	}
}

static void
jb_own_tree(const char *path, uid_t uid, gid_t gid)
{
	struct stat st;

	if (lstat(path, &st) != 0) {
		return;
	}
	lchown(path, uid, gid);
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		struct dirent *de;

		if (d != NULL) {
			while ((de = readdir(d)) != NULL) {
				char child[1024];

				if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
					continue;
				}
				snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
				jb_own_tree(child, uid, gid);
			}
			closedir(d);
		}
	}
}

static void
jb_prepare(void)
{
	static const char *const mobile_dirs[] = {
		"/private/var/jb/var/mobile/Library/Caches",
		"/private/var/jb/var/mobile/Library/Preferences",
		"/private/var/jb/var/mobile/Documents",
		"/private/var/jb/var/lib/apt/sileolists",
		"/private/var/jb/var/lib/apt/sileolists/partial",
	};
	struct stat st;
	int fd;

	mkdir("/private/var/tmp", 0755);
	mkdir("/private/var/tmp/ipa", 0755);
	if (stat(JB_MARKER, &st) != 0) {
		jb_log("jb: copying %s to %s", JB_SOURCE, JB_DEST);
		jb_remove_tree(JB_DEST);
		if (mkdir(JB_DEST, 0755) != 0 && errno != EEXIST) {
			jb_log("jb: mkdir failed: %s", strerror(errno));
			return;
		}
		if (jb_copy_tree(JB_SOURCE, JB_DEST) != 0) {
			jb_log("jb: copy failed: %s", strerror(errno));
			return;
		}
		fd = open(JB_MARKER, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			close(fd);
		}
		jb_log("jb: copied");
	}
	/* mobile's corner of the prefix (Sileo's caches and database, apt's sileo lists) */
	for (size_t i = 0; i < sizeof(mobile_dirs) / sizeof(mobile_dirs[0]); i++) {
		if (mkdir(mobile_dirs[i], 0755) != 0 && errno != EEXIST) {
			jb_log("jb: mkdir %s: %s", mobile_dirs[i], strerror(errno));
		}
		chown(mobile_dirs[i], 501, 501);
	}
	jb_own_tree("/private/var/jb/var/mobile", 501, 501);
	jb_own_tree("/private/var/jb/var/lib/apt/sileolists", 501, 501);
	jb_run_prep();
}

int
main(void)
{
	char buf[512];
	uint64_t last_seq = 0;
	pid_t jb;

	setenv("PATH", "/var/jb/bin:/var/jb/usr/bin:/var/jb/usr/sbin:/var/jb/sbin:/bin:/usr/bin:/sbin:/usr/sbin", 1);
	send_str("R", "annagent ready");
	jb = fork();
	if (jb == 0) {
		jb_prepare();
		_exit(0);
	}
	for (;;) {
		size_t len = sizeof(buf);
		uint64_t seq = 0;
		char *text = NULL;

		if (sysctlbyname("kern.annibale.cmd", buf, &len, NULL, 0) == 0 && len > 0) {
			buf[sizeof(buf) - 1] = '\0';
			char *nl = strchr(buf, '\n');
			if (nl != NULL) {
				*nl = '\0';
				seq = strtoull(buf, NULL, 10);
				text = nl + 1;
				if (strlen(text) >= sizeof(buf)) {
					text[sizeof(buf) - 1] = '\0';
				}
			}
		}
		if (seq != 0 && seq != last_seq && text != NULL) {
			last_seq = seq;
			run_command(seq, text);
		}
		usleep(200000);
	}
	return 0;
}

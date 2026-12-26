/*
 * hakdevd: the user-space half of the USB console's "sh" on this Darwin root (kernel boot-arg devsh=1,
 * drivers/usb/function/hakios.usb_devsh.c). A TEST image only. There is no shell on this system, so a line is not
 * a shell command: it is one of the verbs below, run here by this program (root, under launchd). Its output goes back
 * to the console line by line (kern.hakios.devsh.out, "sh| ..."), then "rc=N". Nothing listens on any network: the
 * only way in is the console on the USB cable.
 *
 *   save NAME        the bytes of the last "put N" (kern.hakios.devsh.file) written to DEV_DIR/NAME, mode 755
 *   rm NAME          DEV_DIR/NAME removed (the stock program is used again at its next start)
 *   ls [DIR]         a directory's entries with their sizes (DEV_DIR when none is named)
 *   kill NAME [SIG]  every process of that name sent SIG (default 15); launchd starts a job's program again
 *   ps [WORD]        the processes, their pid and name (those whose name contains WORD)
 *   run PATH ARGS    PATH started with ARGS, what it prints given back, at most 30 s
 *
 * DEV_DIR is where the programs that look for a newer copy of themselves look (telephonyd, ...): a file there is
 * started instead of the one in the image, until it is removed.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* libproc's (no libproc.h in this SDK) */
#define PROC_ALL_PIDS   1
int proc_listpids(uint32_t type, uint32_t typeinfo, void *buffer, int buffersize);
int proc_name(int pid, void *buffer, uint32_t buffersize);

#define DEV_DIR         "/private/var/db/hakios-dev"
#define MAXLINE         1024

extern char **environ;

static void
out(const char *format, ...)
{
	char line[240];
	va_list ap;

	va_start(ap, format);
	vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	(void)sysctlbyname("kern.hakios.devsh.out", NULL, NULL, line, strlen(line) + 1);
}

/* a name with no way out of DEV_DIR */
static bool
name_ok(const char *name)
{
	return name[0] != 0 && name[0] != '.' && strchr(name, '/') == NULL && strlen(name) < 64;
}

static int
do_save(const char *name)
{
	char path[128], tmp[140];
	size_t size = 0;
	uint8_t *data;
	int fd;

	if (!name_ok(name)) {
		out("save NAME: a plain name, kept in " DEV_DIR);
		return EINVAL;
	}
	if (sysctlbyname("kern.hakios.devsh.file", NULL, &size, NULL, 0) != 0) {
		out("save: no file (%s): \"put N\" first", strerror(errno));
		return errno;
	}
	data = malloc(size != 0 ? size : 1);
	if (data == NULL || sysctlbyname("kern.hakios.devsh.file", data, &size, NULL, 0) != 0) {
		out("save: the file could not be read (%s)", strerror(errno));
		free(data);
		return EIO;
	}
	(void)mkdir(DEV_DIR, 0755);
	snprintf(path, sizeof(path), DEV_DIR "/%s", name);
	snprintf(tmp, sizeof(tmp), "%s.part", path);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	if (fd < 0 || write(fd, data, size) != (ssize_t)size || fsync(fd) != 0 || close(fd) != 0 ||
	    chmod(tmp, 0755) != 0 || rename(tmp, path) != 0) {
		out("save: %s not written (%s)", path, strerror(errno));
		free(data);
		return EIO;
	}
	free(data);
	out("saved %s, %zu bytes", path, size);
	return 0;
}

static int
do_rm(const char *name)
{
	char path[128];

	if (!name_ok(name)) {
		return EINVAL;
	}
	snprintf(path, sizeof(path), DEV_DIR "/%s", name);
	if (unlink(path) != 0) {
		out("rm: %s: %s", path, strerror(errno));
		return errno;
	}
	out("removed %s", path);
	return 0;
}

static int
do_ls(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	struct stat st;
	char path[1100];
	int n = 0;

	if (d == NULL) {
		out("ls: %s: %s", dir, strerror(errno));
		return errno;
	}
	while ((e = readdir(d)) != NULL && n < 200) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		if (lstat(path, &st) == 0) {
			out("%s%s %lld", e->d_name, S_ISDIR(st.st_mode) ? "/" : "", (long long)st.st_size);
		} else {
			out("%s ?", e->d_name);
		}
		n++;
	}
	closedir(d);
	return 0;
}

/* each process whose name is `name` (or contains `word`, for ps): its pid; returns how many */
static int
each_process(const char *name, const char *word, int sig)
{
	pid_t pids[2048];
	int bytes = proc_listpids(PROC_ALL_PIDS, 0, pids, sizeof(pids)), n = 0;

	for (int i = 0; i < bytes / (int)sizeof(pid_t); i++) {
		char p[64] = "";

		if (pids[i] <= 1 || pids[i] == getpid() || proc_name(pids[i], p, sizeof(p)) <= 0) {
			continue;
		}
		if (name != NULL && strcmp(p, name) == 0) {
			int r = kill(pids[i], sig);

			out("kill %d (%s) signal %d: %s", pids[i], p, sig, r == 0 ? "sent" : strerror(errno));
			n++;
		} else if (name == NULL && (word == NULL || strstr(p, word) != NULL)) {
			out("%d %s", pids[i], p);
			n++;
		}
	}
	return n;
}

static int
do_run(char *const argv[])
{
	posix_spawn_file_actions_t actions;
	int pipefd[2], status = 0;
	pid_t pid;
	char buf[512], line[240];
	size_t used = 0;
	time_t until = time(NULL) + 30;

	if (pipe(pipefd) != 0) {
		return errno;
	}
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, pipefd[1], 1);
	posix_spawn_file_actions_adddup2(&actions, pipefd[1], 2);
	posix_spawn_file_actions_addclose(&actions, pipefd[0]);
	if (posix_spawn(&pid, argv[0], &actions, NULL, argv, environ) != 0) {
		out("run: %s: %s", argv[0], strerror(errno));
		posix_spawn_file_actions_destroy(&actions);
		close(pipefd[0]);
		close(pipefd[1]);
		return ENOENT;
	}
	posix_spawn_file_actions_destroy(&actions);
	close(pipefd[1]);
	(void)fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
	for (;;) {
		ssize_t k = read(pipefd[0], buf, sizeof(buf));

		if (k > 0) {
			for (ssize_t i = 0; i < k; i++) {
				if (buf[i] == '\n' || used == sizeof(line) - 1) {
					line[used] = 0;
					out("%s", line);
					used = 0;
				}
				if (buf[i] != '\n') {
					line[used++] = buf[i];
				}
			}
			continue;
		}
		if (k == 0) {
			break;
		}
		if (waitpid(pid, &status, WNOHANG) == pid) {
			pid = 0;
		}
		if (time(NULL) > until) {
			out("run: 30 s: killed");
			if (pid != 0) {
				kill(pid, SIGKILL);
			}
			break;
		}
		usleep(50000);
	}
	if (used != 0) {
		line[used] = 0;
		out("%s", line);
	}
	close(pipefd[0]);
	if (pid != 0) {
		(void)waitpid(pid, &status, 0);
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static int
run_line(char *line)
{
	char *argv[32];
	int argc = 0;

	for (char *t = strtok(line, " "); t != NULL && argc < 31; t = strtok(NULL, " ")) {
		argv[argc++] = t;
	}
	argv[argc] = NULL;
	if (argc == 0) {
		return 0;
	}
	if (strcmp(argv[0], "save") == 0 && argc == 2) {
		return do_save(argv[1]);
	} else if (strcmp(argv[0], "rm") == 0 && argc == 2) {
		return do_rm(argv[1]);
	} else if (strcmp(argv[0], "ls") == 0) {
		return do_ls(argc > 1 ? argv[1] : DEV_DIR);
	} else if (strcmp(argv[0], "kill") == 0 && argc >= 2) {
		return each_process(argv[1], NULL, argc > 2 ? atoi(argv[2]) : SIGTERM) > 0 ? 0 : ESRCH;
	} else if (strcmp(argv[0], "ps") == 0) {
		(void)each_process(NULL, argc > 1 ? argv[1] : NULL, 0);
		return 0;
	} else if (strcmp(argv[0], "run") == 0 && argc >= 2) {
		return do_run(argv + 1);
	}
	out("verbs: save NAME, rm NAME, ls [DIR], kill NAME [SIG], ps [WORD], run PATH ARGS");
	return EINVAL;
}

int
main(void)
{
	char line[MAXLINE];

	for (;;) {
		size_t size = sizeof(line);

		if (sysctlbyname("kern.hakios.devsh.cmd", line, &size, NULL, 0) != 0) {
			if (errno == ENOENT) {
				return 0;       /* devsh=1 is not on the kernel's line: off for this boot */
			}
			sleep(1);
			continue;
		}
		if (line[0] == 0) {
			usleep(200000);
			continue;
		}
		out("rc=%d", run_line(line));
	}
}

/*
 * Copyright (c) 2026 DebelToni
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tmux.h"
#include "restart-codec.h"

/*
 * Synchronous, detached upgrade. The command queue itself is the barrier:
 * neither the old server nor the candidate dispatches events during transfer.
 * No branches in the normal input, output or command processing loops.
 *
 * A fork of the old server encodes the state. Even a fatal encoder bug cannot
 * take down the original. It then execs the exact target inode and reconstructs
 * the entire graph, without reading, writing or resizing any pty. It holds that
 * graph until the real replacement acknowledges adoption. On a handled restore
 * error we re-exec the old inode with the original sealed checkpoint. If the
 * server dies between exec and adoption the rehearsal retains the terminals,
 * but cannot inherit parentage. Recovery with a different PID is opt-in.
 */
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <linux/close_range.h>

#define RESTART_FLAG "--tmux-restart-v1"
#define RESTART_SEALS (F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL)
#define RESTART_MAX_PANES 65536U
#define RESTART_TIMEOUT 120000
#define RESTART_READY "tmux: graph restored v1"

struct restart_pty {
	uint32_t	 id;
	int32_t		 pid;
	int32_t		 fd;
};

/* Local transport only; never saved to a user-supplied path. */
struct restart_header {
	sigset_t	 mask;
	uint32_t	 count;
	int32_t		 owner;
	struct restart_pty ptys[];
};

static int	 listen_fd = -1, state_fd, notify_fd, old_fd, reply_fd;
static sigset_t	 original_mask;
static char	 role; /* P: probe, A: adopt, R: roll back. */

static int
restart_lookup(void *data, u_int id, pid_t pid, int *fd)
{
	const struct restart_header *h = data;
	u_int i;

	for (i = 0; i < h->count; i++) {
		if (h->ptys[i].id == id && h->ptys[i].pid == pid) {
			*fd = h->ptys[i].fd;
			return (0);
		}
	}
	return (-1);
}

static size_t
restart_header_size(u_int count)
{
	return (sizeof(struct restart_header) + count * sizeof(struct restart_pty));
}

static int
restart_map(const struct restart_header **out, size_t *len, char **cause)
{
	struct stat sb;
	const struct restart_header *h;

	if (fstat(state_fd, &sb) == -1 || !S_ISREG(sb.st_mode) ||
	    fcntl(state_fd, F_GET_SEALS) != RESTART_SEALS ||
	    sb.st_size < (off_t)sizeof *h || (uintmax_t)sb.st_size >
	    restart_codec_max_size() + restart_header_size(RESTART_MAX_PANES)) {
		xasprintf(cause, "invalid restart checkpoint");
		return (-1);
	}
	*len = (size_t)sb.st_size;
	h = mmap(NULL, *len, PROT_READ, MAP_PRIVATE, state_fd, 0);
	if (h == MAP_FAILED) {
		xasprintf(cause, "cannot map restart checkpoint: %s", strerror(errno));
		return (-1);
	}
	if (h->count > RESTART_MAX_PANES || restart_header_size(h->count) >= *len ||
	    h->owner != (role == 'P' ? getppid() : getpid())) {
		xasprintf(cause, "restart checkpoint does not match server");
		munmap((void *)h, *len);
		return (-1);
	}
	*out = h;
	return (0);
}

/* Stock tmux must reject the first argument before connecting to any socket. */
int
server_restart_parse(int argc, char **argv)
{
	int n;

	if (argc < 2 || strcmp(argv[1], RESTART_FLAG) != 0)
		return (0);
	if (argc != 8 || strcmp(argv[3], "-D") != 0 ||
	    strcmp(argv[4], "-S") != 0 || strcmp(argv[6], "-f") != 0 ||
	    strcmp(argv[7], _PATH_DEVNULL) != 0 ||
	    sscanf(argv[2], "%c:%d:%d:%d:%d:%d%n", &role, &listen_fd,
	    &state_fd, &notify_fd, &old_fd, &reply_fd, &n) != 6 || argv[2][n] ||
	    (role != 'P' && role != 'A' && role != 'R') ||
	    listen_fd < 3 || state_fd < 3 || notify_fd < 3 ||
	    (role != 'P' && (reply_fd < 3 || old_fd < 3)))
		errx(1, "invalid restart invocation");
	argv[2] = argv[0];
	return (1);
}

int
server_restart_listener(void)
{
	return (listen_fd);
}

static int
restart_write(int fd, const void *buf, size_t length)
{
	const char *p = buf;
	ssize_t n;

	while (length != 0) {
		n = write(fd, p, length);
		if (n == -1 && errno == EINTR)
			continue;
		if (n <= 0)
			return (-1);
		p += n;
		length -= n;
	}
	return (0);
}

static void
restart_error(int fd, const char *why)
{
	if (why == NULL)
		why = "unknown error";
	(void)send(fd, why, strlen(why), MSG_NOSIGNAL);
}

/* Seal both the descriptor association and the bytes exercised in preflight. */
static void
restart_encode(int checkpoint, int channel)
{
	struct restart_header *h;
	struct window_pane *wp;
	struct ibuf *buf = NULL;
	char *cause = NULL;
	u_int n = 0, i = 0;

	RB_FOREACH(wp, window_pane_tree, &all_window_panes) {
		if (wp->fd != -1)
			n++;
	}
	if (n > RESTART_MAX_PANES) {
		restart_error(channel, "too many panes");
		_exit(1);
	}
	h = xcalloc(1, restart_header_size(n));
	h->mask = original_mask;
	h->owner = getppid();
	h->count = n;
	RB_FOREACH(wp, window_pane_tree, &all_window_panes) {
		if (wp->fd == -1)
			continue;
		h->ptys[i].id = wp->id;
		h->ptys[i].pid = wp->pid;
		h->ptys[i++].fd = wp->fd;
	}
	if (restart_state_encode(&buf, &cause) != 0) {
		restart_error(channel, cause);
		_exit(1);
	}
	if (restart_write(checkpoint, h, restart_header_size(n)) != 0 ||
	    restart_write(checkpoint, ibuf_data(buf), ibuf_size(buf)) != 0 ||
	    fcntl(checkpoint, F_ADD_SEALS, RESTART_SEALS) == -1) {
		restart_error(channel, strerror(errno));
		_exit(1);
	}
	ibuf_free(buf);
	free(h);
}

/* Only the handoff set may survive exec. In particular do not leak the old
 * libevent loop, client stdio, or an extra reference to the notify socket. */
static int
restart_exec(int binary, char mode, int listener, int checkpoint, int channel,
    int previous, int reply)
{
	struct window_pane *wp;
	char spec[128];
	char *argv[] = { "tmux", RESTART_FLAG, spec, "-D", "-S",
	    (char *)socket_path, "-f", _PATH_DEVNULL, NULL };
	int keep[] = { listener, checkpoint, channel, previous, reply };
	size_t i;

	snprintf(spec, sizeof spec, "%c:%d:%d:%d:%d:%d", mode, listener,
	    checkpoint, channel, previous, reply);
	if (syscall(SYS_close_range, 3U, ~0U, CLOSE_RANGE_CLOEXEC) != 0)
		return (-1);
	for (i = 0; i < nitems(keep); i++) {
		if (keep[i] != -1 && fcntl(keep[i], F_SETFD, 0) == -1)
			return (-1);
	}
	if (mode != 'R') {
		RB_FOREACH(wp, window_pane_tree, &all_window_panes) {
			if (wp->fd != -1 && fcntl(wp->fd, F_SETFD, 0) == -1)
				return (-1);
		}
	} else {
		const struct restart_header *h;
		size_t len;
		char *cause;

		if (restart_map(&h, &len, &cause) != 0)
			return (-1);
		for (i = 0; i < h->count; i++) {
			if (fcntl(h->ptys[i].fd, F_SETFD, 0) == -1)
				return (-1);
		}
		munmap((void *)h, len);
	}
	return (fexecve(binary, argv, environ));
}

/* The old server continues on a failed exec. Remember the precise set of
 * inheritable descriptors so even this failure leaves it as we found it. */
static int
restart_save_fds(int **fds, size_t *count)
{
	FILE *status;
	char line[256];
	int fd, flags, capacity = 0;

	/* FDSize is the allocated Linux descriptor table size, including
	 * holes. Unlike RLIMIT_NOFILE it also covers descriptors above a
	 * lowered limit. No directory enumeration or multi-million-FD scan. */
	status = fopen("/proc/self/status", "r");
	if (status == NULL)
		return (-1);
	while (fgets(line, sizeof line, status) != NULL) {
		if (sscanf(line, "FDSize: %d", &capacity) == 1)
			break;
	}
	fclose(status);
	if (capacity < 3) {
		errno = EINVAL;
		return (-1);
	}
	for (fd = 3; fd < capacity; fd++) {
		flags = fcntl(fd, F_GETFD);
		if (flags == -1) {
			if (errno == EBADF)
				continue;
			return (-1);
		}
		if (~flags & FD_CLOEXEC) {
			*fds = xreallocarray(*fds, *count + 1, sizeof **fds);
			(*fds)[(*count)++] = fd;
		}
	}
	return (0);
}

/* The original server is blocked inside one command, with the original
 * snapshot still live. The child never runs its event loop during rehearsal. */
static int
restart_probe(int binary, int checkpoint, int *channel, pid_t *child,
    char **cause)
{
	int pair[2], status;
	char buf[512];
	struct pollfd pfd;
	pid_t pid;
	ssize_t n;
	int64_t deadline, left;

	if (socketpair(AF_UNIX, SOCK_SEQPACKET|SOCK_CLOEXEC, 0, pair) != 0) {
		xasprintf(cause, "socketpair: %s", strerror(errno));
		return (-1);
	}
	pid = fork();
	if (pid == -1) {
		xasprintf(cause, "fork: %s", strerror(errno));
		close(pair[0]);
		close(pair[1]);
		return (-1);
	}
	if (pid == 0) {
		int pad1, pad2;

		close(pair[0]);
		proc_clear_signals(server_proc, 1);
		restart_encode(checkpoint, pair[1]);
		/* Match the adopting image's FD pressure without exposing the
		 * command peer or previous executable to the rehearsal. */
		pad1 = dup(checkpoint);
		pad2 = dup(checkpoint);
		if (pad1 != -1 && pad2 != -1)
			restart_exec(binary, 'P', server_listener(), checkpoint,
			    pair[1], pad1, pad2);
		restart_error(pair[1], strerror(errno));
		_exit(1);
	}
	close(pair[1]);
	pfd.fd = pair[0];
	pfd.events = POLLIN;
	deadline = get_timer() + RESTART_TIMEOUT;
	for (;;) {
		left = deadline - (int64_t)get_timer();
		if (left <= 0) {
			n = 0;
			break;
		}
		n = poll(&pfd, 1, left);
		if (n != -1 || errno != EINTR)
			break;
	}
	if (n > 0) {
		n = recv(pair[0], buf, sizeof buf - 1, MSG_DONTWAIT);
		if (n == sizeof RESTART_READY &&
		    memcmp(buf, RESTART_READY, sizeof RESTART_READY) == 0) {
			*channel = pair[0];
			*child = pid;
			return (0);
		}
		if (n > 0) {
			buf[n] = '\0';
			xasprintf(cause, "restart rehearsal: %s", buf);
		} else
			xasprintf(cause, "candidate did not confirm full restore");
	} else
		xasprintf(cause, "restart rehearsal timed out or failed");
	close(pair[0]);
	/* SIGCHLD is dispatched by the event loop, not an async reaper. */
	kill(pid, SIGKILL);
	while (waitpid(pid, &status, 0) == -1 && errno == EINTR)
		continue;
	return (-1);
}

/* Re-exec must use the existing named listener, never bind a new one. */
static int
restart_listener_valid(int fd)
{
	struct sockaddr_un sa;
	socklen_t len = sizeof sa;
	int accepting = 0;
	socklen_t size = sizeof accepting;

	memset(&sa, 0, sizeof sa);
	return (getsockname(fd, (struct sockaddr *)&sa, &len) == 0 &&
	    len <= sizeof sa && sa.sun_family == AF_UNIX &&
	    sa.sun_path[0] == '/' && sa.sun_path[sizeof sa.sun_path - 1] == '\0' &&
	    strcmp(sa.sun_path, socket_path) == 0 &&
	    getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &accepting, &size) == 0 &&
	    accepting != 0);
}

static int
restart_busy(struct cmdq_item *item, int check, char **cause)
{
	struct client *c, *request = cmdq_get_client(item);
	struct window_pane *wp;

	if (!cfg_finished || request == NULL || request->session != NULL ||
	    (request->flags & (CLIENT_CONTROL|CLIENT_ATTACHED)) ||
	    proc_get_peer_uid(request->peer) != getuid() ||
	    !cmdq_restart_ready(item)) {
		xasprintf(cause, "run restart-server alone as the server owner");
		return (-1);
	}
	TAILQ_FOREACH(c, &clients, entry) {
		if (c != request && (!check || c->session == NULL)) {
			xasprintf(cause, "detach clients and finish other commands first");
			return (-1);
		}
	}
	if (!restart_listener_valid(server_listener())) {
		xasprintf(cause, "restart requires an absolute named listening socket");
		return (-1);
	}
	if (!server_acl_default() || !job_list_empty() || !cmd_wait_for_empty()) {
		xasprintf(cause, "custom ACL, tmux job or wait-for channel active");
		return (-1);
	}
	RB_FOREACH(wp, window_pane_tree, &all_window_panes) {
		if (wp->fd == -1 && wp->pid > 0 &&
		    (~wp->flags & PANE_STATUSREADY)) {
			xasprintf(cause, "pane %%%u awaiting child status", wp->id);
			return (-1);
		}
		/* No PTY exists to receive queued sizes on empty/dead panes. */
		if (wp->fd != -1 && !TAILQ_EMPTY(&wp->resize_queue)) {
			xasprintf(cause, "pane %%%u has pending resizes", wp->id);
			return (-1);
		}
		if (wp->pipe_fd != -1 || wp->wait_item != NULL ||
		    wp->editor != NULL || wp->prompt != NULL) {
			xasprintf(cause, "pane %%%u has a pipe, waiter, editor or prompt", wp->id);
			return (-1);
		}
	}
	return (0);
}

int
server_restart_start(struct cmdq_item *item, const char *path, int check,
    char **cause)
{
	struct client *request = cmdq_get_client(item);
	struct stat sb;
	pid_t child;
	int binary = -1, checkpoint = -1, previous = -1, channel, status;
	int result = -1, *fds = NULL, saved_errno;
	size_t i, count = 0;
	sigset_t mask;
	const int managed[] = { SIGINT, SIGHUP, SIGCHLD, SIGCONT, SIGTERM,
	    SIGUSR1, SIGUSR2, SIGWINCH };

	if (restart_busy(item, check, cause) != 0)
		return (-1);
	if (path == NULL)
		path = "/proc/self/exe";
	if (*path != '/') {
		xasprintf(cause, "restart binary must be an absolute path");
		return (-1);
	}
	binary = open(path, O_RDONLY|O_CLOEXEC|O_NONBLOCK);
	if (binary == -1 || fstat(binary, &sb) == -1) {
		xasprintf(cause, "cannot open candidate: %s", strerror(errno));
		goto out;
	}
	if (!S_ISREG(sb.st_mode) || (sb.st_uid != getuid() && sb.st_uid != 0) ||
	    (sb.st_mode & (S_ISUID|S_ISGID|S_IWOTH|S_IWGRP))) {
		xasprintf(cause, "unsafe restart binary ownership or permissions");
		goto out;
	}
	previous = open("/proc/self/exe", O_RDONLY|O_CLOEXEC);
	checkpoint = memfd_create("tmux-restart", MFD_ALLOW_SEALING|MFD_CLOEXEC);
	if (previous == -1 || checkpoint == -1) {
		xasprintf(cause, "cannot prepare restart: %s", strerror(errno));
		goto out;
	}
	/* Keep signals pending across exec until the new handlers and graph
	 * exist. Signals already delivered to libevent are not pending, so
	 * the new image also runs a synchronous waitpid sweep. */
	sigemptyset(&mask);
	for (i = 0; i < nitems(managed); i++)
		sigaddset(&mask, managed[i]);
	if (sigprocmask(SIG_BLOCK, &mask, &original_mask) != 0) {
		xasprintf(cause, "blocking signals: %s", strerror(errno));
		goto out;
	}
	if (restart_probe(binary, checkpoint, &channel, &child, cause) != 0)
		goto unmask;
	if (check)
		result = 0;
	else if (restart_save_fds(&fds, &count) != 0)
		xasprintf(cause, "enumerating descriptors: %s", strerror(errno));
	else {
		prompt_save_history();
		restart_exec(binary, 'A', server_listener(), checkpoint, channel,
		    previous, proc_peer_fd(request->peer));
		saved_errno = errno;
		if (syscall(SYS_close_range, 3U, ~0U, CLOSE_RANGE_CLOEXEC) == 0) {
			for (i = 0; i < count; i++)
				fcntl(fds[i], F_SETFD, 0);
		}
		xasprintf(cause, "cannot execute candidate: %s", strerror(saved_errno));
	}
	free(fds);
	/* The rehearsal never dispatched events. Reap only this uncollected
	 * child, including when it was stopped while waiting for commit. */
	kill(child, SIGKILL);
	close(channel);
	while (waitpid(child, &status, 0) == -1 && errno == EINTR)
		continue;
unmask:
	sigprocmask(SIG_SETMASK, &original_mask, NULL);
out:
	if (previous != -1)
		close(previous);
	if (binary != -1)
		close(binary);
	if (checkpoint != -1)
		close(checkpoint);
	return (result);
}

static int
restart_rebuild(char **cause)
{
	const struct restart_header *h;
	struct restart_state *state = NULL;
	struct window_pane *wp;
	size_t len, offset, i;
	int rc = -1;

	if (!restart_listener_valid(listen_fd)) {
		xasprintf(cause, "restart listener mismatch");
		return (-1);
	}
	if (restart_map(&h, &len, cause) != 0)
		return (-1);
	original_mask = h->mask;
	offset = restart_header_size(h->count);
	if (restart_state_decode((const char *)h + offset, len - offset,
	    &state, cause) != 0)
		goto out;
	if (restart_state_descriptor_count(state) != h->count) {
		xasprintf(cause, "pane descriptor count mismatch");
		goto out;
	}
	if (restart_state_apply(state, restart_lookup, (void *)h, cause) != 0)
		goto out;
	/* The probe may register events but must never deliver a resize.
	 * Refuse snapshots whose reconstruction would change geometry. */
	RB_FOREACH(wp, window_pane_tree, &all_window_panes) {
		if (!TAILQ_EMPTY(&wp->resize_queue)) {
			xasprintf(cause, "pane %%%u would change size", wp->id);
			goto out;
		}
		if (wp->fd != -1 && window_pane_restart_enable_event(wp, cause) != 0)
			goto out;
	}
	for (i = 0; i < h->count; i++)
		close(h->ptys[i].fd);
	rc = 0;
out:
	restart_state_free(state);
	munmap((void *)h, len);
	return (rc);
}

/* Sole writer for the requesting CLI after exec. Report success only after
 * adoption, not merely after the old server has decided to try. */
static void
restart_reply(void)
{
	struct imsgbuf ibuf;
	struct {
		int status;
		char reason[80];
	} msg = { 1, "candidate restore failed; original server restored" };

	if (imsgbuf_init(&ibuf, reply_fd) != -1) {
		if (role == 'R')
			imsg_compose(&ibuf, MSG_EXIT, PROTOCOL_VERSION, -1,
			    -1, &msg, sizeof msg);
		else
			imsg_compose(&ibuf, MSG_EXIT, PROTOCOL_VERSION, -1,
			    -1, NULL, 0);
		imsgbuf_flush(&ibuf);
		imsgbuf_clear(&ibuf);
	}
	close(reply_fd);
}

static void
restart_standby(void)
{
	char buf[32];
	ssize_t n;
	sigset_t set;
	int sig;

	close(old_fd);
	close(reply_fd);
	if (send(notify_fd, RESTART_READY, sizeof RESTART_READY, MSG_NOSIGNAL) == -1)
		_exit(1);
	do {
		n = recv(notify_fd, buf, sizeof buf, 0);
	} while (n == -1 && errno == EINTR);
	if (n != 0)
		_exit(0);
	/* Unexpected loss of the server between preflight and commit. Never
	 * consume a byte automatically under a different server identity. */
	close(notify_fd);
	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	sigprocmask(SIG_BLOCK, &set, NULL);
	prctl(PR_SET_NAME, "tmux-standby");
	if (sigwait(&set, &sig) != 0)
		_exit(1);
}

void
server_restart_restore(int listening)
{
	char *cause = NULL;

	if (!listening || restart_rebuild(&cause) != 0) {
		if (role == 'P')
			restart_error(notify_fd, cause);
		else if (role == 'A')
			restart_exec(old_fd, 'R', listen_fd, state_fd, notify_fd,
			    old_fd, reply_fd);
		_exit(1);
	}
	close(state_fd);
	if (role == 'P')
		restart_standby();
}

void
server_restart_ready(void)
{
	if (role != 'P') {
		close(old_fd);
		restart_error(notify_fd, "adopted");
		close(notify_fd);
		restart_reply();
	}
	listen_fd = -1;
	sigprocmask(SIG_SETMASK, &original_mask, NULL);
}
#else
int server_restart_parse(__unused int argc, __unused char **argv) { return (0); }
int server_restart_listener(void) { return (-1); }
void server_restart_restore(__unused int active) { fatalx("restart not supported"); }
void server_restart_ready(void) { fatalx("restart not supported"); }
int
server_restart_start(__unused struct cmdq_item *item, __unused const char *path,
    __unused int check, char **cause)
{
	xasprintf(cause, "restart-server requires Linux");
	return (-1);
}
#endif

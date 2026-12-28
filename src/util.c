// util.c: memory, growable buffers, durable file writes and lock files.
#include "craft.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Files to remove if we stop early. Fixed storage, because a signal handler walks it.
static char doomed[8][1100];

static void forget_all(void) {
    for (int i = 0; i < 8; i++)
        if (doomed[i][0]) {
            unlink(doomed[i]);
            doomed[i][0] = 0;
        }
}

static void on_signal(int s) {
    forget_all();
    signal(s, SIG_DFL);
    raise(s);
}

void doom(const char *path) {
    static bool ready;
    if (!ready) {
        ready = true;
        atexit(forget_all);
        signal(SIGINT, on_signal);
        signal(SIGTERM, on_signal);
        signal(SIGHUP, on_signal);
    }
    for (int i = 0; i < 8; i++)
        if (!doomed[i][0]) {
            snprintf(doomed[i] + 1, sizeof doomed[i] - 1, "%s", path + 1);
            doomed[i][0] = path[0];
            return;
        }
    die("too many temporary files");
}

void temp_done(const char *path) {
    for (int i = 0; i < 8; i++)
        if (!strcmp(doomed[i], path)) doomed[i][0] = 0;
}

void die(const char *fmt, ...) {
    va_list ap;
    fflush(stdout);
    fputs("craft: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

void warn(const char *fmt, ...) {
    va_list ap;
    fputs("warning: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) die("out of memory");
    return q;
}

void *xmalloc(size_t n) { return xrealloc(NULL, n); }

char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    return memcpy(xmalloc(n), s, n);
}

char *xfmt(const char *fmt, ...) {
    va_list ap;
    char *s;
    va_start(ap, fmt);
    int n = vasprintf(&s, fmt, ap);
    va_end(ap);
    if (n < 0) die("out of memory");
    return s;
}

void buf_add(Buf *b, const void *p, size_t n) {
    if (b->len + n + 1 > b->cap || !b->p) {
        size_t cap = b->cap * 2 > b->len + n + 1 ? b->cap * 2 : b->len + n + 1;
        b->p = xrealloc(b->p, cap);
        b->cap = cap;
    }
    if (n && p) memcpy(b->p + b->len, p, n);
    b->len += n;
    b->p[b->len] = 0;
}

void buf_str(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }

void buf_fmt(Buf *b, const char *fmt, ...) {
    va_list ap;
    char *s;
    va_start(ap, fmt);
    int n = vasprintf(&s, fmt, ap);
    va_end(ap);
    if (n < 0) die("out of memory");
    buf_add(b, s, (size_t)n);
    free(s);
}

void buf_free(Buf *b) {
    free(b->p);
    *b = (Buf){0};
}

void strs_add(Strs *s, const char *str) {
    GROW(s->v, s->n, s->cap);
    s->v[s->n++] = xstrdup(str);
}

static int by_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

void strs_sort(Strs *s) {
    if (s->n) qsort(s->v, s->n, sizeof *s->v, by_str);
}

void strs_free(Strs *s) {
    for (size_t i = 0; i < s->n; i++) free(s->v[i]);
    free(s->v);
    *s = (Strs){0};
}

// The crash test runs each command again and again, stopping it dead at the 1st, 2nd, 3rd... call.
void fault(void) {
#ifdef CRAFT_FAULTS
    static long at = -1, n;
    if (at < 0) {
        const char *e = getenv("CRAFT_CRASH_AT");
        at = e ? atol(e) : 0;
    }
    if (at && ++n == at) _exit(99);
#endif
}

bool read_file(const char *path, Buf *out) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT || errno == ENOTDIR) return false;
        die("cannot open %s: %s", path, strerror(errno));
    }
    struct stat st;
    if (fstat(fd, &st) || S_ISDIR(st.st_mode)) {
        close(fd);
        if (S_ISDIR(st.st_mode)) return false;
        die("cannot read %s", path);
    }
    out->len = 0;
    buf_add(out, NULL, (size_t)st.st_size + 1); // room to notice a file that grew
    out->len = 0;
    for (;;) {
        if (out->len + 1 >= out->cap) {
            size_t n = out->len;
            buf_add(out, NULL, out->cap);
            out->len = n;
        }
        ssize_t r = read(fd, out->p + out->len, out->cap - out->len - 1);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) die("cannot read %s: %s", path, strerror(errno));
        if (!r) break;
        out->len += (size_t)r;
    }
    out->p[out->len] = 0;
    close(fd);
    return true;
}

void write_all(int fd, const void *p, size_t n) {
    fault();
    for (const char *s = p; n;) {
        ssize_t w = write(fd, s, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) die("write failed: %s", strerror(errno));
        s += w;
        n -= (size_t)w;
    }
}

// On macOS, fsync only hands the data to the drive, which may still hold it in memory. F_FULLFSYNC waits for it.
void sync_fd(int fd) {
    fault();
#ifdef F_FULLFSYNC
    if (fcntl(fd, F_FULLFSYNC) == 0) return;
#endif
    if (fsync(fd)) die("fsync failed: %s", strerror(errno));
}

void sync_dir_of(const char *path) {
    char d[1100];
    snprintf(d, sizeof d, "%s", path);
    char *s = strrchr(d, '/');
    if (s)
        *s = 0;
    else
        strcpy(d, ".");
    int fd = open(d, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        fsync(fd);
        close(fd);
    } // some file systems cannot sync a directory
}

void make_parents(const char *path) {
    char d[1100];
    snprintf(d, sizeof d, "%s", path);
    for (char *s = d + 1; (s = strchr(s, '/')); s++) {
        *s = 0;
        if (mkdir(d, 0777) && errno != EEXIST) die("cannot create %s: %s", d, strerror(errno));
        *s = '/';
    }
}

void remove_file(const char *path) {
    fault();
    if (unlink(path) && errno != ENOENT && errno != ENOTDIR)
        die("cannot remove %s: %s", path, strerror(errno));
}

void remove_tree(const char *path, bool top) { // as much as it can, and never through a link
    struct stat st;
    Strs in = {0};
    if (top && (lstat(path, &st) || !S_ISDIR(st.st_mode))) {
        unlink(path);
        return;
    }
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d));)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) strs_add(&in, e->d_name);
    if (d) closedir(d);
    for (size_t i = 0; i < in.n; i++) {
        char *p = xfmt("%s/%s", path, in.v[i]);
        remove_tree(p, true);
        free(p);
    }
    strs_free(&in);
    if (top) rmdir(path);
}

void rename_file(const char *from, const char *to) {
    fault();
    if (rename(from, to)) die("cannot rename %s to %s: %s", from, to, strerror(errno));
    temp_done(from);
}

int temp_file(char *path) {
    int fd = mkstemp(path);
    if (fd < 0) die("cannot create %s: %s", path, strerror(errno));
    doom(path);
    return fd;
}

void lock_take(Lock *l, const char *path) {
    snprintf(l->path, sizeof l->path, "%s", path);
    snprintf(l->lock, sizeof l->lock, "%s.lock", l->path);
    make_parents(l->lock);
    fault();
    l->fd = open(l->lock, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0666);
    if (l->fd < 0 && errno == EEXIST)
        die("%s exists. Another command may be running.\nIf none is, an earlier one was stopped: remove that "
            "file and try again.",
            l->lock);
    if (l->fd < 0) die("cannot create %s: %s", l->lock, strerror(errno));
    doom(l->lock);
}

void lock_commit(Lock *l, const void *data, size_t n) {
    write_all(l->fd, data, n);
    sync_fd(l->fd);
    close(l->fd);
    rename_file(l->lock, l->path);
    sync_dir_of(l->path);
}

void lock_drop(Lock *l) {
    close(l->fd);
    unlink(l->lock);
    temp_done(l->lock);
}

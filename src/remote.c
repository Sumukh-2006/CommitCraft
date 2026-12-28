// remote.c: clone, fetch and push over HTTP, speaking Git's own protocol (version 2 to fetch).
#include "craft.h"
#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

typedef size_t (*Sink)(char *, size_t, size_t, void *);

static size_t to_buf(char *p, size_t a, size_t n, void *v) {
    buf_add(v, p, a * n);
    return a * n;
}

static char *host_of(const char *u) { // with its port
    const char *h = strstr(u, "://");
    h = h ? h + 3 : u;
    return xfmt("%.*s", (int)strcspn(h, "/"), h);
}

// CRAFT_TOKEN is sent only over HTTPS (or to this machine), and only to the host that the user named: the
// first one we talk to. curl drops it when it follows a redirect elsewhere, and we must not send it there
// afterwards.
static bool token_ok(const char *u) {
    static char *named;
    char *h = host_of(u);
    if (!named) named = xstrdup(h);
    size_t n = strcspn(h, ":");
    bool here = n == 9 && (!strncmp(h, "127.0.0.1", 9) || !strncmp(h, "localhost", 9));
    bool ok = !strcasecmp(h, named) && (!strncmp(u, "https:", 6) || here);
    free(h);
    return ok;
}

static void request(char **url, const char *path, const char *type, const Buf *body, bool v2, Sink sink,
                    void *ctx) {
    static bool up;
    if (!up) {
        up = true;
        curl_global_init(CURL_GLOBAL_DEFAULT);
    }
    CURL *c = curl_easy_init();
    struct curl_slist *h = NULL;
    char err[CURL_ERROR_SIZE] = "", *full = xfmt("%s%s", *url, path);
    long code = 0;
    const char *token = getenv("CRAFT_TOKEN");
    if (!c) die("cannot start curl");
    curl_easy_setopt(c, CURLOPT_URL, full);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, err);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "git/2.0 (craft)");
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, strncmp(*url, "https:", 6) ? "http,https" : "https");
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 120L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, sink);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, ctx);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    bool trusted = token_ok(*url);
    if (token && *token && trusted) {
        curl_easy_setopt(c, CURLOPT_USERNAME, "x-access-token");
        curl_easy_setopt(c, CURLOPT_PASSWORD, token);
    }
    if (v2) h = curl_slist_append(h, "Git-Protocol: version=2");
    if (body) {
        char *t = xfmt("Content-Type: application/x-git-%s-request", type),
             *a = xfmt("Accept: application/x-git-%s-result", type);
        h = curl_slist_append(h, t);
        h = curl_slist_append(h, a);
        h = curl_slist_append(h, "Expect:");
        free(t);
        free(a);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body->p);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body->len);
    } else {
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    }
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    CURLcode r = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    if ((code == 401 || code == 403) && token && *token && !trusted)
        die("%s needs you to sign in (HTTP %ld), but CRAFT_TOKEN was not sent there.\nIt goes only over "
            "HTTPS, and only to the host in the address you gave.",
            *url, code);
    if (code == 401 || code == 403)
        die("%s needs you to sign in (HTTP %ld).\nPut an access token in CRAFT_TOKEN. If the address is "
            "misspelled, GitHub says this too.",
            *url, code);
    if (code == 404) die("there is no repository at %s", *url);
    if (r != CURLE_OK) die("cannot reach %s: %s", *url, *err ? err : curl_easy_strerror(r));
    if (!body) { // the repository moved: keep using the new address
        char *at = NULL;
        curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &at);
        size_t n = at ? strlen(at) : 0, k = strlen(path);
        if (n > k && !strcmp(at + n - k, path) && strcmp(at, full)) {
            char *u = xfmt("%.*s", (int)(n - k), at);
            free(*url);
            *url = u;
        }
    }
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    free(full);
}

// Messages are packets: four hex digits of length, then data. 0000, 0001 and 0002 are markers.
static void pkt(Buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>

static void pkt(Buf *b, const char *fmt, ...) {
    va_list ap;
    char *s;
    va_start(ap, fmt);
    int n = vasprintf(&s, fmt, ap);
    va_end(ap);
    if (n < 0) die("out of memory");
    buf_fmt(b, "%04x", n + 4);
    buf_add(b, s, (size_t)n);
    free(s);
}

static int pkt_len(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        int d = c >= '0' && c <= '9'   ? c - '0'
                : c >= 'a' && c <= 'f' ? c - 'a' + 10
                : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                       : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

static bool pkt_next(const Buf *b, size_t *at, const char **p, size_t *n, int *mark) { // false at the end
    if (b->len - *at < 4) {
        if (b->len != *at) die("the server's answer was cut short");
        return false;
    }
    int k = pkt_len(b->p + *at);
    if (k < 0 || k == 3 || (size_t)(k > 4 ? k : 4) > b->len - *at)
        die("the server's answer makes no sense. Is this a Git repository?");
    *mark = k < 4 ? k : -1;
    *p = b->p + *at + 4;
    *n = k > 4 ? (size_t)k - 4 : 0;
    *at += k > 4 ? (size_t)k : 4;
    if (*n && (*p)[*n - 1] == '\n') --*n;
    return true;
}

typedef struct {
    char *name;
    Oid oid;
} Ref;

typedef struct {
    Ref *v;
    size_t n, cap;
    char *head;
} Refs;

static void list_refs(char **url, Refs *out) {
    Buf a = {0}, q = {0}, r = {0};
    const char *p;
    size_t n, at = 0;
    int mark;
    bool v2 = false;
    *out = (Refs){0};
    request(url, "/info/refs?service=git-upload-pack", NULL, NULL, true, to_buf, &a);
    if (a.len < 4) die("the server at %s gave no answer", *url);
    while (pkt_next(&a, &at, &p, &n, &mark)) {
        if (n == 9 && !memcmp(p, "version 2", 9)) v2 = true;
        if (n > 14 && !memcmp(p, "object-format=", 14) && strncmp(p + 14, "sha1", 4))
            die("this repository uses SHA-256 names, which are not supported");
    }
    if (!v2) die("%s does not speak version 2 of Git's protocol", *url);
    pkt(&q, "command=ls-refs\n");
    pkt(&q, "agent=craft\n");
    buf_str(&q, "0001");
    pkt(&q, "symrefs\n");
    pkt(&q, "ref-prefix HEAD\n");
    pkt(&q, "ref-prefix refs/heads/\n");
    pkt(&q, "ref-prefix refs/tags/\n");
    buf_str(&q, "0000");
    request(url, "/git-upload-pack", "upload-pack", &q, true, to_buf, &r);
    for (at = 0; pkt_next(&r, &at, &p, &n, &mark);) {
        Oid o;
        char name[300];
        if (mark >= 0) continue;
        if (n < 42 || !unhex(p, &o) || p[40] != ' ')
            die("the server sent a list of branches that makes no sense");
        const char *sp = memchr(p + 41, ' ', n - 41);
        size_t k = sp ? (size_t)(sp - p - 41) : n - 41;
        if (k >= sizeof name) continue;
        memcpy(name, p + 41, k);
        name[k] = 0;
        if (!strcmp(name, "HEAD")) {
            if (sp && n - 42 - k > 14 && !memcmp(sp + 1, "symref-target:", 14))
                out->head = xfmt("%.*s", (int)(n - 42 - k - 14), sp + 15);
        }
        if (strcmp(name, "HEAD") && (strncmp(name, "refs/", 5) || !ref_name_ok(name))) {
            warn("skipping a branch with an invalid name");
            continue;
        }
        GROW(out->v, out->n, out->cap);
        out->v[out->n++] = (Ref){xstrdup(name), o};
    }
    if (out->head && !ref_name_ok(out->head)) out->head = NULL;
    buf_free(&a);
    buf_free(&q);
    buf_free(&r);
}

// The pack can be large, so its packets go straight to disk as they arrive.
typedef struct {
    Buf in;
    int fd;
    bool pack, show;
    size_t got;
} Feed;

static size_t to_pack(char *p, size_t a, size_t n, void *v) {
    Feed *f = v;
    size_t at = 0;
    buf_add(&f->in, p, a * n);
    while (f->in.len - at >= 4) {
        int k = pkt_len(f->in.p + at);
        size_t full = k > 4 ? (size_t)k : 4;
        const char *d = f->in.p + at + 4;
        if (k < 0 || k == 3) die("the server's answer makes no sense");
        if (f->in.len - at < full) break;
        if (k > 4) {
            if (!f->pack) {
                if (k >= 12 && !memcmp(d, "packfile", 8))
                    f->pack = true;
                else if (k > 8 && !memcmp(d, "ERR ", 4))
                    die("the server said: %.*s", k - 8, d + 4);
            } else if (*d == 1) {
                write_all(f->fd, d + 1, full - 5);
                f->got += full - 5;
                if (f->show) {
                    fprintf(stderr, "\rReceiving: %.1f MB", (double)f->got / 1048576);
                }
            } else if (*d == 3)
                die("the server said: %.*s", k - 5, d + 1);
        }
        at += full;
    }
    memmove(f->in.p, f->in.p + at, f->in.len - at);
    f->in.len -= at;
    return a * n;
}

static void tips(const char *name, const Oid *o, void *v) {
    (void)name;
    oids_add(v, o);
}

static size_t receive(char **url, const Refs *r, bool quiet) {
    Oids want = {0}, have = {0}, past = {0};
    OidMap seen = {0};
    Buf q = {0};
    ref_each("refs/", tips, &have);
    for (size_t i = 0; i < r->n; i++)
        if (!odb_has(&r->v[i].oid) && map_put(&seen, &r->v[i].oid, 1)) oids_add(&want, &r->v[i].oid);
    size_t got = 0;
    if (want.n) {
        size_t k = 0;
        for (size_t i = 0; i < have.n; i++) {
            Oid o = have.v[i];
            Type t;
            Buf b = {0};
            if (odb_read(&o, &t, &b) && t == T_TAG) {
                peel(&o, T_NONE);
                odb_read(&o, &t, &b);
            }
            buf_free(&b);
            if (t == T_COMMIT) have.v[k++] = o;
        }
        have.n = k;
        history(have.v, have.n, NULL, 0, 512, false, &past);
        pkt(&q, "command=fetch");
        pkt(&q, "agent=craft");
        buf_str(&q, "0001");
        pkt(&q, "ofs-delta");
        pkt(&q, "no-progress");
        for (size_t i = 0; i < want.n; i++) pkt(&q, "want %s\n", hex(&want.v[i]));
        for (size_t i = 0; i < past.n; i++) pkt(&q, "have %s\n", hex(&past.v[i]));
        pkt(&q, "done\n");
        buf_str(&q, "0000");
        char tmp[] = ".git/objects/pack/tmp_pack_XXXXXX";
        make_parents(tmp);
        Feed f = {.fd = temp_file(tmp), .show = !quiet && isatty(2)};
        request(url, "/git-upload-pack", "upload-pack", &q, true, to_pack, &f);
        if (f.show) fputc('\n', stderr);
        if (!f.pack || f.in.len) die("the server stopped before sending everything");
        fchmod(f.fd, 0444);
        sync_fd(f.fd);
        close(f.fd);
        pack_install(tmp);
        got = f.got;
        buf_free(&f.in);
    }
    // Trust nothing until every commit, directory and file that the new names lead to is really here.
    Oids all = {0};
    PackItem *it;
    size_t n;
    for (size_t i = 0; i < r->n; i++) oids_add(&all, &r->v[i].oid);
    reachable(all.v, all.n, have.v, have.n, &it, &n);
    free(it);
    free(all.v);
    free(want.v);
    free(have.v);
    free(past.v);
    map_free(&seen);
    buf_free(&q);
    return got;
}

static char *clean_url(const char *u) {
    if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8))
        die("only http:// and https:// addresses work, for example https://github.com/user/repo");
    if (strpbrk(u, "?#\r\n")) die("that address has characters that do not belong in it");
    const char *h = strstr(u, "://") + 3;
    size_t host = strcspn(h, "/");
    if (memchr(h, '@', host)) die("do not put a password in the address. Use CRAFT_TOKEN.");
    char *s = xstrdup(u);
    size_t n = strlen(s);
    while (n && s[n - 1] == '/') s[--n] = 0;
    return s;
}

static int update(const Refs *r, const char *remote, bool quiet) {
    int moved = 0;
    for (size_t i = 0; i < r->n; i++) {
        const char *name = r->v[i].name;
        Oid was;
        char *to = NULL;
        if (!strncmp(name, "refs/heads/", 11))
            to = xfmt("refs/remotes/%s/%s", remote, name + 11);
        else if (!strncmp(name, "refs/tags/", 10))
            to = xstrdup(name);
        if (!to) continue;
        bool had = ref_read(to, &was);
        bool tag = to[5] == 't';
        if (!had || (!tag && !oid_eq(&was, &r->v[i].oid))) {
            Oid o = r->v[i].oid;
            if (!tag) peel(&o, T_COMMIT);
            ref_write(to, &r->v[i].oid, NULL, "fetch");
            moved++;
            if (!quiet) {
                if (had)
                    printf("  %.7s..%.7s  %s%s\n", hex(&was), hex(&r->v[i].oid), to + 13,
                           is_ancestor(&was, &o) ? "" : "  (history was rewritten)");
                else
                    printf("  new        %s\n", tag ? to + 5 : to + 13);
            }
        }
        free(to);
    }
    return moved;
}

static void clone_into(const char *address, const char *dir) {
    char *url = xstrdup(address); // follows redirects; the address that was asked for is the one to keep
    Refs r;
    list_refs(&url, &r);
    printf("Cloning into %s\n", dir);
    fflush(stdout);
    const char *b = r.head && !strncmp(r.head, "refs/heads/", 11) ? r.head + 11 : "main";
    repo_init(dir, b);
    if (chdir(dir)) die("cannot enter %s", dir);
    char *cfg =
        xfmt("[remote \"origin\"]\n\turl = %s\n\tfetch = +refs/heads/*:refs/remotes/origin/*\n[branch "
             "\"%s\"]\n\tremote = origin\n\tmerge = refs/heads/%s\n",
             address, b, b);
    if (strchr(b, '"')) die("that branch name is not supported");
    config_add(cfg);
    free(cfg);
    size_t got = receive(&url, &r, false);
    Buf p = {0};
    buf_str(&p, "# pack-refs with: \n"); // many branches arrive at once: write them as one file
    int branches = 0;
    Oid head = ZERO;
    Strs lines = {0};
    for (size_t i = 0; i < r.n; i++) {
        const char *s = r.v[i].name;
        char *l = NULL;
        if (!strcmp(s, "HEAD")) {
            if (!r.head) head = r.v[i].oid;
            continue;
        }
        if (!strncmp(s, "refs/heads/", 11)) {
            branches++;
            l = xfmt("refs/remotes/origin/%s %s\n", s + 11, hex(&r.v[i].oid));
            if (!strcmp(s + 11, b)) head = r.v[i].oid;
        } else if (!strncmp(s, "refs/tags/", 10))
            l = xfmt("%s %s\n", s, hex(&r.v[i].oid));
        if (l) strs_add(&lines, l);
        free(l);
    }
    strs_sort(&lines);
    for (size_t i = 0; i < lines.n; i++) {
        char *s = strchr(lines.v[i], ' ');
        buf_fmt(&p, "%.40s %.*s\n", s + 1, (int)(s - lines.v[i]), lines.v[i]);
    }
    Lock l;
    lock_take(&l, ".git/packed-refs");
    lock_commit(&l, p.p, p.len);
    if (is_zero(&head)) {
        puts("The repository is empty.");
        return;
    }
    peel(&head, T_COMMIT);
    Oid tree = head;
    peel(&tree, T_TREE);
    Index ix = {0};
    index_lock();
    checkout_tree(NULL, &tree, &ix, false);
    index_save(&ix);
    char *m = xfmt("clone: from %s", address);
    if (r.head) {
        char *h = xfmt("refs/heads/%s", b);
        ref_write(h, &head, NULL, m);
        char *t = xfmt("refs/remotes/origin/%s", b);
        ref_symbolic("refs/remotes/origin/HEAD", t, NULL);
    } else
        ref_write("HEAD", &head, NULL, m);
    signal(SIGPIPE, SIG_IGN); // the clone is complete, even if nobody reads this
    printf("Done: %zu files, %d branch%s, %.1f %s received\n", ix.n, branches, branches == 1 ? "" : "es",
           (double)got / (got < 1048576 ? 1024 : 1048576), got < 1048576 ? "KB" : "MB");
}

static volatile sig_atomic_t stopped;
static volatile pid_t worker;

static void pass_on(int s) {
    stopped = s;
    if (worker > 0) kill(worker, s);
}

// The work happens in a second process, so that whatever stops it, this one is still here to clean up. A
// signal handler could not remove a directory safely.
void http_clone(const char *address, const char *into) {
    static const int sigs[] = {SIGINT, SIGTERM, SIGHUP};
    char *url = clean_url(address), *dir;
    const char *base = strrchr(url, '/') + 1;
    size_t k = strlen(base);
    if (k > 4 && !strcmp(base + k - 4, ".git")) k -= 4;
    dir = into ? xstrdup(into) : xfmt("%.*s", (int)k, base);
    if (!into && !path_safe(dir)) die("cannot name a directory after that address. Give one yourself.");
    for (k = strlen(dir); k > 1 && dir[k - 1] == '/';) dir[--k] = 0;
    DIR *d = opendir(dir);
    int n = 0;
    while (d && readdir(d)) n++;
    if (d) closedir(d);
    if (n > 2 || (!d && !access(dir, F_OK))) die("%s already exists", dir);
    for (int i = 0; i < 3; i++)
        if (signal(sigs[i], pass_on) == SIG_IGN) signal(sigs[i], SIG_IGN);
    make_parents(dir);
    bool made = !mkdir(dir, 0777);
    if (!made && errno != EEXIST) die("cannot create %s: %s", dir, strerror(errno));
    char *g = xfmt("%s/.git", dir); // only one clone can create this, so what is in here is ours to remove
    if (mkdir(g, 0777)) die("cannot create %s: %s", g, strerror(errno));
    fflush(stdout);
    pid_t pid = fork();
    if (!pid) {
        for (int i = 0; i < 3; i++)
            if (signal(sigs[i], SIG_DFL) == SIG_IGN) signal(sigs[i], SIG_IGN);
        if (stopped) raise(stopped);
        clone_into(url, dir);
        exit(0);
    }
    int st = 1, err = errno;
    worker = pid;
    if (pid > 0 && stopped) kill(pid, stopped);
    while (pid > 0 && waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    worker = 0;
    if (pid > 0 && !st) return;
    remove_tree(dir, made);
    if (pid < 0) die("cannot start a process: %s", strerror(err));
    if (WIFSIGNALED(st)) {
        signal(WTERMSIG(st), SIG_DFL);
        raise(WTERMSIG(st));
    }
    exit(WEXITSTATUS(st) ? WEXITSTATUS(st) : 1);
}

static char *remote_url(const char *remote) {
    char *k = xfmt("remote.%s.url", remote), *u = config_get(k);
    free(k);
    if (!u) die("there is no remote called '%s'", remote);
    char *c = clean_url(u);
    free(u);
    return c;
}

void http_fetch(const char *remote, bool quiet) {
    char *url = remote_url(remote);
    Refs r;
    list_refs(&url, &r);
    receive(&url, &r, quiet);
    if (!update(&r, remote, quiet) && !quiet) puts("Already up to date.");
}

void http_push(const char *remote, const char *branch, bool force) {
    char *url = remote_url(remote), *ref = xfmt("refs/heads/%s", branch);
    Buf a = {0}, q = {0}, r = {0};
    Oid mine, theirs = ZERO;
    Oids have = {0};
    const char *p;
    size_t n, at = 0, count;
    int mark;
    PackItem *it;
    if (!ref_read(ref, &mine)) die("there is no branch called '%s'", branch);
    request(&url, "/info/refs?service=git-receive-pack", NULL, NULL, false, to_buf, &a);
    while (pkt_next(&a, &at, &p, &n, &mark)) {
        Oid o;
        if (mark >= 0 || n < 42 || *p == '#' || !unhex(p, &o)) continue;
        const char *z = memchr(p, 0, n);
        size_t k = (z ? (size_t)(z - p) : n) - 41;
        if (z && strstr(z + 1, "object-format=sha256"))
            die("this repository uses SHA-256 names, which are not supported");
        if (k == strlen(ref) && !memcmp(p + 41, ref, k)) theirs = o;
        if (!is_zero(&o) && odb_has(&o)) {
            Type t;
            Buf b = {0};
            odb_read(&o, &t, &b);
            buf_free(&b);
            if (t == T_COMMIT) oids_add(&have, &o);
        }
    }
    if (oid_eq(&theirs, &mine)) {
        puts("Everything is already there.");
        return;
    }
    if (!is_zero(&theirs) && !force && (!odb_has(&theirs) || !is_ancestor(&theirs, &mine)))
        die("%s has commits that you do not have. Pull first.", branch);
    reachable(&mine, 1, have.v, have.n, &it, &count);
    char tmp[] = ".git/objects/pack/tmp_pack_XXXXXX";
    make_parents(tmp);
    int fd = temp_file(tmp);
    Oid sum;
    size_t size = pack_write(it, count, fd, &sum, NULL, NULL);
    {
        char *cmd = xfmt("%s %s %s", hex(&theirs), hex(&mine), ref);
        const char *cap = " report-status ofs-delta agent=craft";
        size_t len = strlen(cmd) + 1 + strlen(cap);
        buf_fmt(&q, "%04zx", len + 4);
        buf_add(&q, cmd, strlen(cmd) + 1);
        buf_str(&q, cap);
        buf_str(&q, "0000");
        free(cmd);
    }
    void *m = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) die("cannot read the pack back");
    buf_add(&q, m, size);
    munmap(m, size);
    close(fd);
    unlink(tmp);
    temp_done(tmp);
    request(&url, "/git-receive-pack", "receive-pack", &q, false, to_buf, &r);
    bool ok = false;
    char want[320];
    snprintf(want, sizeof want, "ok %s", ref);
    for (at = 0; pkt_next(&r, &at, &p, &n, &mark);) {
        if (n >= 7 && !memcmp(p, "unpack ", 7) && !(n == 9 && !memcmp(p + 7, "ok", 2)))
            die("the server could not store it: %.*s", (int)n - 7, p + 7);
        if (n > 3 && !memcmp(p, "ng ", 3)) die("the server refused %.*s", (int)n - 3, p + 3);
        if (n == strlen(want) && !memcmp(p, want, n)) ok = true;
    }
    if (!ok) die("the server did not confirm the push");
    char *t = xfmt("refs/remotes/%s/%s", remote, branch);
    ref_write(t, &mine, NULL, "push");
    free(t);
    printf("Pushed %s: %zu objects, %.1f KB\n", branch, count, (double)size / 1024);
}

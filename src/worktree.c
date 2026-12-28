// worktree.c: the files you edit: spotting changes, .gitignore, and switching between snapshots.
#include "craft.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool file_blob(const char *path, uint32_t *mode, Oid *o, Buf *data, Stat *cached, bool store) {
    struct stat st;
    Buf own = {0};
    if (!data) data = &own;
    if (lstat(path, &st)) return false;
    data->len = 0;
    if (S_ISLNK(st.st_mode)) {
        char t[4096];
        ssize_t n = readlink(path, t, sizeof t);
        if (n < 0 || n == sizeof t) die("cannot read the link %s", path);
        buf_add(data, t, (size_t)n);
        *mode = 0120000;
    } else if (S_ISREG(st.st_mode)) {
        if (!read_file(path, data))
            return false; // stat came first: a later edit will look different, never the same
        *mode = st.st_mode & S_IXUSR ? 0100755 : 0100644;
    } else
        return false;
    if (cached) stat_fill(cached, &st);
    if (store)
        odb_write(T_BLOB, data->p, data->len, o);
    else
        hash_object(T_BLOB, data->p, data->len, o);
    buf_free(&own);
    return true;
}

State file_state(Index *ix, Entry *e) {
    struct stat st;
    Stat now;
    uint32_t mode;
    Oid o;
    if (lstat(e->path, &st)) return DELETED;
    if (e->mode == 0160000) return S_ISDIR(st.st_mode) ? SAME : DELETED;
    if (S_ISDIR(st.st_mode)) return DELETED;
    mode = S_ISLNK(st.st_mode) ? 0120000 : S_ISREG(st.st_mode) ? st.st_mode & S_IXUSR ? 0100755 : 0100644 : 0;
    if ((mode & 0170000) != (e->mode & 0170000)) return TYPECHANGE;
    if (mode != e->mode) return MODIFIED;
    stat_fill(&now, &st);
    bool racy = e->st.ms > ix->ts || (e->st.ms == ix->ts && e->st.mn >= ix->tn); // see index_save
    if (!racy && !memcmp(&now, &e->st, sizeof now)) return SAME;
    if (e->st.size && now.size != e->st.size) return MODIFIED;
    if (!file_blob(e->path, &mode, &o, NULL, NULL, false)) return DELETED;
    return oid_eq(&o, &e->oid) ? SAME : MODIFIED;
}

// ---- .gitignore
typedef struct {
    char *pat;
    bool no, dir, anchored;
} Rule;

typedef struct {
    char *at;
    Rule *r;
    size_t n, cap;
} Rules;

static Rules *files;
static size_t nfiles, cfiles;

static bool in_class(const char **pp, char c) { // [a-z], [!x], [[:digit:]]
    const char *p = *pp + 1;
    bool no = *p == '!' || *p == '^', hit = false;
    if (no) p++;
    for (bool first = true; *p && (*p != ']' || first); first = false) {
        if (*p == '[' && p[1] == ':') {
            const char *z = strstr(p, ":]");
            static const char *const k[] = {"alnum", "alpha", "digit", "lower",
                                            "upper", "space", "punct", "xdigit"};
            if (!z) return false;
            bool up = c >= 'A' && c <= 'Z', low = c >= 'a' && c <= 'z', dig = c >= '0' && c <= '9';
            const bool v[] = {up || low || dig,
                              up || low,
                              dig,
                              low,
                              up,
                              c == ' ' || (c >= 9 && c <= 13),
                              c > 32 && c < 127 && !up && !low && !dig,
                              dig || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')};
            for (int i = 0; i < 8; i++)
                if (strlen(k[i]) == (size_t)(z - p - 2) && !strncmp(k[i], p + 2, (size_t)(z - p - 2)))
                    hit |= v[i];
            p = z + 2;
            continue;
        }
        if (*p == '\\' && p[1]) p++;
        uint8_t lo = (uint8_t)*p++, hi = lo;
        if (*p == '-' && p[1] && p[1] != ']') {
            p++;
            if (*p == '\\' && p[1]) p++;
            hi = (uint8_t)*p++;
        }
        hit |= (uint8_t)c >= lo && (uint8_t)c <= hi;
    }
    if (*p != ']') return false;
    *pp = p + 1;
    return hit != no;
}

static bool glob(const char *start, const char *p, const char *s) {
    for (; *p;) {
        if (*p == '*') {
            const char *q = p;
            while (*q == '*') q++;
            bool deep = q - p == 2 && (p == start || p[-1] == '/') && (!*q || *q == '/');
            if (deep && !*q) return true; // "a/**"
            if (deep) {
                if (glob(start, q + 1, s)) return true;
                for (; *s; s++)
                    if (*s == '/' && glob(start, q + 1, s + 1)) return true;
                return false;
            } // "**/a"
            for (;; s++) {
                if (glob(start, q, s)) return true;
                if (!*s || *s == '/') return false;
            }
        }
        if (!*s) return false;
        if (*p == '?') {
            if (*s == '/') return false;
            p++;
        } else if (*p == '[') {
            if (*s == '/' || !in_class(&p, *s)) return false;
        } else {
            if (*p == '\\' && p[1]) p++;
            if (*p++ != *s) return false;
        }
        s++;
    }
    return !*s;
}

static Rules *rules(const char *file) {
    for (size_t i = 0; i < nfiles; i++)
        if (!strcmp(files[i].at, file)) return &files[i];
    Rules r = {.at = xstrdup(file)};
    Buf b = {0};
    struct stat st;
    if (!lstat(file, &st) && S_ISREG(st.st_mode) && read_file(file, &b))
        for (char *s = b.p, *e; s && *s; s = e) {
            e = strchr(s, '\n');
            if (e) *e++ = 0;
            size_t n = strlen(s);
            if (n && s[n - 1] == '\r') s[--n] = 0;
            while (n && s[n - 1] == ' ' && !(n > 1 && s[n - 2] == '\\')) s[--n] = 0;
            Rule k = {0};
            if (!*s || *s == '#') continue;
            if (*s == '!') {
                k.no = true;
                s++;
                n--;
            }
            if (n && s[n - 1] == '/') {
                k.dir = true;
                s[--n] = 0;
            }
            k.anchored = strchr(s, '/') != NULL;
            if (*s == '/') s++;
            if (!*s) continue;
            k.pat = xstrdup(s);
            GROW(r.r, r.n, r.cap);
            r.r[r.n++] = k;
        }
    buf_free(&b);
    GROW(files, nfiles, cfiles);
    files[nfiles++] = r;
    return &files[nfiles - 1];
}

static int judge(Rules *r, const char *rel, bool dir) { // 1 ignored, 0 kept, -1 no rule
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    for (size_t i = r->n; i-- > 0;) {
        Rule *k = &r->r[i];
        if ((!k->dir || dir) && glob(k->pat, k->pat, k->anchored ? rel : base)) return !k->no;
    }
    return -1;
}

static bool ignored_one(const char *path, bool dir) {
    char d[1100];
    int v;
    for (size_t n = strlen(path);;) { // the closest .gitignore wins
        while (n && path[n - 1] != '/') n--;
        snprintf(d, sizeof d, "%.*s.gitignore", (int)n, path);
        if ((v = judge(rules(d), path + n, dir)) >= 0) return v;
        if (!n) break;
        n--;
    }
    if ((v = judge(rules(".git/info/exclude"), path, dir)) >= 0) return v;
    static char *global;
    if (!global) {
        const char *h = getenv("HOME");
        global = config_get("core.excludesfile");
        if (global && !strncmp(global, "~/", 2) && h) global = xfmt("%s%s", h, global + 1);
        if (!global) global = xfmt("%s/.config/git/ignore", h ? h : "");
    }
    return judge(rules(global), path, dir) == 1;
}

bool ignored(const char *path, bool dir) { // a file inside an ignored directory is ignored too
    char p[1100];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p; (s = strchr(s, '/')); s++) {
        *s = 0;
        bool hit = ignored_one(p, true);
        *s = '/';
        if (hit) return true;
    }
    return ignored_one(path, dir);
}

static bool scan(Index *ix, Strs *out, bool collapse, const char *dir, int depth) {
    DIR *d = opendir(*dir ? dir : ".");
    struct dirent *e;
    Strs names = {0};
    bool any = false;
    struct stat st;
    if (!d || depth > 512) {
        if (d)
            closedir(d);
        else
            warn("cannot read %s", *dir ? dir : ".");
        return false;
    }
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && strcmp(e->d_name, ".git"))
            strs_add(&names, e->d_name);
    closedir(d);
    strs_sort(&names);
    for (size_t i = 0; i < names.n && !(any && !out); i++) {
        char *p = *dir ? xfmt("%s/%s", dir, names.v[i]) : xstrdup(names.v[i]);
        if (lstat(p, &st) || ignored_one(p, S_ISDIR(st.st_mode))) {
            free(p);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            bool known = index_has_dir(ix, p);
            char *g = xfmt("%s/.git", p);
            bool nested = !access(g, F_OK);
            free(g);
            if (index_find(ix, p, 0) && index_find(ix, p, 0)->mode == 0160000) {
            } else if (!known && nested) {
                any = true;
                if (out) {
                    char *s = xfmt("%s/", p);
                    strs_add(out, s);
                    free(s);
                }
            } else if (known || !collapse)
                any |= scan(ix, out, collapse, p, depth + 1);
            else if (scan(ix, NULL, false, p, depth + 1)) {
                any = true;
                if (out) {
                    char *s = xfmt("%s/", p);
                    strs_add(out, s);
                    free(s);
                }
            }
        } else if ((S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) && !index_find(ix, p, 0) &&
                   !index_find(ix, p, 1) && !index_find(ix, p, 2) && !index_find(ix, p, 3)) {
            any = true;
            if (out) strs_add(out, p);
        }
        free(p);
    }
    strs_free(&names);
    return any;
}

void untracked(Index *ix, Strs *out, bool collapse, const char *under) {
    if (!*under || !ignored(under, true)) scan(ix, out, collapse, under, 0);
    strs_sort(out);
}

// ---- switching
// Is every directory above this path a real directory? Following a link here could write outside the
// repository.
static bool parents_real(const char *path, char *bad) {
    struct stat st;
    snprintf(bad, 1100, "%s", path);
    for (char *s = bad; (s = strchr(s, '/')); s++) {
        *s = 0;
        if (lstat(bad, &st)) {
            *s = '/';
            return errno == ENOENT;
        }
        if (!S_ISDIR(st.st_mode)) return false;
        *s = '/';
    }
    return true;
}

void write_entry(const char *path, uint32_t mode, const Oid *o, Stat *cached) {
    char up[1100], tmp[1200];
    Buf b = {0};
    struct stat st;
    if (!path_safe(path)) die("refusing to write the unsafe path %s", path);
    if (!parents_real(path, up)) die("refusing to write %s: %s is not a directory", path, up);
    make_parents(path);
    if (mode == 0160000) {
        if (mkdir(path, 0777) && errno != EEXIST) die("cannot create %s", path);
        if (lstat(path, &st)) die("cannot read %s", path);
        stat_fill(cached, &st);
        return;
    }
    odb_need(o, T_BLOB, &b);
    if (mode == 0120000) {
        remove_file(path);
        fault();
        if (strlen(b.p) != b.len || symlink(b.p, path)) die("cannot create the link %s", path);
    } else { // write beside it, then swap: a reader sees the old file or the new one
        snprintf(tmp, sizeof tmp, "%s.craft-%ld", path, (long)getpid());
        int fd =
            open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, mode == 0100755 ? 0777 : 0666);
        if (fd < 0) die("cannot create %s: %s", tmp, strerror(errno));
        doom(tmp);
        write_all(fd, b.p, b.len);
        close(fd);
        rename_file(tmp, path);
    }
    if (lstat(path, &st)) die("cannot read %s", path);
    stat_fill(cached, &st);
    buf_free(&b);
}

static void remove_entry(const char *path) {
    char p[1100];
    if (!parents_real(path, p)) return;
    struct stat st;
    if (!lstat(path, &st) && S_ISDIR(st.st_mode))
        rmdir(path);
    else
        remove_file(path);
    snprintf(p, sizeof p, "%s", path);
    for (char *s; (s = strrchr(p, '/'));) {
        *s = 0;
        if (rmdir(p)) break;
    }
}

static bool dir_has_strangers(const char *dir, Index *ix,
                              const Changes *c) { // files that this switch would not remove
    DIR *d = opendir(dir);
    struct dirent *e;
    bool hit = false;
    struct stat st;
    while (d && !hit && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *p = xfmt("%s/%s", dir, e->d_name);
        if (!lstat(p, &st) && S_ISDIR(st.st_mode))
            hit = dir_has_strangers(p, ix, c);
        else {
            hit = true;
            for (size_t i = 0; i < c->n; i++)
                if (!c->v[i].bm && !strcmp(c->v[i].path, p)) hit = false;
        }
        free(p);
    }
    if (d) closedir(d);
    return hit;
}

void checkout_tree(const Oid *from, const Oid *to, Index *ix, bool force) {
    Changes c;
    Strs bad = {0};
    struct stat st;
    char up[1100];
    if (force) { // make index and files match `to`, whatever they hold now
        Index want;
        tree_to_index(to, &want);
        c = (Changes){0};
        for (size_t i = 0; i < ix->n; i++) {
            Entry *e = &ix->e[i];
            if (!index_find(&want, e->path, 0) && !(i && !strcmp(ix->e[i - 1].path, e->path))) {
                GROW(c.v, c.n, c.cap);
                c.v[c.n++] = (Change){.path = xstrdup(e->path), .am = e->mode, .a = e->oid};
            }
        }
        for (size_t i = 0; i < want.n; i++) {
            Entry *w = &want.e[i], *e = index_find(ix, w->path, 0);
            if (!e || e->mode != w->mode || !oid_eq(&e->oid, &w->oid) || file_state(ix, e) != SAME) {
                GROW(c.v, c.n, c.cap);
                c.v[c.n++] = (Change){.path = xstrdup(w->path), .bm = w->mode, .b = w->oid};
            }
        }
        index_free(&want);
    } else
        tree_diff(from, to, &c);
    for (size_t i = 0; i < c.n; i++)
        if (c.v[i].bm && !path_safe(c.v[i].path))
            die("this commit has a file name that is not safe to create: %s", c.v[i].path);
    for (size_t i = 0; i < c.n; i++)
        if (c.v[i].bm) { // "a" as a link and "a/b" as a file: only an attacker writes that
            snprintf(up, sizeof up, "%s", c.v[i].path);
            for (char *s; (s = strrchr(up, '/'));) {
                *s = 0;
                Change *x = change_find(&c, up);
                if (x && x->bm) die("this commit uses %s both as a file and as a directory", up);
            }
        }
    if (!force)
        for (size_t i = 0; i < c.n; i++) { // look at everything before touching anything
            Change *x = &c.v[i];
            Entry *e = index_find(ix, x->path, 0);
            bool ok;
            uint32_t mode;
            Oid o;
            if (e && x->bm && e->mode == x->bm && oid_eq(&e->oid, &x->b)) {
                x->am = x->bm;
                x->a = x->b;
                continue;
            } // already staged like that
            if (!e && !x->bm) {
                x->am = 0;
                continue;
            }
            if (x->am) {
                State s = e ? file_state(ix, e) : SAME;
                ok = e && e->mode == x->am && oid_eq(&e->oid, &x->a) && (s == SAME || s == DELETED);
                if (ok && s == DELETED && !lstat(x->path, &st)) ok = !dir_has_strangers(x->path, ix, &c);
            } else if (e)
                ok = false;
            else {
                ok = true;
                if (!parents_real(x->path, up)) {
                    ok = false;
                    for (size_t k = 0; k < c.n; k++)
                        if (!c.v[k].bm && !strcmp(c.v[k].path, up)) ok = true;
                } else if (!lstat(x->path, &st))
                    ok = S_ISDIR(st.st_mode)
                             ? !dir_has_strangers(x->path, ix, &c)
                             : file_blob(x->path, &mode, &o, NULL, NULL, false) && oid_eq(&o, &x->b);
            }
            if (!ok) strs_add(&bad, x->path);
        }
    if (bad.n) {
        Buf m = {0};
        for (size_t i = 0; i < bad.n && i < 20; i++) buf_fmt(&m, "\n  %s", bad.v[i]);
        die("your changes to these files would be lost:%s\nCommit them or move them away first. Nothing was "
            "changed.",
            m.p);
    }
    for (size_t i = 0; i < c.n; i++)
        if (c.v[i].am && !c.v[i].bm) {
            remove_entry(c.v[i].path);
            index_del(ix, c.v[i].path);
        }
    for (size_t i = 0; i < c.n; i++) {
        Change *x = &c.v[i];
        Stat s;
        if (!x->bm || (x->am == x->bm && oid_eq(&x->a, &x->b) && !force)) continue;
        if (force && !lstat(x->path, &st) && S_ISDIR(st.st_mode) && x->bm != 0160000 && rmdir(x->path))
            die("%s is a directory with files in it. Move it away first.", x->path);
        write_entry(x->path, x->bm, &x->b, &s);
        index_put(ix, x->path, x->bm, &x->b, 0)->st = s;
    }
    changes_free(&c);
}

// ---- status
void status_print(Index *ix, bool brief, bool color) {
    Oid head;
    Index was = {0};
    Strs un = {0}, clash = {0};
    if (ref_read("HEAD", &head)) {
        peel(&head, T_TREE);
        tree_to_index(&head, &was);
    }

    typedef struct {
        char x, y;
        char *p;
    } Row;

    Row *rows = NULL;
    size_t n = 0, cap = 0;
    for (size_t i = 0, j = 0; i < was.n || j < ix->n;) {
        int c = i == was.n ? 1 : j == ix->n ? -1 : strcmp(was.e[i].path, ix->e[j].path);
        Row r = {' ', ' ', NULL};
        if (c < 0) {
            r.x = 'D';
            r.p = was.e[i].path;
            i++;
        } else {
            Entry *e = &ix->e[j], *w = c ? NULL : &was.e[i];
            r.p = e->path;
            if (e->stage) {
                int m = 0;
                for (; j < ix->n && !strcmp(ix->e[j].path, r.p); j++) m |= 1 << ix->e[j].stage;
                const char *k = m == 2    ? "DD"
                                : m == 4  ? "AU"
                                : m == 6  ? "UD"
                                : m == 8  ? "UA"
                                : m == 10 ? "DU"
                                : m == 12 ? "AA"
                                          : "UU";
                r.x = k[0];
                r.y = k[1];
                strs_add(&clash, r.p);
            } else {
                State s = file_state(ix, e);
                r.y = " MDT"[s];
                j++;
                r.x = !w                                                ? 'A'
                      : (w->mode & 0170000) != (e->mode & 0170000)      ? 'T'
                      : w->mode != e->mode || !oid_eq(&w->oid, &e->oid) ? 'M'
                                                                        : ' ';
            }
            if (!c) i++;
        }
        if (r.x != ' ' || r.y != ' ') {
            GROW(rows, n, cap);
            rows[n++] = r;
        }
    }
    untracked(ix, &un, true, "");
    const char *G = color ? "\033[32m" : "", *M = color ? "\033[31m" : "", *R = color ? "\033[0m" : "";
    if (brief) {
        for (size_t i = 0; i < n; i++) {
            char *q = quote(rows[i].p);
            bool sp = *q != '"' && strchr(q, ' ');
            printf("%s%c%s%c%s %s%s%s\n", G, rows[i].x, M, rows[i].y, R, sp ? "\"" : "", q, sp ? "\"" : "");
            free(q);
        }
        for (size_t i = 0; i < un.n; i++) {
            char *q = quote(un.v[i]);
            bool sp = *q != '"' && strchr(q, ' ');
            printf("%s??%s %s%s%s\n", M, R, sp ? "\"" : "", q, sp ? "\"" : "");
            free(q);
        }
    } else {
        char *b = head_branch();
        Oid h, up;
        bool born = ref_read("HEAD", &h);
        if (b)
            printf("On branch %s\n", b);
        else
            printf("Not on a branch. HEAD is at %.7s\n", hex(&h));
        if (b && born) {
            char *t = xfmt("refs/remotes/origin/%s", b);
            size_t x, y;
            if (ref_read(t, &up)) {
                ahead_behind(&h, &up, &x, &y);
                if (x || y)
                    printf("Compared with origin/%s: %zu ahead, %zu behind\n", b, x, y);
                else
                    printf("Up to date with origin/%s\n", b);
            }
            free(t);
        }
        if (!born) puts("No commits yet");
        if (ref_read("MERGE_HEAD", &h))
            puts(clash.n ? "Merging: fix the conflicts, add the files, then commit"
                         : "Merging: no conflicts left, so commit to finish");
        static const char *const word[] = {"M", "modified", "A", "new file",
                                           "D", "deleted",  "T", "type changed"};
        for (int side = 0; side < 3; side++) {
            bool first = true;
            for (size_t i = 0; i < n; i++) {
                bool uu = false;
                for (size_t k = 0; k < clash.n; k++) uu |= !strcmp(clash.v[k], rows[i].p);
                char c = side == 1 ? rows[i].x : rows[i].y;
                if (side == 0 ? !uu : uu || c == ' ') continue;
                if (first) {
                    puts(side == 0 ? "\nConflicts:" : side == 1 ? "\nReady to commit:" : "\nNot staged:");
                    first = false;
                }
                const char *w = "conflict";
                for (int k = 0; side && k < 8; k += 2)
                    if (*word[k] == c) w = word[k + 1];
                char *q = quote(rows[i].p);
                printf("  %s%-13s%s%s\n", side == 1 ? G : M, w, q, R);
                free(q);
            }
        }
        if (un.n) puts("\nNot tracked:");
        for (size_t i = 0; i < un.n; i++) {
            char *q = quote(un.v[i]);
            printf("  %s%s%s\n", M, q, R);
            free(q);
        }
        if (!n && !un.n) puts("Nothing to commit, and no changes");
        free(b);
    }
    free(rows);
    strs_free(&un);
    strs_free(&clash);
    index_free(&was);
}

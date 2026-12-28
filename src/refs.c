// refs.c: branches, tags, HEAD, their history (the reflog) and configuration.
#include "craft.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool ref_name_ok(const char *n) { // the rules of git check-ref-format
    size_t k = strlen(n);
    if (!k || k > 200 || n[0] == '/' || n[0] == '-' || n[k - 1] == '/' || n[k - 1] == '.' ||
        !strcmp(n, "@") || strstr(n, "..") || strstr(n, "//") || strstr(n, "@{") || strstr(n, "/.") ||
        n[0] == '.')
        return false;
    for (const char *s = n; *s; s++)
        if ((uint8_t)*s <= 32 || *s == 127 || strchr("~^:?*[\\", *s)) return false;
    for (const char *s = n; (s = strstr(s, ".lock")); s += 5)
        if (!s[5] || s[5] == '/') return false;
    return true;
}

static bool readable(const char *n) { return ref_name_ok(n) && (!strncmp(n, "refs/", 5) || !strchr(n, '/')); }

// packed-refs lists many refs in one file; a loose file with the same name wins.
static Buf packed;
static bool packed_read;

static const char *packed_line(const char *s, Oid *o, char *name, size_t cap) { // next ref, or NULL
    while (s && *s) {
        const char *nl = strchr(s, '\n'), *e = nl ? nl : s + strlen(s);
        if (*s != '#' && *s != '^' && e - s > 41 && s[40] == ' ' && unhex(s, o) &&
            (size_t)(e - s - 41) < cap) {
            memcpy(name, s + 41, (size_t)(e - s - 41));
            name[e - s - 41] = 0;
            return nl ? nl + 1 : e;
        }
        s = nl ? nl + 1 : NULL;
    }
    return NULL;
}

static void packed_load(void) {
    if (!packed_read) {
        packed_read = true;
        if (!read_file(".git/packed-refs", &packed)) buf_add(&packed, "", 0);
    }
}

static bool packed_get(const char *name, Oid *o) {
    char n[300];
    Oid x;
    packed_load();
    for (const char *s = packed.p; (s = packed_line(s, &x, n, sizeof n));)
        if (!strcmp(n, name)) {
            *o = x;
            return true;
        }
    return false;
}

static bool raw(const char *name, Oid *o, char **target) {
    Buf b = {0};
    bool ok = false;
    *target = NULL;
    if (!readable(name)) return false;
    char *p = xfmt(".git/%s", name);
    if (read_file(p, &b)) {
        if (!strncmp(b.p, "ref: ", 5)) {
            b.p[strcspn(b.p, "\r\n")] = 0;
            *target = xstrdup(b.p + 5);
            ok = true;
        } else if (b.len >= 40 && unhex(b.p, o))
            ok = true;
        else
            die("ref %s is damaged", name);
    } else
        ok = packed_get(name, o);
    free(p);
    buf_free(&b);
    return ok;
}

bool ref_read(const char *name, Oid *o) {
    char *cur = xstrdup(name), *t;
    bool ok;
    for (int i = 0; (ok = raw(cur, o, &t)) && t; i++) {
        free(cur);
        cur = t;
        if (i > 5) die("ref %s goes round in circles", name);
    }
    free(cur);
    return ok;
}

char *ref_target(const char *name) {
    Oid o;
    char *t;
    raw(name, &o, &t);
    return t;
}

static void log_line(const char *name, const Oid *old, const Oid *new, const char *msg) {
    char *who = ident_log(), *p = xfmt(".git/logs/%s", name), *l;
    int n = asprintf(&l, "%s %s %s\t%.*s\n", hex(old), hex(new), who, (int)strcspn(msg, "\n"), msg);
    make_parents(p);
    int fd = open(p, O_CREAT | O_APPEND | O_WRONLY | O_CLOEXEC, 0666);
    if (fd < 0 || n < 0) die("cannot write %s", p);
    write_all(fd, l, (size_t)n);
    close(fd);
    free(who);
    free(p);
    free(l);
}

struct clash {
    const char *name;
};

static void clash(const char *other, const Oid *o, void *v) {
    const char *n = ((struct clash *)v)->name;
    size_t a = strlen(n), b = strlen(other);
    (void)o;
    if ((a < b && !strncmp(n, other, a) && other[a] == '/') ||
        (b < a && !strncmp(n, other, b) && n[b] == '/'))
        die("%s cannot exist next to %s", n, other);
}

void ref_write(const char *name, const Oid *new, const Oid *old, const char *msg) {
    Lock l;
    char path[300], line[42];
    Oid now;
    char *t;
    if (!readable(name)) die("'%s' is not a valid name", name);
    snprintf(path, sizeof path, ".git/%s", name);
    odb_flush();
    lock_take(&l, path);
    bool had = raw(name, &now, &t) && !t;
    free(t);
    if (old && (is_zero(old) ? had : !had || !oid_eq(&now, old)))
        die(is_zero(old) ? "%s already exists"
                         : "%s changed while this command was running. Nothing was lost: try again.",
            name);
    if (!had && !strncmp(name, "refs/", 5)) ref_each("refs/", clash, &(struct clash){name});
    if (msg) {
        char *on = ref_target("HEAD");
        const Oid *was = had ? &now : &ZERO;
        if (strncmp(name, "refs/tags/", 10)) log_line(name, was, new, msg);
        if (on && !strcmp(on, name)) log_line("HEAD", was, new, msg);
        free(on);
    }
    struct stat st;
    if (!lstat(path, &st) && S_ISDIR(st.st_mode)) rmdir(path); // left behind by a deleted a/b
    snprintf(line, sizeof line, "%s\n", hex(new));
    lock_commit(&l, line, 41);
}

void ref_symbolic(const char *name, const char *target, const char *msg) {
    Lock l;
    char path[300];
    Oid a = {0}, b = {0};
    if (msg) {
        ref_read(name, &a);
        ref_read(target, &b);
    }
    snprintf(path, sizeof path, ".git/%s", name);
    lock_take(&l, path);
    char *line = xfmt("ref: %s\n", target);
    lock_commit(&l, line, strlen(line));
    free(line);
    if (msg && !is_zero(&b)) log_line(name, &a, &b, msg);
}

void ref_detach(const Oid *to, const char *msg) {
    Lock l;
    Oid was = {0};
    char line[42];
    ref_read("HEAD", &was);
    lock_take(&l, ".git/HEAD");
    snprintf(line, sizeof line, "%s\n", hex(to));
    lock_commit(&l, line, 41);
    log_line("HEAD", &was, to, msg);
}

void ref_delete(const char *name) {
    Lock l;
    char n[300], *p = xfmt(".git/%s", name);
    Oid o;
    Buf out = {0};
    bool hit = false;
    if (!readable(name)) die("'%s' is not a valid name", name);
    lock_take(&l, ".git/packed-refs");
    packed_read = false;
    packed_load();
    for (const char *s = packed.p, *e; s && *s; s = e) { // drop its line and the peeled line after it
        const char *nl = strchr(s, '\n');
        e = nl ? nl + 1 : s + strlen(s);
        n[0] = 0;
        if (*s != '#' && *s != '^') {
            char keep = *e;
            (void)keep;
            packed_line(s, &o, n, sizeof n);
        }
        if (!strcmp(n, name)) {
            hit = true;
            if (*e == '^') {
                nl = strchr(e, '\n');
                e = nl ? nl + 1 : e + strlen(e);
            }
        } else
            buf_add(&out, s, (size_t)(e - s));
    }
    if (hit) {
        lock_commit(&l, out.p ? out.p : "", out.len);
        packed_read = false;
    } else
        lock_drop(&l);
    remove_file(p);
    if (!strncmp(name, "refs/", 5)) {
        char *g = xfmt(".git/logs/%s", name);
        remove_file(g);
        char *both[] = {p, g};
        for (int i = 0; i < 2; i++)
            for (char *s; (s = strrchr(both[i], '/')) && strlen(strstr(both[i], "refs/")) > 12;) {
                *s = 0;
                if (!strcmp(strrchr(both[i], '/') + 1, "heads") || rmdir(both[i])) break;
            }
        free(g);
    }
    buf_free(&out);
    free(p);
}

static void scan(const char *dir, Strs *out) {
    char *p = xfmt(".git/%s", dir);
    DIR *d = opendir(p);
    struct dirent *e;
    struct stat st;
    free(p);
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char *name = xfmt("%s%s", dir, e->d_name), *f = xfmt(".git/%s", name);
        if (!lstat(f, &st) && S_ISDIR(st.st_mode)) {
            char *sub = xfmt("%s/", name);
            scan(sub, out);
            free(sub);
        } else if (ref_name_ok(name))
            strs_add(out, name);
        free(name);
        free(f);
    }
    if (d) closedir(d);
}

void ref_each(const char *prefix, void (*fn)(const char *, const Oid *, void *), void *ctx) {
    Strs all = {0};
    Oid o;
    char n[300];
    scan("refs/", &all);
    packed_load();
    for (const char *s = packed.p; (s = packed_line(s, &o, n, sizeof n));)
        if (readable(n)) strs_add(&all, n);
    strs_sort(&all);
    for (size_t i = 0; i < all.n; i++)
        if (!strncmp(all.v[i], prefix, strlen(prefix)) && !(i && !strcmp(all.v[i], all.v[i - 1])) &&
            ref_read(all.v[i], &o))
            fn(all.v[i], &o, ctx);
    strs_free(&all);
}

char *head_branch(void) {
    char *t = ref_target("HEAD");
    if (!t) return NULL;
    char *s = xstrdup(strncmp(t, "refs/heads/", 11) ? t : t + 11);
    free(t);
    return s;
}

void head_move(const Oid *old, const Oid *new, const char *msg) {
    char *t = ref_target("HEAD");
    ref_write(t ? t : "HEAD", new, old, msg);
    free(t);
}

static void logs(const char *dir, void (*fn)(const Oid *, void *), void *ctx) {
    DIR *d = opendir(dir);
    struct dirent *e;
    struct stat st;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char *f = xfmt("%s/%s", dir, e->d_name);
        Buf b = {0};
        Oid o;
        if (!stat(f, &st) && S_ISDIR(st.st_mode))
            logs(f, fn, ctx);
        else if (read_file(f, &b))
            for (char *s = b.p; s && *s; s = strchr(s, '\n'), s = s ? s + 1 : NULL) {
                if (unhex(s, &o) && !is_zero(&o)) fn(&o, ctx);
                if (strnlen(s, 81) > 80 && unhex(s + 41, &o) && !is_zero(&o)) fn(&o, ctx);
            }
        free(f);
        buf_free(&b);
    }
    if (d) closedir(d);
}

void reflog_oids(void (*fn)(const Oid *, void *), void *ctx) { logs(".git/logs", fn, ctx); }

// ---- config
static char *config_in(const char *file, const char *want, int depth);

static char *config_included(const char *file, const char *path, const char *want, int depth) {
    const char *h = getenv("HOME"), *dir = strrchr(file, '/');
    if (depth >= 10) die("%s: [include] goes too deep, or round in circles", file);
    char *f = !strncmp(path, "~/", 2) && h ? xfmt("%s%s", h, path + 1)
              : *path == '/' || !dir       ? xstrdup(path)
                                           : xfmt("%.*s/%s", (int)(dir - file), file, path);
    char *v = config_in(f, want, depth + 1);
    free(f);
    return v;
}

static char *config_in(const char *file, const char *want, int depth) { // the last setting wins
    Buf b = {0};
    char sec[300] = "", *hit = NULL;
    if (!read_file(file, &b)) return NULL;
    for (char *s = b.p, *e; s && *s; s = e) {
        e = strchr(s, '\n');
        if (e) *e++ = 0;
        s += strspn(s, " \t");
        if (*s == '[') {
            char *q = strchr(s, '"'), *z = strrchr(s, ']');
            if (!z) continue;
            if (q && q < z) {
                char *r = strrchr(q + 1, '"');
                if (!r) continue;
                *r = 0;
                *q = 0;
                s[strcspn(s, " \t")] = 0;
                snprintf(sec, sizeof sec, "%s.%s", s + 1, q + 1);
            } else {
                *z = 0;
                snprintf(sec, sizeof sec, "%s", s + 1);
            }
            for (char *c = sec; *c && *c != '.'; c++)
                if (*c >= 'A' && *c <= 'Z') *c += 32;
            continue;
        }
        size_t k = strcspn(s, " \t="), n = strlen(sec);
        bool include = k == 4 && !strcmp(sec, "include") && !strncasecmp(s, "path", 4);
        if (!include && (!k || *s == '#' || *s == ';' || strncmp(want, sec, n) || want[n] != '.' ||
                         strlen(want + n + 1) != k || strncasecmp(want + n + 1, s, k)))
            continue;
        s += k;
        s += strspn(s, " \t");
        Buf v = {0};
        bool quote = false;
        if (*s != '=')
            buf_str(&v, "true");
        else
            for (s++, s += strspn(s, " \t"); *s; s++) {
                if (*s == '"') {
                    quote = !quote;
                    continue;
                }
                if (!quote && (*s == '#' || *s == ';')) break;
                if (*s == '\\' && s[1]) {
                    s++;
                    buf_add(&v, *s == 'n' ? "\n" : *s == 't' ? "\t" : s, 1);
                    continue;
                }
                buf_add(&v, s, 1);
            }
        buf_add(&v, "", 0);
        while (v.len && strchr(" \t\r", v.p[v.len - 1])) v.p[--v.len] = 0;
        if (include) {
            char *t = config_included(file, v.p, want, depth);
            buf_free(&v);
            if (!t) continue;
            v.p = t;
        }
        free(hit);
        hit = v.p;
    }
    buf_free(&b);
    return hit;
}

char *config_get(const char *key) {
    char *v = config_in(".git/config", key, 0);
    const char *h = getenv("HOME");
    if (!v && h) {
        char *f = xfmt("%s/.gitconfig", h);
        v = config_in(f, key, 0);
        free(f);
    }
    if (!v && h) {
        char *f = xfmt("%s/.config/git/config", h);
        v = config_in(f, key, 0);
        free(f);
    }
    return v;
}

void config_add(const char *text) {
    Lock l;
    Buf b = {0};
    lock_take(&l, ".git/config");
    if (!read_file(".git/config", &b)) buf_add(&b, "", 0);
    buf_str(&b, text);
    lock_commit(&l, b.p, b.len);
    buf_free(&b);
}

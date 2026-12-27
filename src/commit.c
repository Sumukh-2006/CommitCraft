// commit.c: commits, naming them (HEAD~2, v1.0, 3fa9), and walking history.
#include "craft.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

bool commit_parse(Buf *raw, Commit *c) {
    char *s = raw->p, *end = s + raw->len;
    Oid o;
    *c = (Commit){.raw = *raw};
    *raw = (Buf){0};
    if (!s || strlen(s) != c->raw.len || end - s < 46 || strncmp(s, "tree ", 5) || !unhex(s + 5, &c->tree) ||
        s[45] != '\n')
        return false;
    for (s += 46; !strncmp(s, "parent ", 7); s += 48) {
        if (end - s < 48 || !unhex(s + 7, &o) || s[47] != '\n') return false;
        c->parent = xrealloc(c->parent, (size_t)(c->np + 1) * sizeof(Oid));
        c->parent[c->np++] = o;
    }
    char *a = s, *m = strchr(s, '\n');
    if (strncmp(a, "author ", 7) || !m || strncmp(m + 1, "committer ", 10)) return false;
    char *k = m + 1, *e = strchr(k, '\n'), *body = strstr(m, "\n\n");
    if (!e) return false;
    c->msg = body ? body + 2 : end;
    *m = 0;
    *e = 0;
    c->author = a + 7;
    c->committer = k + 10;
    char *gt = strrchr(c->committer, '>');
    if (!gt || !strrchr(c->author, '>')) return false;
    c->time = strtoll(gt + 1, NULL, 10);
    return true;
}

void commit_read(const Oid *o, Commit *c) {
    Buf b = {0};
    odb_need(o, T_COMMIT, &b);
    if (!commit_parse(&b, c)) die("commit %s is malformed", hex(o));
}

void commit_free(Commit *c) {
    buf_free(&c->raw);
    free(c->parent);
    *c = (Commit){0};
}

static char *tidy_name(const char *s) { // Git drops these too, so that an identity stays parseable
    static const char junk[] = " \t\r\n.,:;<>\"\\'";
    Buf b = {0};
    s += strspn(s, junk);
    buf_add(&b, "", 0);
    for (; *s; s++)
        if (!strchr("<>\n", *s)) buf_add(&b, s, 1);
    while (b.len && strchr(junk, b.p[b.len - 1])) b.p[--b.len] = 0;
    return b.p;
}

static char *identity(const char *who, int64_t when, const char *tz, bool required) {
    char key[40], zone[8];
    const char *v;
    snprintf(key, sizeof key, "GIT_%s_NAME", who);
    v = getenv(key);
    char *n = v && *v ? xstrdup(v) : config_get("user.name");
    snprintf(key, sizeof key, "GIT_%s_EMAIL", who);
    v = getenv(key);
    char *m = v && *v ? xstrdup(v) : config_get("user.email");
    if (required && (!n || !m))
        die("who are you? Set your name and email:\n  git config --global user.name \"Your Name\"\n  git "
            "config --global user.email you@example.com\nor set GIT_AUTHOR_NAME, GIT_AUTHOR_EMAIL, "
            "GIT_COMMITTER_NAME and GIT_COMMITTER_EMAIL.");
    if (!n) n = xstrdup("unknown");
    if (!m) m = xstrdup("unknown@localhost");
    snprintf(key, sizeof key, "GIT_%s_DATE", who);
    v = getenv(key);
    if (v && !tz) {
        char *e;
        if (*v == '@') v++;
        when = strtoll(v, &e, 10);
        if (e == v || *e != ' ' || strlen(e + 1) != 5) die("%s must look like \"1700000000 +0530\"", key);
        snprintf(zone, sizeof zone, "%s", e + 1);
        tz = zone;
    }
    if (!when) when = (int64_t)time(NULL);
    if (!tz) {
        time_t t = (time_t)when;
        struct tm l;
        localtime_r(&t, &l);
        strftime(zone, sizeof zone, "%z", &l);
        tz = zone;
    }
    char *a = tidy_name(n), *b = tidy_name(m), *r = xfmt("%s <%s> %lld %s", a, b, (long long)when, tz);
    free(n);
    free(m);
    free(a);
    free(b);
    return r;
}

char *ident(const char *who, int64_t when, const char *tz) { return identity(who, when, tz, true); }

char *ident_log(void) { return identity("COMMITTER", 0, NULL, false); }

char *message_clean(const char *m) { // no trailing spaces, no blank runs, one newline at the end
    Buf b = {0};
    bool gap = false;
    buf_add(&b, "", 0);
    while (*m) {
        size_t n = strcspn(m, "\n"), k = n;
        while (k && strchr(" \t\r\v\f", m[k - 1])) k--;
        if (k) {
            if (gap && b.len) buf_add(&b, "\n", 1);
            buf_add(&b, m, k);
            buf_add(&b, "\n", 1);
            gap = false;
        } else
            gap = true;
        m += n + (m[n] != 0);
    }
    return b.p;
}

void commit_make(const Oid *tree, const Oid *parents, int np, const char *author, const char *msg, Oid *out) {
    Buf b = {0};
    char *me = ident("COMMITTER", 0, NULL), *by = author ? xstrdup(author) : ident("AUTHOR", 0, NULL);
    buf_fmt(&b, "tree %s\n", hex(tree));
    for (int i = 0; i < np; i++) buf_fmt(&b, "parent %s\n", hex(&parents[i]));
    buf_fmt(&b, "author %s\ncommitter %s\n\n%s", by, me, msg);
    odb_write(T_COMMIT, b.p, b.len, out);
    buf_free(&b);
    free(me);
    free(by);
}

// ---- names for commits
void peel(Oid *o, Type want) {
    Buf b = {0};
    Type t;
    for (int i = 0; i < 20; i++) {
        if (!odb_read(o, &t, &b)) die("object %s is missing", hex(o));
        if (t == want || (!want && t != T_TAG)) {
            buf_free(&b);
            return;
        }
        if (t == T_COMMIT && want == T_TREE) {
            Commit c;
            if (!commit_parse(&b, &c)) die("commit %s is malformed", hex(o));
            *o = c.tree;
            commit_free(&c);
            return;
        }
        if (t != T_TAG || b.len < 48 || strncmp(b.p, "object ", 7) || !unhex(b.p + 7, o)) break;
    }
    die("%s does not lead to a %s", hex(o), type_name(want));
}

static bool in_tree(Oid *o, const char *path) { // HEAD:src/main.c
    peel(o, T_TREE);
    while (*path) {
        size_t n = strcspn(path, "/");
        Buf b = {0};
        TreeEnt e;
        bool hit = false;
        odb_need(o, T_TREE, &b);
        for (const uint8_t *p = (uint8_t *)b.p, *z = p + b.len; tree_next(&p, z, &e);)
            if (strlen(e.name) == n && !strncmp(e.name, path, n)) {
                *o = e.oid;
                hit = true;
                if (path[n] && e.mode != 040000) hit = false;
                break;
            }
        buf_free(&b);
        if (!hit) return false;
        path += n + (path[n] == '/');
    }
    return true;
}

static bool log_entry(const char *ref, long n, Oid *o) { // HEAD@{2}
    char *f = xfmt(".git/logs/%s", ref);
    Buf b = {0};
    bool ok = false;
    if (read_file(f, &b))
        for (char *s = b.p + b.len; s > b.p;) {
            s--;
            while (s > b.p && s[-1] != '\n') s--;
            if (!n--) {
                ok = strlen(s) > 81 && unhex(s + 41, o);
                break;
            }
        }
    free(f);
    buf_free(&b);
    return ok;
}

static bool base_name(const char *s, Oid *o) {
    static const char *const dirs[] = {
        "%s", "refs/%s", "refs/tags/%s", "refs/heads/%s", "refs/remotes/%s", "refs/remotes/%s/HEAD"};
    if (!strcmp(s, "@")) s = "HEAD";
    size_t n = strlen(s);
    const char *at = strstr(s, "@{");
    if (at && s[n - 1] == '}') {
        char *e;
        long k = strtol(at + 2, &e, 10);
        char *r = xfmt("%.*s", (int)(at - s), s);
        if (e == at + 2 || *e != '}') return false;
        const char *full = r;
        char *own = NULL;
        if (!*r || !strcmp(r, "@"))
            full = "HEAD";
        else if (strcmp(r, "HEAD"))
            full = own = xfmt("refs/heads/%s", r);
        bool ok = log_entry(full, k, o);
        free(r);
        free(own);
        return ok;
    }
    if (n == 40 && unhex(s, o)) return true;
    for (int i = 0; i < 6; i++) {
        char r[300];
        snprintf(r, sizeof r, dirs[i], s);
        if (ref_read(r, o)) return true;
    }
    if (n >= 4 && n < 40 && strspn(s, "0123456789abcdef") == n) {
        int k = odb_prefix(s, o);
        if (k > 1) die("'%s' could mean several objects. Give more digits.", s);
        return k == 1;
    }
    return false;
}

bool rev_parse(const char *spec, Oid *o) {
    char *s = xstrdup(spec), *path = strchr(s, ':');
    bool ok = false;
    if (path) *path++ = 0;
    size_t n = strcspn(s, "~^");
    char *op = s + n, save = *op;
    *op = 0;
    if (!base_name(s, o)) goto done;
    *op = save;
    while (*op) {
        char kind = *op++, *e;
        long k = 1;
        if (kind != '~' && kind != '^') goto done;
        if (kind == '^' && *op == '{') {
            char *z = strchr(op, '}');
            if (!z) goto done;
            *z = 0;
            peel(o, op[1] ? type_from(op + 1) : T_NONE);
            op = z + 1;
            continue;
        }
        if (*op >= '0' && *op <= '9') {
            k = strtol(op, &e, 10);
            op = e;
        }
        for (long i = kind == '^' ? 1 : k; (kind == '^' ? i == 1 : i > 0); i--) {
            Commit c;
            peel(o, T_COMMIT);
            commit_read(o, &c);
            long want = kind == '^' ? k : 1;
            if (want > c.np) {
                commit_free(&c);
                goto done;
            }
            if (want) *o = c.parent[want - 1];
            commit_free(&c);
            if (kind == '^') break;
        }
    }
    ok = path ? in_tree(o, path) : true;
done:
    free(s);
    return ok;
}

void rev_commit(const char *s, Oid *o) {
    if (!rev_parse(s, o)) die("there is no commit, branch or tag called '%s'", s);
    peel(o, T_COMMIT);
}

// ---- the commit graph
typedef struct {
    Oid oid, tree;
    int64_t time;
    uint32_t *up;
    Oid *from;
    int np;
    uint8_t mark;
    uint32_t kids;
} Node;

typedef struct {
    Node *v;
    size_t n, cap;
    OidMap at;
} Graph;

static uint32_t node(Graph *g, const Oid *o) {
    uint64_t *k = map_get(&g->at, o);
    if (k) return (uint32_t)*k;
    Commit c;
    commit_read(o, &c);
    GROW(g->v, g->n, g->cap);
    Node *x = &g->v[g->n];
    *x = (Node){
        .oid = *o, .tree = c.tree, .time = c.time, .np = c.np, .from = xmalloc((size_t)c.np * sizeof(Oid))};
    for (int n = 0; n < c.np; n++) x->from[n] = c.parent[n];
    map_put(&g->at, o, g->n);
    commit_free(&c);
    return (uint32_t)g->n++;
}

static void parents(Graph *g, uint32_t i) { // add the parents to the graph, once they are wanted
    int n = g->v[i].np;
    Oid *from = g->v[i].from;
    if (!from) return;
    uint32_t *up = xmalloc((size_t)n * 4);
    for (int k = 0; k < n; k++) up[k] = node(g, &from[k]); // may move g->v
    g->v[i].up = up;
    g->v[i].from = NULL;
    free(from);
}

static void graph_free(Graph *g) {
    for (size_t i = 0; i < g->n; i++) {
        free(g->v[i].up);
        free(g->v[i].from);
    }
    free(g->v);
    map_free(&g->at);
}

static void mark(Graph *g, const Oid *from, uint8_t bit) {
    uint32_t *st = NULL;
    size_t n = 0, cap = 0;
    GROW(st, n, cap);
    st[n++] = node(g, from);
    while (n) {
        uint32_t i = st[--n];
        if (g->v[i].mark & bit) continue;
        g->v[i].mark |= bit;
        parents(g, i);
        for (int k = 0; k < g->v[i].np; k++)
            if (!(g->v[g->v[i].up[k]].mark & bit)) {
                GROW(st, n, cap);
                st[n++] = g->v[i].up[k];
            }
    }
    free(st);
}

void oids_add(Oids *l, const Oid *o) {
    GROW(l->v, l->n, l->cap);
    l->v[l->n++] = *o;
}

// A best common ancestor is a shared commit that no other shared commit has as a parent. If a shared commit
// can be reached from another shared one, every step between them is shared too, so checking direct children
// is enough. Unlike a walk ordered by date, this stays right when clocks were wrong.
size_t merge_bases(const Oid *a, const Oid *b, Oid **out) {
    Graph g = {0};
    Oids r = {0};
    mark(&g, a, 1);
    mark(&g, b, 2);
    for (size_t i = 0; i < g.n; i++)
        if (g.v[i].mark == 3)
            for (int k = 0; k < g.v[i].np; k++) g.v[g.v[i].up[k]].kids++;
    for (size_t i = 0; i < g.n; i++)
        if (g.v[i].mark == 3 && !g.v[i].kids) {
            oids_add(&r, &g.v[i].oid); // newest first, so the answer does not depend on which side is which
            for (size_t k = r.n - 1; k && g.v[*map_get(&g.at, &r.v[k - 1])].time < g.v[i].time; k--) {
                Oid t = r.v[k - 1];
                r.v[k - 1] = r.v[k];
                r.v[k] = t;
            }
        }
    graph_free(&g);
    *out = r.v;
    return r.n;
}

bool is_ancestor(const Oid *a, const Oid *b) {
    Graph g = {0};
    mark(&g, b, 1);
    bool r = map_get(&g.at, a) != NULL;
    graph_free(&g);
    return r;
}

void ahead_behind(const Oid *a, const Oid *b, size_t *x, size_t *y) {
    *x = *y = 0;
    if (oid_eq(a, b)) return;
    Graph g = {0};
    mark(&g, a, 1);
    mark(&g, b, 2);
    for (size_t i = 0; i < g.n; i++) {
        *x += g.v[i].mark == 1;
        *y += g.v[i].mark == 2;
    }
    graph_free(&g);
}

typedef struct {
    int64_t t;
    uint32_t seq, i;
} Item; // newest first, then first come first served

typedef struct {
    Item *v;
    size_t n, cap;
    uint32_t seq;
} Heap;

static bool before(Item a, Item b) { return a.t != b.t ? a.t > b.t : a.seq < b.seq; }

static void push(Heap *h, int64_t t, uint32_t i) {
    GROW(h->v, h->n, h->cap);
    size_t k = h->n++;
    Item x = {t, h->seq++, i};
    for (; k && before(x, h->v[(k - 1) / 2]); k = (k - 1) / 2) h->v[k] = h->v[(k - 1) / 2];
    h->v[k] = x;
}

static uint32_t pop(Heap *h) {
    uint32_t r = h->v[0].i;
    Item x = h->v[--h->n];
    size_t k = 0;
    for (size_t c; (c = 2 * k + 1) < h->n; k = c) {
        if (c + 1 < h->n && before(h->v[c + 1], h->v[c])) c++;
        if (!before(h->v[c], x)) break;
        h->v[k] = h->v[c];
    }
    if (h->n) h->v[k] = x;
    return r;
}

void history(const Oid *tips, size_t nt, const Oid *hide, size_t nh, size_t limit, bool topo, Oids *out) {
    Graph g = {0};
    Heap h = {0};
    for (size_t i = 0; i < nh; i++) mark(&g, &hide[i], 2);
    if (topo) {
        for (size_t i = 0; i < nt; i++) mark(&g, &tips[i], 1);
        for (size_t i = 0; i < g.n; i++)
            if (g.v[i].mark == 1)
                for (int k = 0; k < g.v[i].np; k++) g.v[g.v[i].up[k]].kids++;
        for (size_t i = 0; i < g.n; i++)
            if (g.v[i].mark == 1 && !g.v[i].kids) push(&h, g.v[i].time, (uint32_t)i);
        while (h.n && out->n < limit) {
            uint32_t i = pop(&h);
            oids_add(out, &g.v[i].oid);
            for (int k = 0; k < g.v[i].np; k++) {
                Node *p = &g.v[g.v[i].up[k]];
                if (!--p->kids && p->mark == 1) push(&h, p->time, g.v[i].up[k]);
            }
        }
    } else {
        for (size_t i = 0; i < nt; i++) {
            uint32_t k = node(&g, &tips[i]);
            if (!g.v[k].mark) {
                g.v[k].mark = 1;
                push(&h, g.v[k].time, k);
            }
        }
        while (h.n && out->n < limit) {
            uint32_t i = pop(&h);
            oids_add(out, &g.v[i].oid);
            parents(&g, i);
            for (int k = 0; k < g.v[i].np; k++) {
                uint32_t p = g.v[i].up[k];
                if (!g.v[p].mark) {
                    g.v[p].mark = 1;
                    push(&h, g.v[p].time, p);
                }
            }
        }
    }
    free(h.v);
    graph_free(&g);
}

// Everything `want` needs that `have` does not already bring along.
typedef struct {
    OidMap seen;
    PackItem *v;
    size_t n, cap;
} Set;

static bool set_add(Set *s, const Oid *o, Type t, const char *name, bool keep) {
    if (map_get(&s->seen, o)) return false;
    map_put(&s->seen, o, 1);
    if (keep) {
        GROW(s->v, s->n, s->cap);
        s->v[s->n++] = (PackItem){.oid = *o, .type = t, .name = name_hash(name)};
    }
    return true;
}

static void add_tree(Set *s, const Oid *o, const char *name, bool keep, int depth) {
    Buf b = {0};
    TreeEnt e;
    if (!set_add(s, o, T_TREE, name, keep)) return;
    if (depth > 512) die("directories are nested too deeply");
    odb_need(o, T_TREE, &b);
    const uint8_t *p = (uint8_t *)b.p, *end = p + b.len;
    while (tree_next(&p, end, &e)) {
        if (e.mode == 040000)
            add_tree(s, &e.oid, e.name, keep, depth + 1);
        else if (e.mode != 0160000 && set_add(s, &e.oid, T_BLOB, e.name, keep) && keep && !odb_has(&e.oid))
            die("object %s is missing", hex(&e.oid));
    }
    if (p != end) die("tree %s is malformed", hex(o));
    buf_free(&b);
}

void reachable(const Oid *want, size_t nw, const Oid *have, size_t nh, PackItem **out, size_t *n) {
    Graph g = {0};
    Set s = {0};
    Buf b = {0};
    Type t;
    for (size_t i = 0; i < nh; i++)
        if (odb_has(&have[i])) {
            Oid o = have[i];
            peel(&o, T_COMMIT);
            mark(&g, &o, 2);
            add_tree(&s, &g.v[node(&g, &o)].tree, "", false, 0);
        }
    for (size_t i = 0; i < nw; i++) {
        Oid o = want[i];
        for (;;) {
            if (!odb_read(&o, &t, &b)) die("object %s is missing", hex(&o));
            if (t != T_TAG) break;
            set_add(&s, &o, T_TAG, "", true);
            if (b.len < 48 || strncmp(b.p, "object ", 7) || !unhex(b.p + 7, &o)) die("a tag is malformed");
        }
        if (t == T_COMMIT)
            mark(&g, &o, 1);
        else if (t == T_TREE)
            add_tree(&s, &o, "", true, 0);
        else
            set_add(&s, &o, t, "", true);
    }
    size_t all = g.n;
    for (size_t i = 0; i < all; i++)
        if (g.v[i].mark == 1)
            for (int k = 0; k < g.v[i].np; k++) {
                Node *p = &g.v[g.v[i].up[k]];
                if (p->mark & 2) add_tree(&s, &p->tree, "", false, 0);
            }
    for (size_t i = 0; i < all; i++)
        if (g.v[i].mark == 1) {
            set_add(&s, &g.v[i].oid, T_COMMIT, "", true);
            add_tree(&s, &g.v[i].tree, "", true, 0);
        }
    graph_free(&g);
    map_free(&s.seen);
    buf_free(&b);
    *out = s.v;
    *n = s.n;
}

// ---- log
struct names {
    OidMap at;
    Strs text;
    bool color;
};

static void add_name(const char *name, const Oid *o, void *v) {
    struct names *m = v;
    Oid c = *o;
    Type t;
    Buf b = {0};
    if (!strcmp(name, "refs/stash")) return;
    odb_read(&c, &t, &b);
    buf_free(&b);
    if (t == T_TAG) peel(&c, T_NONE);
    char *cur = ref_target("HEAD");
    bool on = cur && !strcmp(cur, name);
    free(cur);
    const char *shortn = !strncmp(name, "refs/heads/", 11)     ? name + 11
                         : !strncmp(name, "refs/remotes/", 13) ? name + 13
                         : !strncmp(name, "refs/tags/", 10)    ? name + 10
                                                               : name;
    char *s = xfmt("%s%s%s", on ? "HEAD -> " : "", !strncmp(name, "refs/tags/", 10) ? "tag: " : "", shortn);
    uint64_t *k = map_get(&m->at, &c);
    if (k) {
        char *j = on ? xfmt("%s, %s", s, m->text.v[*k]) : xfmt("%s, %s", m->text.v[*k], s);
        free(m->text.v[*k]);
        m->text.v[*k] = j;
    } else {
        map_put(&m->at, &c, m->text.n);
        strs_add(&m->text, s);
    }
    free(s);
}

void show_date(const char *who, char *out, size_t cap) {
    const char *gt = strrchr(who, '>');
    char *e;
    long long t = strtoll(gt + 1, &e, 10);
    long z = strtol(e, NULL, 10);
    if (z < -9999 || z > 9999) z = 0;
    if (t < -(1LL << 55) || t > 1LL << 55) t = 0; // a made-up date must not overflow the sums below
    time_t x = (time_t)(t + (z / 100 * 60 + z % 100) * 60);
    struct tm tm;
    char b[64] = "?";
    if (gmtime_r(&x, &tm)) {
        strftime(b, sizeof b, "%a %b ", &tm);
        size_t n = strlen(b);
        snprintf(b + n, sizeof b - n, "%d ", tm.tm_mday);
        n = strlen(b);
        strftime(b + n, sizeof b - n, "%H:%M:%S %Y", &tm);
    }
    snprintf(out, cap, "%s %+05ld", b, z);
}

void log_print(const Oids *l, bool oneline, bool graph, bool patch, bool color) {
    struct names m = {.color = color};
    Oid h;
    Oid *lane = NULL;
    size_t nl = 0, cl = 0;
    const char *Y = color ? "\033[33m" : "", *G = color ? "\033[32m" : "", *D = color ? "\033[90m" : "",
               *R = color ? "\033[0m" : "";
    if (color || graph) ref_each("refs/", add_name, &m);
    if ((color || graph) && ref_read("HEAD", &h)) {
        char *t = ref_target("HEAD");
        if (!t) {
            uint64_t *k = map_get(&m.at, &h);
            if (k) {
                char *j = xfmt("HEAD, %s", m.text.v[*k]);
                free(m.text.v[*k]);
                m.text.v[*k] = j;
            } else {
                map_put(&m.at, &h, m.text.n);
                strs_add(&m.text, "HEAD");
            }
        }
        free(t);
    }
    for (size_t i = 0; i < l->n; i++) {
        const Oid *o = &l->v[i];
        Commit c;
        commit_read(o, &c);
        size_t me = 0, w = 0;
        Buf bar = {0};
        buf_add(&bar, "", 0);
        if (graph) { // one lane per line of history still waiting for its next commit
            while (me < nl && !oid_eq(&lane[me], o)) me++;
            if (me == nl) {
                GROW(lane, nl, cl);
                lane[nl++] = *o;
            }
            size_t last = me;
            for (size_t k = me + 1; k < nl; k++)
                if (oid_eq(&lane[k], o)) last = k;
            if (last > me) { // several children: fold their lanes into this one
                printf("%s", D);
                for (size_t k = 0; k <= last || k < nl; k++) {
                    bool hit = k > me && oid_eq(&lane[k], o);
                    printf("%s", k < me      ? "│ "
                                 : k == me   ? "├─"
                                 : k < last  ? hit ? "┴─" : "┼─"
                                 : k == last ? "╯ "
                                             : "│ ");
                }
                printf("%s\n", R);
                for (size_t k = me + 1; k < nl; k++)
                    if (!oid_eq(&lane[k], o)) lane[me + 1 + w++] = lane[k];
                nl = me + 1 + w;
            }
            printf("%s", D);
            for (size_t k = 0; k < nl; k++) printf("%s", k == me ? color ? "\033[0m●\033[90m " : "● " : "│ ");
            printf("%s", R);
        }
        uint64_t *k = map_get(&m.at, o);
        size_t was = nl;
        bool forked = false;
        if (graph) {
            if (!c.np) {
                memmove(lane + me, lane + me + 1, (nl - me - 1) * sizeof(Oid));
                nl--;
            } else {
                lane[me] = c.parent[0];
                for (int p = 1; p < c.np; p++) {
                    GROW(lane, nl, cl);
                    lane[nl++] = c.parent[p];
                    forked = true;
                }
            }
        }
        for (size_t q = 0; q < nl; q++) buf_str(&bar, "│ ");
        if (oneline) {
            printf("%s%.7s%s ", Y, hex(o), R);
            if (k) printf("%s(%s)%s ", G, m.text.v[*k], R);
            printf("%.*s\n", (int)strcspn(c.msg, "\n"), c.msg);
        } else {
            char d[80];
            const char *b = graph ? bar.p : "";
            printf("%scommit %s%s", Y, hex(o), R);
            if (k) printf(" %s(%s)%s", G, m.text.v[*k], R);
            putchar('\n');
            if (graph && forked) {
                printf("%s", D);
                for (size_t q = 0; q < nl; q++)
                    printf("%s", q < me ? "│ " : q == me ? "├─" : q < was ? "┼─" : q + 1 < nl ? "┬─" : "╮ ");
                printf("%s\n", R);
            }
            if (c.np > 1) {
                printf("%s%s%sMerge:", D, b, R);
                for (int p = 0; p < c.np; p++) printf(" %.7s", hex(&c.parent[p]));
                putchar('\n');
            }
            show_date(c.author, d, sizeof d);
            printf("%s%s%sAuthor: %.*s\n%s%s%sDate:   %s\n%s%s%s\n", D, b, R,
                   (int)(strrchr(c.author, '>') + 1 - c.author), c.author, D, b, R, d, D, b, R);
            for (const char *s = c.msg; *s;) {
                size_t n = strcspn(s, "\n");
                printf("%s%s%s%s%.*s\n", D, b, R, "    ", (int)n, s);
                s += n + (s[n] != 0);
            }
            if (i + 1 < l->n || patch) printf("%s%s%s\n", D, b, R);
        }
        if (graph && forked && oneline) {
            printf("%s", D);
            for (size_t q = 0; q < nl; q++)
                printf("%s", q < me ? "│ " : q == me ? "├─" : q < was ? "┼─" : q + 1 < nl ? "┬─" : "╮ ");
            printf("%s\n", R);
        }
        if (patch && c.np < 2) {
            Changes ch;
            Oid pt;
            if (c.np) {
                Commit p;
                commit_read(&c.parent[0], &p);
                pt = p.tree;
                commit_free(&p);
            }
            tree_diff(c.np ? &pt : NULL, &c.tree, &ch);
            changes_print(stdout, &ch, color);
            changes_free(&ch);
            if (i + 1 < l->n) putchar('\n');
        }
        buf_free(&bar);
        commit_free(&c);
    }
    free(lane);
    map_free(&m.at);
    strs_free(&m.text);
}

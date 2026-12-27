// main.c: the commands.
#include "craft.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool color;
static char prefix[1024]; // where we are inside the repository, "" or "src/"
static Strs args;         // what is left after options

void repo_init(const char *dir, const char *branch) {
    static const char *const dirs[] = {"",      "/objects",    "/objects/pack", "/objects/info",
                                       "/refs", "/refs/heads", "/refs/tags",    "/info"};
    if (!ref_name_ok(branch)) die("'%s' is not a valid branch name", branch);
    char *mk = xfmt("%s/x", dir);
    make_parents(mk);
    free(mk);
    for (int i = 0; i < 8; i++) {
        char *p = xfmt("%s/.git%s", dir, dirs[i]);
        if (mkdir(p, 0777) && errno != EEXIST) die("cannot create %s: %s", p, strerror(errno));
        free(p);
    }
    const char *const text[][2] = {{"config", "[core]\n\trepositoryformatversion = 0\n\tfilemode = "
                                              "true\n\tbare = false\n\tlogallrefupdates = true\n"},
                                   {"HEAD", xfmt("ref: refs/heads/%s\n", branch)}};
    for (int i = 0; i < 2; i++) { // HEAD last: without it, this is not a repository yet
        char *p = xfmt("%s/.git/%s", dir, text[i][0]);
        Lock l;
        if (access(p, F_OK)) {
            lock_take(&l, p);
            lock_commit(&l, text[i][1], strlen(text[i][1]));
        }
        free(p);
    }
}

static void repo_find(void) {
    char cwd[1024];
    struct stat st;
    if (!getcwd(cwd, sizeof cwd)) die("cannot tell where we are");
    size_t full = strlen(cwd);
    for (size_t n = full;;) {
        if (!stat(".git", &st)) {
            if (!S_ISDIR(st.st_mode)) die("linked worktrees and submodules are not supported");
            if (!access(".git/HEAD", F_OK)) {
                if (n < full) snprintf(prefix, sizeof prefix, "%s/", cwd + n + (n > 1));
                return;
            }
        }
        if (n <= 1 || chdir("..")) die("not inside a repository. Start one with: craft init");
        while (n > 1 && cwd[n - 1] != '/') n--;
        if (n > 1) n--;
    }
}

void repo_check(void) { // refuse what we would get wrong, instead of damaging it
    char *v = config_get("core.repositoryformatversion"), *f = config_get("extensions.objectformat"),
         *r = config_get("extensions.refstorage"), *p = config_get("extensions.partialclone");
    if ((f && strcmp(f, "sha1")) || (r && strcmp(r, "files")) || p || (v && atoi(v) > 1))
        die("this repository uses Git features that are not supported");
    if (!access(".git/shallow", F_OK) || !access(".git/objects/info/alternates", F_OK))
        die("shallow and shared clones are not supported");
    char *b = config_get("core.bare");
    if (b && !strcmp(b, "true")) die("bare repositories are not supported");
    free(v);
    free(f);
    free(r);
    free(p);
    free(b);
}

static char *repo_path(const char *arg) { // what the user typed, relative to the top of the repository
    char cwd[1024], *full = NULL;
    Buf out = {0};
    buf_add(&out, "", 0);
    if (*arg == '/') {
        if (!getcwd(cwd, sizeof cwd)) die("cannot tell where we are");
        size_t n = strlen(cwd);
        if (strncmp(arg, cwd, n) || (arg[n] && arg[n] != '/')) die("%s is outside the repository", arg);
        full = xstrdup(arg + n);
    } else
        full = xfmt("%s%s", prefix, arg);
    for (char *s = strtok(full, "/"); s; s = strtok(NULL, "/")) {
        if (!strcmp(s, ".")) continue;
        if (!strcmp(s, "..")) {
            if (!out.len) die("%s is outside the repository", arg);
            while (out.len && out.p[out.len - 1] != '/') out.len--;
            if (out.len) out.len--;
            out.p[out.len] = 0;
            continue;
        }
        if (out.len) buf_str(&out, "/");
        buf_str(&out, s);
    }
    free(full);
    return out.p;
}

static bool under(const char *path, const char *dir) {
    size_t n = strlen(dir);
    return !n || (!strncmp(path, dir, n) && (!path[n] || path[n] == '/'));
}

// Options: opt('m', "message", &text) takes a value, opt('a', "all", NULL) does not. Whatever is left must be
// a name.
static bool opt(char s, const char *l, const char **val) {
    for (size_t i = 0; i < args.n && strcmp(args.v[i], "--"); i++) {
        char *a = args.v[i];
        bool hit = a[0] == '-' && ((a[1] == s && s && !a[2]) || (a[1] == '-' && !strcmp(a + 2, l)));
        size_t n = strlen(l), drop = 1;
        const char *eq =
            val && a[0] == '-' && a[1] == '-' && !strncmp(a + 2, l, n) && a[n + 2] == '=' ? a + n + 3 : NULL;
        if (!hit && !eq) {
            if (!strcmp(a, "-m") || !strcmp(a, "--message")) i++;
            continue;
        } // never read a message as an option
        if (val) {
            if (eq)
                *val = eq;
            else {
                if (i + 1 >= args.n) die("%s needs a value", a);
                *val = args.v[i + 1];
                drop = 2;
            }
        }
        memmove(args.v + i, args.v + i + drop, (args.n - i - drop) * sizeof *args.v);
        args.n -= drop;
        return true;
    }
    return false;
}

static void names(size_t min, size_t max) {
    bool raw = false;
    size_t k = 0;
    for (size_t i = 0; i < args.n; i++) {
        if (!raw && !strcmp(args.v[i], "--")) {
            raw = true;
            continue;
        }
        if (!raw && args.v[i][0] == '-' && args.v[i][1]) die("unknown option %s", args.v[i]);
        args.v[k++] = args.v[i];
    }
    args.n = k;
    if (k < min) die("something is missing. See: craft help");
    if (k > max) die("too many arguments: %s", args.v[max]);
}

static bool head(Oid *o) { return ref_read("HEAD", o); }

static void head_need(Oid *o) {
    if (!head(o)) die("there are no commits yet");
}

static Oid tree_of(const Oid *c) {
    Oid t = *c;
    peel(&t, T_TREE);
    return t;
}

static void put_text(const char *path, const char *s) {
    Lock l;
    lock_take(&l, path);
    lock_commit(&l, s, strlen(s));
}

static void clear_state(void) {
    static const char *const f[] = {"MERGE_HEAD", "CHERRY_PICK_HEAD", "MERGE_MSG", "MERGE_MODE"};
    for (int i = 0; i < 4; i++) {
        char p[40];
        snprintf(p, sizeof p, ".git/%s", f[i]);
        remove_file(p);
    }
}

static void not_busy(void) {
    if (!access(".git/MERGE_HEAD", F_OK) || !access(".git/CHERRY_PICK_HEAD", F_OK))
        die("a merge is not finished. Commit it, or drop it with: craft merge --abort");
}

static void cmd_init(void) {
    const char *b = "main";
    opt('b', "branch", &b);
    names(0, 1);
    const char *d = args.n ? args.v[0] : ".";
    char *g = xfmt("%s/.git/HEAD", d);
    bool had = !access(g, F_OK);
    repo_init(d, b);
    printf("%s in %s/.git\n", had ? "Already a repository" : "New repository", d);
}

static void add_file(Index *ix, const char *path) {
    uint32_t mode;
    Oid o;
    Stat st;
    Entry *e = index_find(ix, path, 0);
    if (e && file_state(ix, e) == SAME) return;
    if (!path_safe(path)) die("%s is not a name that can be stored", path);
    if (!file_blob(path, &mode, &o, NULL, &st, true)) die("cannot add %s: it is not a file", path);
    index_put(ix, path, mode, &o, 0)->st = st;
}

static void cmd_add(void) {
    bool all = opt('A', "all", NULL), force = opt('f', "force", NULL);
    names(all ? 0 : 1, SIZE_MAX);
    if (all && !args.n) {
        strs_add(&args, ".");
        prefix[0] = 0;
    }
    Index ix;
    index_lock();
    index_load(&ix);
    for (size_t a = 0; a < args.n; a++) {
        char *p = repo_path(args.v[a]);
        struct stat st;
        bool there = !*p || !lstat(p, &st), dir = !*p || (there && S_ISDIR(st.st_mode)), known = false;
        for (size_t i = 0; i < ix.n;) { // tracked files first: changed ones and removed ones
            Entry *e = &ix.e[i];
            if (!under(e->path, p) || e->mode == 0160000) {
                i++;
                continue;
            }
            known = true;
            char *name = xstrdup(e->path);
            if (lstat(name, &st) || S_ISDIR(st.st_mode)) {
                index_del(&ix, name);
                free(name);
                continue;
            }
            add_file(&ix, name);
            size_t k = i;
            while (k < ix.n && strcmp(ix.e[k].path, name) <= 0) k++;
            i = k;
            free(name);
        }
        if (!there && !known) die("there is no file called %s", args.v[a]);
        if (dir) {
            Strs s = {0};
            untracked(&ix, &s, false, p);
            for (size_t i = 0; i < s.n; i++) {
                size_t n = strlen(s.v[i]);
                if (s.v[i][n - 1] == '/')
                    warn("skipping %s: it is a repository of its own", s.v[i]);
                else
                    add_file(&ix, s.v[i]);
            }
            strs_free(&s);
        } else if (there && !known) {
            if (!force && ignored(p, false)) die("%s is ignored. Use -f to add it anyway.", args.v[a]);
            add_file(&ix, p);
        }
        free(p);
    }
    index_save(&ix);
}

static void cmd_rm(void) {
    bool keep = opt(0, "cached", NULL), force = opt('f', "force", NULL), deep = opt('r', "recursive", NULL);
    names(1, SIZE_MAX);
    Index ix;
    Oid h;
    Strs go = {0};
    index_lock();
    index_load(&ix);
    bool born = head(&h);
    if (born) h = tree_of(&h);
    for (size_t a = 0; a < args.n; a++) {
        char *p = repo_path(args.v[a]);
        size_t was = go.n;
        for (size_t i = 0; i < ix.n; i++)
            if (under(ix.e[i].path, p) && !(go.n && !strcmp(go.v[go.n - 1], ix.e[i].path))) {
                if (strcmp(ix.e[i].path, p) && !deep)
                    die("%s is a directory. Use -r to remove what is in it.", args.v[a]);
                strs_add(&go, ix.e[i].path);
            }
        if (go.n == was) die("%s is not tracked", args.v[a]);
        free(p);
    }
    Index old = {0};
    if (born) tree_to_index(&h, &old);
    if (!force)
        for (size_t i = 0; i < go.n; i++) {
            Entry *e = index_find(&ix, go.v[i], 0), *o = index_find(&old, go.v[i], 0);
            if (!e) continue;
            State s = file_state(&ix, e);
            bool staged = !o || o->mode != e->mode || !oid_eq(&o->oid, &e->oid);
            if (s != DELETED && (keep ? staged && s != SAME : staged || s != SAME))
                die("%s has changes that are not committed. Use -f to remove it anyway, or --cached to keep "
                    "the file.",
                    go.v[i]);
        }
    for (size_t i = 0; i < go.n; i++) {
        index_del(&ix, go.v[i]);
        if (!keep) {
            struct stat st;
            if (!lstat(go.v[i], &st) && !S_ISDIR(st.st_mode)) {
                remove_file(go.v[i]);
                char *d = xstrdup(go.v[i]);
                for (char *s; (s = strrchr(d, '/'));) {
                    *s = 0;
                    if (rmdir(d)) break;
                }
                free(d);
            }
        }
        printf("Removed %s\n", go.v[i]);
    }
    index_save(&ix);
}

static void cmd_status(void) {
    bool s = opt('s', "short", NULL) || opt(0, "porcelain", NULL);
    names(0, 0);
    Index ix;
    index_load(&ix);
    status_print(&ix, s, color);
}

static bool in_args(const char *path, size_t from) {
    if (args.n <= from) return true;
    for (size_t i = from; i < args.n; i++) {
        char *p = repo_path(args.v[i]);
        bool y = under(path, p);
        free(p);
        if (y) return true;
    }
    return false;
}

static void filter(Changes *c, size_t from) {
    size_t k = 0;
    for (size_t i = 0; i < c->n; i++)
        if (in_args(c->v[i].path, from))
            c->v[k++] = c->v[i];
        else
            free(c->v[i].path);
    c->n = k;
}

static void cmd_diff(void) {
    bool staged = opt(0, "staged", NULL) || opt(0, "cached", NULL), stat = opt(0, "stat", NULL);
    size_t revs = 0;
    Oid r[2];
    Changes c = {0};
    while (revs < 2 && revs < args.n && strcmp(args.v[revs], "--") && access(args.v[revs], F_OK) &&
           rev_parse(args.v[revs], &r[revs]))
        revs++;
    names(0, SIZE_MAX);
    if (revs == 2) {
        Oid a = tree_of(&r[0]), b = tree_of(&r[1]);
        tree_diff(&a, &b, &c);
        filter(&c, 2);
        if (stat)
            changes_stat(stdout, &c, color);
        else
            changes_print(stdout, &c, color);
        return;
    }
    Index ix, old = {0};
    index_load(&ix);
    if (staged || revs) {
        Oid h;
        if (revs) h = r[0];
        if (revs || head(&h)) {
            h = tree_of(&h);
            tree_to_index(&h, &old);
        }
    }
    const Index *left = staged || revs ? &old : &ix;
    for (size_t i = 0, j = 0; i < left->n || j < ix.n;) {
        int k = i == left->n ? 1 : j == ix.n ? -1 : strcmp(left->e[i].path, ix.e[j].path);
        Entry *a = k <= 0 ? &left->e[i] : NULL, *b = k >= 0 ? &ix.e[j] : NULL;
        Change x = {0};
        if (k <= 0) i++;
        if (k >= 0) j++;
        if ((a && a->stage) || (b && b->stage)) {
            if (b && b->stage != 2) continue;
            a = b;
        }
        const char *path = a ? a->path : b->path;
        x.path = xstrdup(path);
        if (a) {
            x.am = a->mode;
            x.a = a->oid;
        }
        if (b) {
            x.bm = b->mode;
            x.b = b->oid;
            if (!staged && file_state(&ix, b) != SAME && !file_blob(path, &x.bm, &x.b, NULL, NULL, true))
                x.bm = 0;
        }
        if (!x.bm) x.b = ZERO;
        if (x.am == x.bm && oid_eq(&x.a, &x.b)) {
            free(x.path);
            continue;
        }
        GROW(c.v, c.n, c.cap);
        c.v[c.n++] = x;
    }
    filter(&c, revs);
    if (stat)
        changes_stat(stdout, &c, color);
    else
        changes_print(stdout, &c, color);
}

static void cmd_commit(void) {
    const char *m = NULL;
    bool all = opt('a', "all", NULL), empty = opt(0, "allow-empty", NULL), amend = opt(0, "amend", NULL);
    opt('m', "message", &m);
    names(0, 0);
    Index ix;
    Oid h, tree, id, extra;
    Oids up = {0};
    char *text = NULL, *author = NULL;
    Buf saved = {0};
    index_lock();
    index_load(&ix);
    bool born = head(&h);
    struct stat st;
    if (all)
        for (size_t i = 0; i < ix.n;) {
            char *p = xstrdup(ix.e[i].path);
            if (ix.e[i].mode != 0160000 && (lstat(p, &st) || S_ISDIR(st.st_mode))) {
                index_del(&ix, p);
                free(p);
                continue;
            }
            if (ix.e[i].stage) die("%s has a conflict. Fix it, then add it.", p);
            if (ix.e[i].mode != 0160000) add_file(&ix, p);
            free(p);
            i++;
        }
    bool merging = ref_read("MERGE_HEAD", &extra), picking = !access(".git/CHERRY_PICK_HEAD", F_OK);
    if (amend) {
        if (!born) die("there is no commit to amend");
        if (merging) die("cannot amend in the middle of a merge");
        Commit c;
        commit_read(&h, &c);
        for (int i = 0; i < c.np; i++) oids_add(&up, &c.parent[i]);
        author = xstrdup(c.author);
        if (!m) text = message_clean(c.msg);
        commit_free(&c);
    } else {
        if (born) oids_add(&up, &h);
        if (merging) oids_add(&up, &extra);
    }
    if (!text && !m && (merging || picking) && read_file(".git/MERGE_MSG", &saved)) m = saved.p;
    if (!text) {
        if (!m) die("say what changed: craft commit -m \"message\"");
        text = message_clean(m);
    }
    if (!*text) die("the message is empty");
    if (picking && !author) {
        Oid p;
        if (ref_read("CHERRY_PICK_HEAD", &p)) {
            Commit c;
            commit_read(&p, &c);
            author = xstrdup(c.author);
            commit_free(&c);
        }
    }
    index_to_tree(&ix, &tree);
    if (!empty && !merging && !amend) {
        Oid was;
        if (born)
            was = tree_of(&h);
        else
            hash_object(T_TREE, "", 0, &was);
        if (oid_eq(&was, &tree)) die("nothing to commit. Use craft add to choose changes.");
    }
    commit_make(&tree, up.v, (int)up.n, author, text, &id);
    index_save(&ix);
    char *msg = xfmt("commit%s: %.*s",
                     amend     ? " (amend)"
                     : !born   ? " (initial)"
                     : merging ? " (merge)"
                               : "",
                     (int)strcspn(text, "\n"), text);
    head_move(born ? &h : &ZERO, &id, msg);
    clear_state();
    char *b = head_branch();
    printf("[%s %.7s] %.*s\n", b ? b : "no branch", hex(&id), (int)strcspn(text, "\n"), text);
}

static void a_tip(const char *name, const Oid *o, void *v) {
    (void)name;
    Oid c = *o;
    Type t;
    Buf b = {0};
    if (odb_read(&c, &t, &b) && t == T_TAG) {
        peel(&c, T_NONE);
        odb_read(&c, &t, &b);
    }
    buf_free(&b);
    if (t == T_COMMIT) oids_add(v, &c);
}

static void all_tips(Oids *out) {
    Oid o;
    if (head(&o)) oids_add(out, &o);
    ref_each("refs/", a_tip, out);
}

static void cmd_log(void) {
    const char *n = NULL;
    bool one = opt(0, "oneline", NULL), graph = opt(0, "graph", NULL), patch = opt('p', "patch", NULL),
         all = opt(0, "all", NULL);
    opt('n', "max-count", &n);
    names(0, SIZE_MAX);
    Oids tips = {0}, hide = {0}, out = {0};
    Oid o;
    for (size_t i = 0; i < args.n; i++) {
        char *dots = strstr(args.v[i], "..");
        if (dots) {
            *dots = 0;
            rev_commit(*args.v[i] ? args.v[i] : "HEAD", &o);
            oids_add(&hide, &o);
            rev_commit(dots[2] ? dots + 2 : "HEAD", &o);
            oids_add(&tips, &o);
        } else {
            rev_commit(args.v[i], &o);
            oids_add(&tips, &o);
        }
    }
    if (all) all_tips(&tips);
    if (!tips.n) {
        head_need(&o);
        oids_add(&tips, &o);
    }
    history(tips.v, tips.n, hide.v, hide.n, n ? strtoul(n, NULL, 10) : SIZE_MAX, graph || hide.n, &out);
    log_print(&out, one, graph, patch, color);
}

static void show_blob(const Oid *o) {
    Buf b = {0};
    odb_need(o, T_BLOB, &b);
    fwrite(b.p, 1, b.len, stdout);
}

static void show_tree(const Oid *o, const char *pre, bool deep) {
    Buf b = {0};
    TreeEnt e;
    odb_need(o, T_TREE, &b);
    const uint8_t *p = (uint8_t *)b.p, *end = p + b.len;
    while (tree_next(&p, end, &e)) {
        char *path = xfmt("%s%s", pre, e.name);
        if (deep && e.mode == 040000) {
            char *s = xfmt("%s/", path);
            show_tree(&e.oid, s, true);
            free(s);
        } else {
            char *q = quote(path);
            printf("%06o %s %s\t%s\n", e.mode,
                   e.mode == 040000    ? "tree"
                   : e.mode == 0160000 ? "commit"
                                       : "blob",
                   hex(&e.oid), q);
            free(q);
        }
        free(path);
    }
    if (p != end) die("tree %s is malformed", hex(o));
    buf_free(&b);
}

static void cmd_show(void) {
    names(0, 1);
    Oid o;
    Type t;
    Buf b = {0};
    const char *s = args.n ? args.v[0] : "HEAD";
    if (!rev_parse(s, &o)) die("there is nothing called '%s'", s);
    odb_read(&o, &t, &b);
    if (t == T_TAG) {
        fwrite(b.p, 1, b.len, stdout);
        putchar('\n');
        peel(&o, T_NONE);
        odb_read(&o, &t, &b);
    }
    if (t == T_COMMIT) {
        Oids l = {0};
        oids_add(&l, &o);
        log_print(&l, false, false, true, color);
    } else if (t == T_TREE)
        show_tree(&o, "", false);
    else
        show_blob(&o);
}

static void list_branch(const char *name, const Oid *o, void *v) {
    char *b = head_branch();
    bool on = b && !strcmp(b, name + 11) && !strncmp(name, "refs/heads/", 11);
    Commit c;
    Oid x = *o;
    (void)v;
    peel(&x, T_COMMIT);
    commit_read(&x, &c);
    printf("%s %s%-20s%s %.7s %.*s\n", on ? "*" : " ", on && color ? "\033[32m" : "",
           !strncmp(name, "refs/heads/", 11) ? name + 11 : name + 5, on && color ? "\033[0m" : "", hex(o),
           (int)strcspn(c.msg, "\n"), c.msg);
    commit_free(&c);
    free(b);
}

static void cmd_branch(void) {
    bool del = opt('d', "delete", NULL), force = opt('D', "force-delete", NULL), all = opt('a', "all", NULL);
    names(del || force ? 1 : 0, 2);
    Oid o, h;
    if (!args.n) {
        ref_each("refs/heads/", list_branch, NULL);
        if (all) ref_each("refs/remotes/", list_branch, NULL);
        return;
    }
    char *r = xfmt("refs/heads/%s", args.v[0]);
    if (del || force) {
        char *b = head_branch();
        if (b && !strcmp(b, args.v[0])) die("you are on %s, so it cannot be deleted", b);
        if (!ref_read(r, &o)) die("there is no branch called '%s'", args.v[0]);
        if (!force) {
            head_need(&h);
            if (!is_ancestor(&o, &h))
                die("%s has commits that are not merged here. Use -D to delete it anyway.", args.v[0]);
        }
        ref_delete(r);
        printf("Deleted %s (it was at %.7s)\n", args.v[0], hex(&o));
        return;
    }
    if (args.n == 2)
        rev_commit(args.v[1], &o);
    else
        head_need(&o);
    ref_write(r, &o, &ZERO, "branch: created");
}

static void cmd_switch(void) {
    const char *new = NULL;
    bool detach = opt(0, "detach", NULL);
    opt('c', "create", &new);
    names(new ? 0 : 1, 1);
    not_busy();
    Oid to, from;
    bool born = head(&from);
    char *name = xstrdup(new ? new : args.v[0]), *ref = xfmt("refs/heads/%s", name), *was = head_branch();
    Index ix;
    if (new && !born && !args.n) {
        if (!ref_name_ok(ref)) die("'%s' is not a valid name", new);
        ref_symbolic("HEAD", ref, NULL);
        printf("On new branch %s\n", name);
        return;
    }
    if (new) {
        if (ref_read(ref, &to)) die("%s already exists", name);
        if (args.n)
            rev_commit(args.v[0], &to);
        else
            to = from;
        if (!ref_name_ok(ref) || *name == '-') die("'%s' is not a valid name", new);
    } else if (detach)
        rev_commit(name, &to);
    else if (!ref_read(ref, &to)) { // a branch that only the server has: start following it
        char *r = xfmt("refs/remotes/origin/%s", name);
        if (!ref_read(r, &to))
            die("there is no branch called '%s'. Create it with -c, or visit a commit with --detach.", name);
        new = name;
        free(r);
    }
    Oid a = born ? tree_of(&from) : ZERO, b = tree_of(&to);
    index_lock();
    index_load(&ix);
    if (index_conflicts(&ix)) die("some files still have conflicts");
    checkout_tree(born ? &a : NULL, &b, &ix, false);
    index_save(&ix);
    char *msg = xfmt("checkout: moving from %s to %s", was ? was : born ? hex(&from) : "nothing", name);
    if (detach) {
        Lock l;
        lock_take(&l, ".git/HEAD");
        char *t = xfmt("%s\n", hex(&to));
        lock_commit(&l, t, 41);
    } else {
        if (new) ref_write(ref, &to, &ZERO, "branch: created");
        ref_symbolic("HEAD", ref, msg);
    }
    if (detach)
        printf("At %.7s, not on a branch\n", hex(&to));
    else
        printf("On %sbranch %s\n", new ? "new " : "", name);
}

// Put a merge's result in the files and the index. Conflicts stay in the index as up to three versions of the
// file.
static bool apply(const Oid *ours, const Oid *result, const Conflicts *cf, const char *state,
                  const Oid *other, const char *msg) {
    Index ix;
    index_lock();
    index_load(&ix);
    Index now;
    tree_to_index(ours, &now);
    if (index_conflicts(&ix)) die("some files still have conflicts");
    bool clean = now.n == ix.n;
    for (size_t i = 0; clean && i < ix.n; i++)
        clean = !strcmp(ix.e[i].path, now.e[i].path) && ix.e[i].mode == now.e[i].mode &&
                oid_eq(&ix.e[i].oid, &now.e[i].oid);
    if (!clean) die("you have staged changes. Commit them first.");
    checkout_tree(ours, result, &ix, false);
    for (size_t i = 0; i < cf->n; i++) index_del(&ix, cf->v[i].path);
    for (size_t i = 0; i < cf->n; i++)
        for (int s = 0; s < 3; s++)
            if (cf->v[i].mode[s]) index_put(&ix, cf->v[i].path, cf->v[i].mode[s], &cf->v[i].oid[s], s + 1);
    if (cf->n) {
        char *t = xfmt("%s\n", hex(other));
        put_text(".git/MERGE_MSG", msg);
        put_text(state, t);
    }
    index_save(&ix);
    for (size_t i = 0; i < cf->n; i++) printf("Conflict in %s\n", cf->v[i].path);
    if (cf->n) printf("Fix %s, then: craft add <file> and craft commit\n", cf->n == 1 ? "it" : "them");
    return !cf->n;
}

static int merge(const char *name, const char *msg, bool no_ff) {
    Oid h, o, base, tree, id;
    Conflicts cf;
    not_busy();
    head_need(&h);
    rev_commit(name, &o);
    Oid mine = tree_of(&h), yours = tree_of(&o);
    Index ix;
    if (is_ancestor(&o, &h)) {
        puts("Already up to date.");
        return 0;
    }
    if (is_ancestor(&h, &o) && !no_ff) {
        index_lock();
        index_load(&ix);
        if (index_conflicts(&ix)) die("some files still have conflicts");
        checkout_tree(&mine, &yours, &ix, false);
        index_save(&ix);
        char *m = xfmt("merge %s: Fast-forward", name);
        head_move(&h, &o, m);
        printf("Moved forward %.7s..%.7s\n", hex(&h), hex(&o));
        Changes c;
        tree_diff(&mine, &yours, &c);
        changes_stat(stdout, &c, color);
        return 0;
    }
    Oid *v;
    size_t n = merge_bases(&h, &o, &v);
    free(v);
    if (!n) die("these two histories have nothing in common");
    merge_base_tree(&h, &o, &base);
    merge_trees(&base, &mine, &yours, "HEAD", name, 0, &tree, &cf);
    char *b = head_branch(), *text = msg ? message_clean(msg)
                                     : !b || !strcmp(b, "main") || !strcmp(b, "master")
                                         ? xfmt("Merge branch '%s'\n", name)
                                         : xfmt("Merge branch '%s' into %s\n", name, b);
    free(ident("AUTHOR", 0, NULL)); // no name set: stop before any file changes
    free(ident("COMMITTER", 0, NULL));
    if (!apply(&mine, &tree, &cf, ".git/MERGE_HEAD", &o, text)) return 1;
    Oid up[2] = {h, o};
    commit_make(&tree, up, 2, NULL, text, &id);
    char *m = xfmt("merge %s", name);
    head_move(&h, &id, m);
    printf("Merged %s as %.7s\n", name, hex(&id));
    Changes c;
    tree_diff(&mine, &tree, &c);
    changes_stat(stdout, &c, color);
    return 0;
}

static int cmd_merge(void) {
    const char *m = NULL;
    bool stop = opt(0, "abort", NULL), no_ff = opt(0, "no-ff", NULL);
    opt('m', "message", &m);
    names(stop ? 0 : 1, stop ? 0 : 1);
    if (!stop) return merge(args.v[0], m, no_ff);
    Oid h;
    Index ix;
    if (access(".git/MERGE_HEAD", F_OK) && access(".git/CHERRY_PICK_HEAD", F_OK))
        die("there is no merge to abort");
    head_need(&h);
    Oid t = tree_of(&h);
    index_lock();
    index_load(&ix);
    // Only touch what the merge changed: edits to other files from before it stay.
    Index was;
    tree_to_index(&t, &was);
    for (size_t i = 0; i < ix.n; i++) {
        Entry *e = &ix.e[i], *w = index_find(&was, e->path, 0);
        if (!e->stage && w && w->mode == e->mode && oid_eq(&w->oid, &e->oid) && file_state(&ix, e) != SAME)
            index_find(&was, e->path, 0)->stage = 3;
    }
    Strs keep = {0};
    for (size_t i = 0; i < was.n; i++)
        if (was.e[i].stage) strs_add(&keep, was.e[i].path);
    Buf *held = xmalloc((keep.n + 1) * sizeof(Buf));
    uint32_t *km = xmalloc((keep.n + 1) * 4);
    memset(held, 0, (keep.n + 1) * sizeof(Buf));
    Oid o;
    Strs go = {0};
    for (size_t i = 0; i < keep.n; i++)
        if (!file_blob(keep.v[i], &km[i], &o, &held[i], NULL, true))
            km[i] = 0;
        else
            buf_add(&held[i], NULL, 0);
    (void)go;
    checkout_tree(NULL, &t, &ix, true);
    for (size_t i = 0; i < keep.n; i++) {
        Stat st;
        if (!km[i]) {
            remove_file(keep.v[i]);
            continue;
        }
        hash_object(T_BLOB, held[i].p, held[i].len, &o);
        odb_flush();
        write_entry(keep.v[i], km[i], &o, &st);
    }
    index_save(&ix);
    clear_state();
    puts("Merge dropped. Everything is as it was.");
    return 0;
}

static int cmd_pick(void) {
    names(1, 1);
    not_busy();
    Oid o, h, tree, id;
    Conflicts cf;
    Commit c;
    rev_commit(args.v[0], &o);
    head_need(&h);
    commit_read(&o, &c);
    if (c.np > 1) die("%s is a merge, so it is unclear which side to pick", args.v[0]);
    Oid base, mine = tree_of(&h);
    if (c.np)
        base = tree_of(&c.parent[0]);
    else
        odb_write(T_TREE, "", 0, &base);
    char *who = xfmt("%.7s (%.*s)", hex(&o), (int)strcspn(c.msg, "\n"), c.msg);
    merge_trees(&base, &mine, &c.tree, "HEAD", who, 0, &tree, &cf);
    if (!oid_eq(&tree, &mine)) free(ident("COMMITTER", 0, NULL)); // as in merge
    if (!apply(&mine, &tree, &cf, ".git/CHERRY_PICK_HEAD", &o, c.msg)) return 1;
    if (oid_eq(&tree, &mine)) {
        puts("That change is already here.");
        return 0;
    }
    char *t = message_clean(c.msg);
    commit_make(&tree, &h, 1, c.author, t, &id);
    char *m = xfmt("cherry-pick: %.*s", (int)strcspn(t, "\n"), t);
    head_move(&h, &id, m);
    printf("Picked %.7s as %.7s\n", who, hex(&id));
    return 0;
}

static void cmd_reset(void) {
    bool hard = opt(0, "hard", NULL), soft = opt(0, "soft", NULL);
    opt(0, "mixed", NULL);
    names(0, 1);
    Oid o, h;
    Index ix;
    head_need(&h);
    if (args.n)
        rev_commit(args.v[0], &o);
    else
        o = h;
    Oid t = tree_of(&o);
    if (soft) not_busy();
    if (!soft) {
        index_lock();
        index_load(&ix);
        if (hard)
            checkout_tree(NULL, &t, &ix, true);
        else {
            Index want;
            tree_to_index(&t, &want);
            for (size_t i = 0; i < want.n; i++) {
                Entry *e = index_find(&ix, want.e[i].path, 0);
                if (e && e->mode == want.e[i].mode && oid_eq(&e->oid, &want.e[i].oid)) want.e[i].st = e->st;
            }
            want.ts = ix.ts;
            want.tn = ix.tn;
            ix = want;
        }
        index_save(&ix);
        clear_state();
    }
    Lock l;
    lock_take(&l, ".git/ORIG_HEAD");
    char *s = xfmt("%s\n", hex(&h));
    lock_commit(&l, s, 41);
    char *m = xfmt("reset: moving to %s", args.n ? args.v[0] : "HEAD");
    head_move(&h, &o, m);
    Commit c;
    commit_read(&o, &c);
    printf("Now at %.7s %.*s\n", hex(&o), (int)strcspn(c.msg, "\n"), c.msg);
}

static void cmd_restore(void) {
    const char *src = NULL;
    bool staged = opt('S', "staged", NULL);
    opt('s', "source", &src);
    names(1, SIZE_MAX);
    Index ix, from = {0};
    index_lock();
    index_load(&ix);
    if (src || staged) {
        Oid o;
        if (src) {
            rev_commit(src, &o);
            o = tree_of(&o);
            tree_to_index(&o, &from);
        } else if (head(&o)) {
            o = tree_of(&o);
            tree_to_index(&o, &from);
        }
    }
    for (size_t a = 0; a < args.n; a++) {
        char *p = repo_path(args.v[a]);
        bool hit = false;
        Index *s = src || staged ? &from : &ix;
        if (staged)
            for (size_t i = 0; i < ix.n;) {
                if (under(ix.e[i].path, p) && !index_find(&from, ix.e[i].path, 0)) {
                    hit = true;
                    char *n = xstrdup(ix.e[i].path);
                    index_del(&ix, n);
                    free(n);
                } else
                    i++;
            }
        for (size_t i = 0; i < s->n; i++) {
            Entry *e = &s->e[i];
            if (!under(e->path, p)) continue;
            if (e->stage) die("%s has a conflict", e->path);
            hit = true;
            if (staged) {
                Entry *w = index_find(&ix, e->path, 0);
                if (!w || w->mode != e->mode || !oid_eq(&w->oid, &e->oid))
                    index_put(&ix, e->path, e->mode, &e->oid, 0);
            } else if (src || file_state(&ix, e) != SAME) {
                Stat st;
                write_entry(e->path, e->mode, &e->oid, &st);
                Entry *w = index_find(&ix, e->path, 0);
                if (w && w->mode == e->mode && oid_eq(&w->oid, &e->oid)) w->st = st;
            }
        }
        if (!hit) die("%s is not tracked", args.v[a]);
        free(p);
    }
    index_save(&ix);
}

static void list_tag(const char *name, const Oid *o, void *v) {
    (void)o;
    (void)v;
    puts(name + 10);
}

static void cmd_tag(void) {
    const char *m = NULL;
    bool del = opt('d', "delete", NULL);
    opt('m', "message", &m);
    opt('a', "annotate", NULL);
    names(del ? 1 : 0, 2);
    Oid o;
    if (!args.n) {
        ref_each("refs/tags/", list_tag, NULL);
        return;
    }
    char *r = xfmt("refs/tags/%s", args.v[0]);
    if (del) {
        if (!ref_read(r, &o)) die("there is no tag called '%s'", args.v[0]);
        ref_delete(r);
        return;
    }
    if (args.n == 2) {
        if (!rev_parse(args.v[1], &o)) die("there is nothing called '%s'", args.v[1]);
    } else
        head_need(&o);
    if (m) {
        Type t;
        Buf b = {0}, x = {0};
        odb_read(&o, &t, &x);
        char *who = ident("COMMITTER", 0, NULL), *text = message_clean(m);
        buf_fmt(&b, "object %s\ntype %s\ntag %s\ntagger %s\n\n%s", hex(&o), type_name(t), args.v[0], who,
                text);
        if (!ref_name_ok(r)) die("'%s' is not a valid name", args.v[0]);
        odb_write(T_TAG, b.p, b.len, &o);
    }
    ref_write(r, &o, &ZERO, NULL);
}

static void cmd_reflog(void) {
    names(0, 1);
    char *f = xfmt(".git/logs/%s%s", args.n && strcmp(args.v[0], "HEAD") ? "refs/heads/" : "",
                   args.n ? args.v[0] : "HEAD");
    Buf b = {0};
    Oid o;
    int n = 0;
    if (strstr(f, "..") || !read_file(f, &b)) return;
    for (char *s = b.p + b.len; s > b.p;) {
        char *e = --s;
        *e = 0;
        while (s > b.p && s[-1] != '\n') s--;
        char *t = strchr(s, '\t');
        if (strlen(s) > 81 && unhex(s + 41, &o))
            printf("%.7s %s@{%d}: %s\n", hex(&o), args.n ? args.v[0] : "HEAD", n++, t ? t + 1 : "");
    }
}

// ---- fsck
struct check {
    size_t n, bad;
};

static void check(const Oid *o, void *v) {
    struct check *k = v;
    Type t;
    Buf b = {0};
    k->n++;
    odb_read(o, &t, &b); // stops at the first object whose content does not match its name
    if (t == T_COMMIT) {
        Commit c;
        if (!commit_parse(&b, &c)) {
            printf("commit %s is malformed\n", hex(o));
            k->bad++;
        }
        commit_free(&c);
    } else if (t == T_TREE) {
        const uint8_t *p = (uint8_t *)b.p, *e = p + b.len;
        TreeEnt x;
        char *last = NULL;
        bool bad = false;
        while (tree_next(&p, e, &x)) {
            bad |= !path_safe(x.name) || strchr(x.name, '/');
            char *key = xfmt("%s%s", x.name, x.mode == 040000 ? "/" : "");
            if (last) bad |= strcmp(last, key) >= 0;
            free(last);
            last = key;
        }
        free(last);
        if (bad || p != e) {
            printf("tree %s is malformed\n", hex(o));
            k->bad++;
        }
    }
    buf_free(&b);
}

static void check_loose(const Oid *o, const char *path, void *v) {
    (void)path;
    check(o, v);
}

static int cmd_fsck(void) {
    names(0, 0);
    struct check k = {.bad = (size_t)packs_verify()};
    Oids t = {0};
    PackItem *it;
    size_t n;
    Index ix;
    Oid o;
    loose_each(check_loose, &k);
    pack_each(check, &k);
    if (head(&o)) oids_add(&t, &o);
    all_tips(&t);
    index_load(&ix);
    for (size_t i = 0; i < ix.n; i++)
        if (ix.e[i].mode != 0160000) oids_add(&t, &ix.e[i].oid);
    reachable(t.v, t.n, NULL, 0, &it, &n);
    printf("Checked %zu objects, %zu in use%s\n", k.n, n, k.bad ? "" : ". All good.");
    return k.bad ? 1 : 0;
}

static void cmd_cat(void) {
    bool t = opt('t', "type", NULL), s = opt('s', "size", NULL);
    opt('p', "pretty", NULL);
    names(1, 1);
    Oid o;
    Type k;
    Buf b = {0};
    if (!rev_parse(args.v[0], &o)) die("there is nothing called '%s'", args.v[0]);
    if (!odb_read(&o, &k, &b)) die("object %s is missing", hex(&o));
    if (t)
        puts(type_name(k));
    else if (s)
        printf("%zu\n", b.len);
    else if (k == T_TREE)
        show_tree(&o, "", false);
    else
        fwrite(b.p, 1, b.len, stdout);
}

static void cmd_hash(void) {
    bool w = opt('w', "write", NULL);
    names(1, SIZE_MAX);
    if (w) repo_find();
    for (size_t i = 0; i < args.n; i++) {
        Buf b = {0};
        Oid o;
        char *p = xfmt("%s%s", *args.v[i] == '/' ? "" : prefix, args.v[i]);
        if (!read_file(p, &b)) die("cannot read %s", args.v[i]);
        if (w)
            odb_write(T_BLOB, b.p, b.len, &o);
        else
            hash_object(T_BLOB, b.p, b.len, &o);
        puts(hex(&o));
    }
    odb_flush();
}

static void cmd_tree(void) {
    bool r = opt('r', "recursive", NULL);
    names(0, 1);
    Oid o;
    const char *s = args.n ? args.v[0] : "HEAD";
    if (!rev_parse(s, &o)) die("there is nothing called '%s'", s);
    peel(&o, T_TREE);
    show_tree(&o, "", r);
}

static void cmd_rev(void) {
    names(1, SIZE_MAX);
    for (size_t i = 0; i < args.n; i++) {
        Oid o;
        if (!rev_parse(args.v[i], &o)) die("there is nothing called '%s'", args.v[i]);
        puts(hex(&o));
    }
}

static void cmd_base(void) {
    names(2, 2);
    Oid a, b, *v;
    rev_commit(args.v[0], &a);
    rev_commit(args.v[1], &b);
    size_t n = merge_bases(&a, &b, &v);
    for (size_t i = 0; i < n; i++) puts(hex(&v[i]));
}

static void cmd_remote(void) {
    names(0, 3);
    if (!args.n) {
        char *u = config_get("remote.origin.url");
        if (u) printf("origin %s\n", u);
        return;
    }
    if (args.n != 3 || strcmp(args.v[0], "add")) die("usage: craft remote add <name> <url>");
    char *k = xfmt("remote.%s.url", args.v[1]);
    if (config_get(k)) die("%s already exists", args.v[1]);
    if (!ref_name_ok(args.v[1]) || strpbrk(args.v[1], "\"/") || strpbrk(args.v[2], "\"\\\n;#"))
        die("that name or address is not valid");
    char *t = xfmt("[remote \"%s\"]\n\turl = %s\n\tfetch = +refs/heads/*:refs/remotes/%s/*\n", args.v[1],
                   args.v[2], args.v[1]);
    config_add(t);
}

static int cmd_pull(void) {
    names(0, 0);
    char *b = head_branch();
    if (!b) die("you are not on a branch");
    not_busy();
    http_fetch("origin", true);
    char *r = xfmt("origin/%s", b);
    Oid h, o;
    char *f = xfmt("refs/remotes/%s", r);
    if (!ref_read(f, &o)) die("the server has no branch called '%s'", b);
    if (!head(&h)) die("make a commit first, or clone instead");
    return merge(r, NULL, false);
}

static const char HELP[] =
    "craft: a small version control system that reads and writes real Git repositories\n\n"
    "Start       init [dir]                 clone <url> [dir]\n"
    "Change      add <path>... (-A)         rm <path>...            restore [--staged] <path>...\n"
    "            commit -m <text> (-a)      reset [--soft|--hard] [commit]\n"
    "Look        status (-s)                diff [--staged] [commit [commit]] (--stat)\n"
    "            log (--oneline --graph -p --all) [a..b]             show [name]      reflog\n"
    "Branch      branch [name]              switch [-c] <name>      merge <name>     tag [name]\n"
    "            cherry-pick <commit>\n"
    "Share       remote add <name> <url>    fetch                   pull             push (--force)\n"
    "Look after  gc                         fsck\n"
    "Inside      cat-file, ls-tree, hash-object, rev-parse, merge-base\n\n"
    "Sign in to a server with an access token in CRAFT_TOKEN.\n";

int main(int argc, char **argv) {
    const char *c = argc > 1 ? argv[1] : "help";
    int r = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-am")) {
            strs_add(&args, "-a");
            strs_add(&args, "-m");
        } else
            strs_add(&args, argv[i]);
    }
    color = isatty(1) && !getenv("NO_COLOR");
    if (getenv("CRAFT_COLOR")) color = true;
    if (!strcmp(c, "help") || !strcmp(c, "--help") || !strcmp(c, "-h")) {
        fputs(HELP, stdout);
        return 0;
    }
    if (!strcmp(c, "init")) {
        cmd_init();
        return 0;
    }
    if (!strcmp(c, "hash-object")) {
        cmd_hash();
        return 0;
    }
    if (!strcmp(c, "clone")) {
        names(1, 2);
        http_clone(args.v[0], args.n > 1 ? args.v[1] : NULL);
        return 0;
    }

    static const struct {
        const char *name;
        void (*run)(void);
        int (*run2)(void);
    } table[] = {{"add", cmd_add, 0},          {"rm", cmd_rm, 0},
                 {"status", cmd_status, 0},    {"diff", cmd_diff, 0},
                 {"commit", cmd_commit, 0},    {"log", cmd_log, 0},
                 {"show", cmd_show, 0},        {"branch", cmd_branch, 0},
                 {"switch", cmd_switch, 0},    {"merge", 0, cmd_merge},
                 {"cherry-pick", 0, cmd_pick}, {"reset", cmd_reset, 0},
                 {"restore", cmd_restore, 0},  {"tag", cmd_tag, 0},
                 {"reflog", cmd_reflog, 0},    {"fsck", 0, cmd_fsck},
                 {"cat-file", cmd_cat, 0},     {"ls-tree", cmd_tree, 0},
                 {"rev-parse", cmd_rev, 0},    {"merge-base", cmd_base, 0},
                 {"remote", cmd_remote, 0},    {"pull", 0, cmd_pull}};

    for (size_t i = 0; i < sizeof table / sizeof *table; i++)
        if (!strcmp(c, table[i].name)) {
            repo_find();
            repo_check();
            if (table[i].run)
                table[i].run();
            else
                r = table[i].run2();
            goto done;
        }
    if (!strcmp(c, "gc")) {
        names(0, 0);
        repo_find();
        repo_check();
        gc();
    } else if (!strcmp(c, "fetch")) {
        names(0, 1);
        repo_find();
        repo_check();
        http_fetch(args.n ? args.v[0] : "origin", false);
    } else if (!strcmp(c, "push")) {
        bool f = opt('f', "force", NULL);
        names(0, 2);
        repo_find();
        repo_check();
        char *b = args.n > 1 ? args.v[1] : head_branch();
        if (!b) die("you are not on a branch");
        http_push(args.n ? args.v[0] : "origin", b, f);
    } else
        die("there is no command called '%s'. See: craft help", c);
done:
    odb_flush();
    if (fflush(stdout) || ferror(stdout)) die("could not write the output");
    return r;
}

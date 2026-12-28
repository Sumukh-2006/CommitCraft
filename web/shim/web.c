// web.c: the browser build's own part. It stands in for remote.c, and tells the page what to draw.
#include "../../src/craft.h"
#include <stdlib.h>
#include <string.h>

int craft_main(int argc, char **argv);

static _Noreturn void offline(void) {
    die("a web page cannot talk to a Git server. Install craft to clone, fetch, pull and push.");
}

void http_clone(const char *url, const char *dir) {
    (void)url;
    (void)dir;
    offline();
}

void http_fetch(const char *remote, bool quiet) {
    (void)remote;
    (void)quiet;
    offline();
}

void http_push(const char *remote, const char *branch, bool force) {
    (void)remote;
    (void)branch;
    (void)force;
    offline();
}

static void add_ref(const char *name, const Oid *o, void *tips) {
    Oid c = *o;
    Type t;
    Buf b = {0};
    peel(&c, T_NONE);
    if (odb_read(&c, &t, &b) && t == T_COMMIT) {
        printf("ref\t%s\t%s\n", name, hex(&c));
        oids_add(tips, &c);
    }
    buf_free(&b);
}

// Lines for the page to parse: where HEAD is, every branch and tag, then every commit, newest first.
static int state(void) {
    Oids tips = {0}, all = {0};
    Oid o;
    char *on = ref_target("HEAD");
    bool born = ref_read("HEAD", &o);
    printf("head\t%s\t%s\n", on ? on : "", born ? hex(&o) : "");
    if (born) oids_add(&tips, &o);
    ref_each("refs/", add_ref, &tips);
    if (ref_read("MERGE_HEAD", &o)) printf("merging\t%s\n", hex(&o));
    if (tips.n) history(tips.v, tips.n, NULL, 0, 400, true, &all);
    for (size_t i = 0; i < all.n; i++) {
        Commit c;
        commit_read(&all.v[i], &c);
        printf("commit\t%s\t%s\t", hex(&all.v[i]), hex(&c.tree));
        for (int k = 0; k < c.np; k++) printf("%s%s", k ? " " : "", hex(&c.parent[k]));
        printf("\t%.*s\n", (int)strcspn(c.msg, "\n"), c.msg);
        commit_free(&c);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "web-state")) return state();
    return craft_main(argc, argv);
}
